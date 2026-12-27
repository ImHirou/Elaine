// SPDX-License-Identifier: GPL-3.0-or-later
// What a loot table, a condition, a modifier and a number that are read while the server runs are asked in: LootContext (26.3),
// the parameters its caller has - who, where, with what - and the level they are in.
//
// The level is an interface: the game's is Game::Tables::Level (server/items/loot_level.cpp), a test's its own. Everything it
// is asked has an answer for "there is none", which is what the one here says. None of this is on the way of a packet or a tick
// unless a data pack has put it there: the jar's own tables are rows that server/items/loot.cpp runs.
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "entity/damage.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "proto/wire.hpp"
#include "server/items/loot.hpp"
#include "server/items/predicates.hpp"
#include "world/block.hpp"

namespace server {

namespace packs {
struct NamedTags;
struct AttributeValue;  // server/packs/environment.hpp
struct AttributeWord;   // server/packs/attributes.hpp
}  // namespace packs
struct SlotHolder;
struct ItemModifier;
struct LootTable;
struct SlotSource;

// What may be asked yet. Vanilla goes on for as long as a table takes; a line of a few hundred letters, or a pack of four small
// files, can say one that takes days, and here all of it is a thread's that ticks. So everything that is done is paid for where
// it is done - a condition, a number that is worked out, a draw, a roll, a stack that is made, what a function writes by the
// bytes of it, what somebody saves as -, in units of some fifty nanoseconds, and what is behind the end is not done: `spent`, and
// who asked is told. (How the prices were found: docs/conventions/mining-and-loot.md.)
struct LootWork {
    i64 left = 0;
    bool spent = false, told = false;  // `told`: who asked knows of it

    bool pay(i64 n = 1) {
        if (LIKELY(left >= n)) return left -= n, true;
        left = 0, spent = true;
        return false;
    }
    // As those count who go along a path of NBT (nbt::spent), a tag at a time: eight are one of these.
    u64 tags() const { return static_cast<u64>(left) * 8; }
    void paid_to(u64 tags) {
        left = std::min(left, static_cast<i64>(tags / 8));
        spent |= tags == 0;
    }
};
// ...of one line of a command, over all it asks: a dozen milliseconds.
inline constexpr i64 kWorkOfALine = 1 << 18;
// ...of one draw the game makes by itself - a block that breaks, a mob that dies, a chest that is opened: two at the most.
inline constexpr i64 kWorkOfTheGame = 1 << 15;
// What some of it costs, in those units.
namespace cost {
inline constexpr i64 kName = 4;     // something of a pack's or the jar's is looked up by its name
inline constexpr i64 kDress = 32;   // a component is written: read as its codec does, put into a patch, the patch looked up
inline constexpr i64 kElement = 6;  // one of a list in a component, taken out and put back
inline constexpr i64 kSaved = 64;   // somebody, or a block entity, is saved
inline constexpr i64 of_bytes(usize n) { return static_cast<i64>(n / 16); }
}  // namespace cost

// ServerLevel, as far as anything of a loot table asks it. An entity is a number of the level's own (the game's: its slot in the
// entity table), kNobody where there is none.
struct LootLevel {
    static constexpr u32 kNobody = ~0u;
    LootLevel() = default;
    LootLevel(const LootLevel&) = delete;
    LootLevel& operator=(const LootLevel&) = delete;
    virtual ~LootLevel() = default;

    // What all that this one is asked may cost yet. (Whoever asks several times, and of several levels, hands each the same one.)
    LootWork own{kWorkOfALine};
    LootWork* work = &own;

    // What somebody saves as (entity_tag), or a block entity (block_tag), as `nbt` in a predicate reads it; null: nothing. It is
    // there until the next is asked for - or, where `keeps` says that nothing changes for as long as this level is asked, to the
    // end, and is saved once however many ask: a pack may have a hundred criteria of one trigger that each want one thing of the
    // same villager.
    bool keeps = false;
    const nbt::Doc* saved(u32 who);
    const nbt::Doc* saved(proto::BlockPos pos);

  private:
    struct Kept {
        bool block = false, there = false;
        u32 who = 0;
        proto::BlockPos pos{};
        base::ByteBuf bytes;
        nbt::Doc doc;
    };
    std::vector<std::unique_ptr<Kept>> saved_;
    const nbt::Doc* saved(bool block, u32 who, proto::BlockPos pos);

  public:
    // ReloadableServerRegistries, as far as packs fill it (null: there are none). What the jar has is behind it (jar_loot.hpp).
    virtual const packs::Library* packs() { return nullptr; }

    // ---- the level
    virtual std::string_view dimension() { return "minecraft:overworld"; }
    virtual bool raining() { return false; }
    virtual bool thundering() { return false; }
    virtual i64 clock(u32 /*world_clock*/) { return 0; }  // ClockManager.getInstance(clock).totalTicks()
    virtual bool loaded(proto::BlockPos) { return false; }
    virtual world::BlockState state(proto::BlockPos) { return world::kAir; }
    // getFluidState: the fluid's number in minecraft:fluid, and what of its state's properties it has ("level", "falling").
    virtual u32 fluid(proto::BlockPos, i32& /*level*/, bool& /*falling*/) { return 0; }
    virtual u32 biome(proto::BlockPos) { return ~0u; }  // its number in minecraft:worldgen/biome
    virtual bool in_structure(proto::BlockPos, const std::vector<u16>& /*of*/) { return false; }  // getStructureWithPieceAt
    virtual bool smoky(proto::BlockPos) { return false; }
    // environmentAttributes().getValue(context, attribute): of one that a place has a say in at `origin` - null: the context has
    // none, and it is the default.
    virtual packs::AttributeValue environment(u32 attribute, const double* origin);
    virtual i32 light(proto::BlockPos) { return 0; }  // getMaxLocalRawBrightness
    virtual bool sees_sky(proto::BlockPos) { return false; }
    // The block entity at a place: is there one; saveWithFullMetadata, in the network form; collectComponents().get(type); its
    // custom name, a text in the wire form (Nameable.getCustomName - false: it is not Nameable); its slots.
    virtual bool block_entity(proto::BlockPos) { return false; }
    virtual bool block_tag(proto::BlockPos, base::ByteBuf& /*out*/) { return false; }
    virtual bool block_component(proto::BlockPos, u32 /*type*/, base::ByteBuf& /*value*/) { return false; }
    virtual bool block_name(proto::BlockPos, std::vector<u8>& /*text*/) { return false; }
    virtual std::unique_ptr<SlotHolder> block_slots(proto::BlockPos);

    // ---- somebody. (Asked of nobody who is kNobody.)
    struct Flags {
        bool living = false, on_ground = false, on_fire = false, sneaking = false, sprinting = false, swimming = false,
             flying = false, baby = false, in_water = false, fall_flying = false;
    };
    virtual u32 type(u32) { return 0; }
    virtual void place(u32, double (&at)[3]) { at[0] = at[1] = at[2] = 0.0; }
    virtual Flags flags(u32) { return {}; }
    virtual proto::BlockPos on_pos(u32) { return {}; }     // Entity.getOnPos
    virtual proto::BlockPos slowed_at(u32) { return {}; }  // getBlockPosBelowThatAffectsMyMovement
    virtual void movement(u32, double (&v)[3], double& fall) {
        v[0] = v[1] = v[2] = fall = 0.0;
    }  // getKnownMovement, fallDistance
    virtual void effects(u32, std::vector<EffectFacts>&) {}
    virtual item::ItemStack worn(u32, u32 /*slot*/) { return {}; }  // getItemBySlot
    virtual i32 ticks(u32) { return 0; }                            // tickCount
    virtual u32 vehicle(u32) { return kNobody; }
    virtual void passengers(u32, std::vector<u32>&) {}
    virtual u32 target(u32) { return kNobody; }                             // Mob.getTarget
    virtual std::string team(u32) { return {}; }                            // "": of none
    virtual const std::vector<std::string>* tags(u32) { return nullptr; }   // entityTags
    virtual bool entity_tag(u32, base::ByteBuf& /*out*/) { return false; }  // NbtPredicate.getEntityTagToCompare
    virtual bool entity_component(u32, u32 /*type*/, base::ByteBuf& /*value*/) { return false; }
    virtual bool entity_name(u32, std::vector<u8>& /*text*/) { return false; }  // getCustomName. False: none
    virtual std::string score_name(u32) { return {}; }                          // getScoreboardName
    virtual std::unique_ptr<SlotHolder> slots(u32);
    virtual u32 of_damage(u32 /*slot*/) { return kNobody; }  // whom a DamageSource means by one of its two
    // ---- of the classes that have a predicate of their own; of any other: less than 0
    virtual i32 cube_size(u32) { return -1; }
    virtual i32 open_water(u32) { return -1; }      // a FishingHook's isOpenWaterFishing
    virtual i32 raider(u32) { return -1; }          // 1: hasRaid, and 2: isCaptain, more
    virtual i32 sheared(u32) { return -1; }         // a Sheep's
    virtual i32 fires(u32) { return -1; }           // a LightningBolt's getBlocksSetOnFire...
    virtual void struck(u32, std::vector<u32>&) {}  // ...and getHitEntities
    // ---- of a player
    struct PlayerFacts {
        i32 level = 0, food = 0;
        float saturation = 0.0f;
        u32 mode = 0;
        bool input[7] = {};  // forward, backward, left, right, jump, sneak, sprint: getLastClientInput
    };
    virtual bool player(u32, PlayerFacts&) { return false; }  // false: it is none (ServerPlayer)
    virtual i32 stat(u32, u32 /*stat::Id*/) { return 0; }
    virtual bool knows_recipe(u32, std::string_view) { return false; }
    // Whether it has done an advancement (`criterion`: whether it has met that one of it): 0 or 1, less for one that there is
    // not.
    virtual i32 advancement(u32, std::string_view /*id*/, const std::string* /*criterion*/) { return -1; }
    virtual u32 looked_at(u32) { return kNobody; }  // PlayerPredicate.lookingAt: whom its look meets, if it can see that one
    virtual bool profile(u32, base::ByteBuf& /*value*/) { return false; }  // ResolvableProfile.createResolved(getGameProfile())

    // ---- the server
    virtual bool score(std::string_view /*holder*/, std::string_view /*objective*/, i32& /*value*/) { return false; }
    // CommandStorage.get, and what the path names in it: a list of those, in the network form. (A storage may be megabytes:
    // nobody takes all of it to look at a part.) False: there is none.
    virtual bool storage(std::string_view /*id*/, const nbt::Path&, base::ByteBuf& /*out*/) { return false; }
    // ComponentUtils.resolve, for somebody (createCommandSourceStackForNameResolution, as an operator): a text in the wire form
    // made another. False: it cannot be, and stays as it is.
    virtual bool resolve(u32 /*who*/, std::vector<u8>& /*text*/) { return false; }
    // ExplorationMapFunction: the stack as a map from `at` to the nearest of these - or as it was.
    struct MapWanted {
        std::vector<u16> structures;
        u32 decoration = 0;
        i32 zoom = 0, radius = 0;
        bool skip = false;
    };
    struct MapPlace {  // ...and where such a map leads, once somebody has looked (Game::Tables)
        MapWanted wanted;
        proto::BlockPos from{};
        bool done = false, found = false;
        i32 at[3] = {0, 0, 0};
        std::vector<u8> watery;
    };
    virtual item::ItemStack make_map(const item::ItemStack& stack, const MapWanted&, const double (&)[3]) { return stack; }
};

// LootContext.EntityTarget
enum class LootTarget : u8 { kThis, kAttacker, kDirectAttacker, kAttackingPlayer, kTargetEntity, kInteractingEntity };
inline constexpr u32 kLootTargets = 6;

struct LootContext {
    LootLevel& level;
    loot::Draws draws;                        // getRandom
    bool (*next_bool)(void* user) = nullptr;  // ...nextBoolean, which filling a container asks alone

    u32 who[kLootTargets] = {LootLevel::kNobody, LootLevel::kNobody, LootLevel::kNobody,
                             LootLevel::kNobody, LootLevel::kNobody, LootLevel::kNobody};
    bool has_origin = false;
    double origin[3] = {0, 0, 0};
    bool has_state = false;  // BLOCK_STATE
    world::BlockState state = world::kAir;
    bool has_entity = false;  // BLOCK_ENTITY: the one at `block`
    proto::BlockPos block{};
    const item::ItemStack* tool = nullptr;         // TOOL: null, or a stack that may be empty
    const entity::DamageSource* damage = nullptr;  // DAMAGE_SOURCE
    const float* explosion_radius = nullptr;       // EXPLOSION_RADIUS
    bool priced = false;                           // ADDITIONAL_COST_COMPONENT_ALLOWED
    SlotHolder* container = nullptr;               // CONTAINER
    i32 enchantment_level = -1;                    // ENCHANTMENT_LEVEL; less than nought: there is none
    i8 enchantment_active = -1;                    // ENCHANTMENT_ACTIVE: 0 or 1; less: there is none
    float luck = 0.0f;
    // LootParams.addDynamicDrops: what the block that breaks makes itself ("minecraft:sherds"), appended.
    void (*dynamic)(void* user, std::string_view name, std::vector<item::ItemStack>& out) = nullptr;
    void* dynamic_user = nullptr;

    // How many names deep: a pack whose files name one another in a circle is not taken (loot_problems), as vanilla does not
    // take it; if one is all the same, it comes to an end here.
    static constexpr u32 kMostNames = 64;
    u32 names = 0;
    std::vector<const LootTable*> visited{};  // visitedElements

    u32 of(LootTarget t) const { return who[static_cast<u32>(t)]; }
    u32& of(LootTarget t) { return who[static_cast<u32>(t)]; }
    bool pay(i64 n = 1) { return level.work->pay(n); }
    bool spent() const { return level.work->spent; }
    // Nothing more is made of it: vanilla ends in an unexpected error there.
    void stop() { level.work->left = 0, level.work->spent = true; }
    i32 next_int(i32 bound) { return draws.next_int(draws.user, bound); }
    float next_float() { return draws.next_float(draws.user); }
    i32 next_between(i32 lo, i32 hi);  // Mth.nextInt(random, lo, hi)
};

// ---------------------------------------------------------------------------- numbers

struct LootCondition;
struct LevelValue;

// ContextIntProvider and ContextFloatProvider. Which of the two one is, is known where it is read (`whole`).
struct LootNumber {
    enum Kind : u8 {
        kConstant,
        kUniform,
        kBinomial,
        kNamed,  // one of a pack's or of the jar's, by its name
        kAbs,
        kAvg,
        kConditional,
        kSub,
        kConvert,  // from_float, from_int
        kMax,
        kMin,
        kMod,
        kDiv,
        kFloorMod,
        kFloorDiv,
        kNegate,
        kDispatcher,
        kPow,
        kMul,
        kScore,
        kStorage,
        kAdd,
        kWeighted,
        // ---- of floats alone
        kCeil,
        kFloor,
        kRound,
        kTruncate,
        kCos,
        kSin,
        kSqrt,
        kLength,
        kEnchantmentLevel,
        kEnvironmentAttribute,
    };
    Kind kind = kConstant;
    bool whole = true;
    i32 value = 0;      // of an int; kEnvironmentAttribute: which (proto::gen::environment::kAttributes)
    float part = 0.0f;  // of a float
    // kUniform: min, max. kBinomial: n, p. One or two that are worked on, or all that are gone through. kConditional: on_true,
    // on_false. kDispatcher: a value for each condition, and the default behind them. kScore, kStorage: the fallback. kWeighted:
    // each, drawn by `weights`.
    std::vector<LootNumber> terms;
    std::vector<LootCondition> conditions;
    std::vector<i32> weights;
    std::string name;        // kNamed; kScore: the objective; kStorage: its identifier
    std::string holder;      // kScore: whose, where that is a name (ScoreboardNameProvider "fixed")
    bool of_target = false;  // ...or somebody's
    LootTarget target = LootTarget::kThis;
    nbt::Path path;  // kStorage
    // kEnchantmentLevel: `amount`, the one. (`of_level`: it is one, for who asks whether its context has a level:
    // server/packs/read/held.hpp.)
    std::vector<LevelValue> by_level;
    bool of_level = false;

    // Worked out as it is read, of an int that depends on nothing but draws (`bounded`): what it may come to at the least and at
    // the most.
    bool bounded = true;
    i64 least = 0, most = 0;
};
// ContextIntProviders.CODEC (`whole`), ContextFloatProviders.CODEC: a number, one written out, or a name.
bool read_number(LootReading& r, nbt::Tag tag, bool whole, LootNumber& out);
bool read_number(LootReading& r, nbt::Tag in, std::string_view key, bool whole, LootNumber& out);  // ...fieldOf(key)

// getIntUnsafe and getFloatUnsafe. False: an ArithmeticException - `why`, if it is asked for, gets its message.
bool int_unsafe(const LootNumber& n, LootContext& ctx, i32& out, std::string* why = nullptr);
bool float_unsafe(const LootNumber& n, LootContext& ctx, float& out, std::string* why = nullptr);
i32 int_of(const LootNumber& n, LootContext& ctx);      // getInt: nought for what cannot be
float float_of(const LootNumber& n, LootContext& ctx);  // getFloat

// IntRangePredicate, FloatRangePredicate: one number, or {min, max}, each of which may be left out.
struct LootRange {
    bool point = false, has_min = false, has_max = false;
    std::vector<LootNumber> ends;  // the point; min, then max, as they are there
    bool test(LootContext& ctx, i32 v) const;
    bool test(LootContext& ctx, float v) const;
};
bool read_range(LootReading& r, nbt::Tag in, std::string_view key, bool whole, LootRange& out);

// LevelBasedValue.calculate, of an enchantment's level.
struct LevelValue {
    enum Kind : u8 { kConstant, kClamped, kFraction, kLevelsSquared, kLinear, kExponent, kLookup } kind = kConstant;
    float a = 0.0f, b = 0.0f;
    std::vector<LevelValue> terms;
    std::vector<float> values;
    u32 nodes = 1;  // how many of these it is, itself and all within
    float at(i32 level) const;
};
bool read_level_value(LootReading& r, nbt::Tag in, std::string_view key, LevelValue& out);

// ---------------------------------------------------------------------------- conditions

// LootItemCondition
struct LootCondition {
    enum Kind : u8 {
        kAlways,  // (what a condition is that nobody has written: no kind of vanilla's)
        kNamed,
        kInverted,
        kAnyOf,
        kAllOf,
        kRandomChance,
        kRandomChanceWithEnchantedBonus,
        kEntityProperties,
        kKilledByPlayer,
        kEntityScores,
        kMatchBlock,
        kMatchTool,
        kTableBonus,
        kSurvivesExplosion,
        kDamageSourceProperties,
        kLocationCheck,
        kWeatherCheck,
        kTimeCheck,
        kIntValueCheck,
        kFloatValueCheck,
        kEnchantmentActiveCheck,
        kEnvironmentAttributeCheck,
    };
    Kind kind = kAlways;
    std::string name;  // kNamed
    std::vector<LootCondition> terms;
    LootNumber number;           // kRandomChance; the value that is checked
    LootRange range;             // kTimeCheck, k...ValueCheck
    u32 id = 0;                  // an enchantment; a clock
    std::vector<float> chances;  // kTableBonus
    float chance = 0.0f;         // kRandomChanceWithEnchantedBonus: unenchanted
    LevelValue enchanted;
    LootTarget target = LootTarget::kThis;
    bool any = true;  // its `predicate` is left out
    std::vector<std::pair<std::string, LootRange>> scores;
    // (Each a predicate of its own, of which a condition has one at the most.)
    std::vector<EntityFilter> entity;
    std::vector<BlockFilter> block;
    std::vector<ItemFilter> item;
    std::vector<DamageFilter> damage;
    std::vector<LocationFilter> location;
    i32 offset[3] = {0, 0, 0};
    i8 raining = -1, thundering = -1;  // 0 or 1; less: it is not asked
    bool active = false;               // kEnchantmentActiveCheck
    bool has_period = false;
    i64 period = 0;
    std::shared_ptr<const packs::AttributeWord> attribute;  // kEnvironmentAttributeCheck: which, and what it is to be
};
bool read_condition(LootReading& r, nbt::Tag tag, LootCondition& out);  // LootItemCondition.CODEC: a name, or one written out
bool holds(const LootCondition& c, LootContext& ctx);

// LootContext.EntityTarget.CODEC
bool read_target(LootReading& r, nbt::Tag tag, LootTarget& out);
// ...by its name; false: there is none ("this", "attacker"...).
bool loot_target_named(std::string_view name, LootTarget& out);

// EnchantmentHelper.getEnchantmentLevel(enchantment, entity): the highest level of it on anything that one wears where the
// enchantment is for ("enchantment.value().getSlotItems(entity)"); nought of nobody, and of what does not live.
i32 enchantment_level_of(LootLevel& level, u32 who, u32 enchantment);

// RegistryCodecs.holderSet of one of the registries a pack fills: one element or several, each a name or written out - `each`
// for each - or "#..." and one of a pack's tags of it (packs::NamedTags), which is read as the list of names that it holds.
enum class LootRegistry : u8;                             // server/items/jar_loot.hpp
std::string_view loot_registry_name(LootRegistry which);  // ...
inline bool names_a_tag(nbt::Tag tag) { return tag.type == nbt::kString && tag.str().starts_with('#'); }
// The tags of one of these registries that a reading may name; null: none.
const packs::NamedTags* loot_tags(const LootReading& r, LootRegistry of);
// What the tag of that name holds. False, with r.why: there is none of `registry`, or it is more than is read.
bool open_tag(LootReading& r, const packs::NamedTags* tags, std::string_view registry, nbt::Tag name, nbt::Doc& out);
template <class Each>
bool each_of_set(LootReading& r, nbt::Tag tag, const packs::NamedTags* tags, std::string_view registry, Each&& each) {
    nbt::Doc named;
    if (UNLIKELY(names_a_tag(tag))) {
        if (!open_tag(r, tags, registry, tag, named)) return false;
        tag = named.root();
    }
    if (!tag.collection()) return each(tag);
    for (const nbt::Tag t : tag.elements())
        if (!each(t)) return false;
    return true;
}
template <class Each>
bool each_of_set(LootReading& r, nbt::Tag tag, LootRegistry of, Each&& each) {
    return each_of_set(r, tag, loot_tags(r, of), loot_registry_name(of), each);
}

}  // namespace server
