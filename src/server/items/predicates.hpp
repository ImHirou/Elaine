// SPDX-License-Identifier: GPL-3.0-or-later
// The predicates of net.minecraft.advancements.predicates and net.minecraft.core.component.predicates (26.3), read while the
// server runs: what `minecraft:match_tool` asks of a stack, `minecraft:entity_properties` of an entity, `location_check` of a
// place, and what stands between the brackets of an item predicate typed into a command.
//
// Each is a small tree out of its codec, and asks its questions of a LootLevel (loot_context.hpp), which is the game - or a
// test. (The predicates of the jar's own advancements are rows that a generator made: server/records/conditions.hpp.)
//
// Nothing that is read is a thread's own: a component's value is its bytes, never an item::PatchId, so that what a data pack
// holds is read by one thread and asked by all.
#pragma once

#include "proto/tags.hpp"

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "proto/wire.hpp"
#include "world/block.hpp"

namespace entity {
struct DamageSource;
}

namespace server {

namespace packs {
class Allowance;
struct Loot;
struct Library;
}  // namespace packs
struct LootLevel;
struct LootWork;

// A tag that somebody read has named, and what was in it then: for who has to know when it is another.
struct TagRead {
    std::string registry, name;  // both in full: "minecraft:item", "minecraft:planks"
    std::vector<u32> members;
    bool there = true;  // ...or it was gone already, and these are what it had last

    // Whether that is no more what these have.
    bool is_another_in(const proto::Tags& now) const;
};

// What reads one of these, or anything else of a loot table (loot_context.hpp has the rest of the readers). False from any of
// them: `why` says what is wrong, in words of our own (vanilla's are DataFixerUpper's).
struct LootReading {
    // The packs whose names there are: one that neither they nor the jar have is an error at once, as where something is typed.
    // Null: names are taken as they are (a pack's own files name one another, whichever is read first: loot_problems).
    const packs::Library* known = nullptr;
    std::string& why;
    // ...and then: what is being made of those files, whose tags are there already, and what may still be spent on them. (Of the
    // known ones the tags are theirs.) Null: a set of tables, predicates... is written out, or it is none.
    const packs::Loot* made = nullptr;
    packs::Allowance* may = nullptr;
    // So many entries of such tags were read as if they had been written out: a line of a kilobyte can name one of a hundred
    // thousand a hundred times.
    static constexpr u32 kMostOfTags = 1u << 16;
    u32 of_tags = 0;
    // How deep one lies in another: vanilla goes as deep as its stack. (A tag that was typed is bounded before it is read.)
    static constexpr u32 kDeepest = 160;
    u32 depth = 0;
    // Where every tag that is named goes, each once; null: nobody asks.
    std::vector<TagRead>* tags = nullptr;
    // It was read before, and is read again for a tag that it names is another: that there is none of a name any more is no
    // mistake then (proto::Tags::Use).
    bool again = false;

    bool no(std::string text) {
        why = std::move(text);
        return false;
    }
    bool missing(std::string_view key) { return no("No key " + std::string(key)); }
    // What is wrong is that nobody here knows an entry or a tag of that name, or a kind of thing at all: the file under data/
    // that would say what it is ("x/tags/block/mine.json"; "": there is none that would). For whoever leaves alone what names
    // something that a pack has and this server does not read yet (server/packs/read/advancements.cpp).
    std::string unknown = {};
    bool not_here = false;
    bool no_such(std::string_view registry, std::string_view name, bool tag, std::string text) {
        const usize colon = name.find(':');
        unknown.assign(name.substr(0, colon)).append(tag ? "/tags/" : "/");
        unknown.append(registry.substr(registry.find(':') + 1)).append("/").append(name.substr(colon + 1)).append(".json");
        return no(std::move(text));
    }
    bool not_yet(std::string what) {
        not_here = true;
        return no(std::move(what) + " is not read by this server yet");
    }
    struct Deeper {
        explicit Deeper(LootReading& r) : in(r), ok(++r.depth <= kDeepest) {
            if (!ok) in.no("It is nested deeper than this server reads");
        }
        ~Deeper() { --in.depth; }
        Deeper(const Deeper&) = delete;
        Deeper& operator=(const Deeper&) = delete;
        explicit operator bool() const { return ok; }
        LootReading& in;
        bool ok;
    };
};

// ---- what the readers share
// Identifier.parse, as a registry's codec has a name: "set_count" is "minecraft:set_count". "" for what is no identifier.
std::string loot_name(nbt::Tag tag);
// ...without the namespace that all of the jar's have; "" for another's.
std::string_view plain_loot_name(std::string_view full);
// The number of an entry in a registry ("minecraft:item"), by its name in full; -1: it has none of that name.
i32 registry_entry(std::string_view registry, std::string_view name);
// Registry.holderByNameCodec, of the entry `key` of a compound.
bool read_entry(LootReading& r, nbt::Tag in, std::string_view key, std::string_view registry, u32& out);
// RegistryCodecs.holderSet: "#" and a tag's name, an entry's name, or a list of them - in its order, each as often as it is
// there.
// `use`: what whoever reads it does with the set, as vanilla does.
bool read_entries(LootReading& r, nbt::Tag tag, std::string_view registry, proto::Tags::Use use, std::vector<u16>& out);
// Codec.BOOL.optionalFieldOf(key, or_else)
bool read_flag(LootReading& r, nbt::Tag in, std::string_view key, bool or_else, bool& out);
// ...optionalFieldOf(key): 0 or 1, and less where it is not said.
bool read_flag(LootReading& r, nbt::Tag in, std::string_view key, i8& out);
// Codec.STRING.fieldOf(key), as UTF-8
bool read_string(LootReading& r, nbt::Tag in, std::string_view key, std::string& out);
// TagParser.LENIENT_CODEC: a compound, or a string of one - in the network form.
bool read_compound(LootReading& r, nbt::Tag tag, std::vector<u8>& out);
// A component's value as its codec reads it, in the wire form.
bool read_component(LootReading& r, std::string_view name, nbt::Tag value, u32& type, std::vector<u8>& out);

// MinMaxBounds.Ints and .Doubles (an int is exact in a double)
struct Bounds {
    bool has_min = false, has_max = false;
    double min = 0, max = 0;

    bool any() const { return !has_min && !has_max; }
    bool matches(double v) const { return !(has_min && min > v) && !(has_max && max < v); }
    bool matches_sqr(double v) const { return !(has_min && min * min > v) && !(has_max && max * max < v); }
};
// ...Codec.optionalFieldOf(key, ANY); `whole`: of ints.
bool read_bounds(LootReading& r, nbt::Tag in, std::string_view key, bool whole, Bounds& out);
bool read_bounds(LootReading& r, nbt::Tag tag, bool whole, Bounds& out);

// ---------------------------------------------------------------------------- of components

// DataComponentGetter: what has components - a stack, a block entity, an entity.
struct Components {
    virtual ~Components() = default;
    // get(type), in the wire form. False: null. (`scratch`: where it lies, if it lies nowhere yet.)
    virtual bool get(u32 type, base::ByteBuf& scratch, std::span<const u8>& value) const = 0;
    virtual bool has(u32 type) const = 0;  // get(type) != null, of one whose value is not read here too
};
struct StackComponents final : Components {
    explicit StackComponents(const item::ItemStack& s) : stack(s) {}
    bool get(u32 type, base::ByteBuf& scratch, std::span<const u8>& value) const override;
    bool has(u32 type) const override;
    const item::ItemStack& stack;
};

struct ComponentTest;
// DataComponentMatchers: `components`, each with exactly this value (DataComponentExactPredicate) - and `predicates`.
struct ComponentsFilter {
    std::vector<std::pair<u16, std::vector<u8>>> exact;  // in the wire form
    std::vector<ComponentTest> partial;

    bool empty() const { return exact.empty() && partial.empty(); }
    // `work`: what it is paid from (LootWork), as all of these below; null: whoever asks counts the cost another way.
    bool test(const Components& of, LootWork* work = nullptr) const;
};
bool read_components_filter(LootReading& r, nbt::Tag in, ComponentsFilter& out);
bool read_exact_components(LootReading& r, nbt::Tag map, ComponentsFilter& out);
bool read_partial_components(LootReading& r, nbt::Tag map, ComponentsFilter& out);

// ItemPredicate: {items, count, components, predicates}
struct ItemFilter {
    bool any_item = true;    // no `items`
    std::vector<u16> items;  // sorted; 0 is air, which an empty slot has
    Bounds count;
    ComponentsFilter components;

    // `n`: how many there are of it - more, as a modifier works, than a stack of ours can say.
    bool test(const item::ItemStack& stack, i32 n, LootWork* work = nullptr) const;
    bool test(const item::ItemStack& stack, LootWork* work = nullptr) const {
        return test(stack, static_cast<i32>(stack.count()), work);
    }
};
bool read_item_filter(LootReading& r, nbt::Tag tag, ItemFilter& out);

// A MobEffectInstance, as it is asked about.
struct EffectFacts {
    u32 id = 0;
    i32 amplifier = 0, duration = 0;
    bool ambient = false, visible = true;
};
// MobEffectsPredicate: of each effect that is named what it is to be.
struct EffectsFilter {
    struct Each {
        u16 effect;
        Bounds amplifier, duration;
        i8 ambient = -1, visible = -1;
        bool matches(const EffectFacts& e) const;
    };
    std::vector<Each> each;
};
bool read_effects_filter(LootReading& r, nbt::Tag tag, EffectsFilter& out);

// EnchantmentPredicate
struct EnchantmentFilter {
    bool any_enchantment = true;  // no `enchantments`
    std::vector<u16> enchantments;
    Bounds levels;
    bool contained_in(std::span<const std::pair<u16, u8>> has) const;
};

// DataComponentPredicate: one by the name it has in DataComponentPredicates - or, of a component by its own name, that it is
// there.
struct ComponentTest {
    enum Kind : u8 {
        kHas,  // AnyValue
        kDamage,
        kEnchantments,  // ...and stored_enchantments, by `type`
        kPotions,
        kCustomData,
        kStacks,  // container, bundle_contents
        kFireworkExplosion,
        kFireworks,
        kWritableBook,
        kWrittenBook,
        kAttributeModifiers,
        kTrim,
        kJukeboxPlayable,
        kVillagerVariant,
    };
    // What a CollectionPredicate asks of each: an ItemPredicate, a MobEffectsPredicate, a firework's shape, a page, a modifier.
    struct Part {
        std::vector<ItemFilter> item;  // the one
        EffectsFilter effects;
        i8 shape = -1, twinkle = -1, trail = -1;
        std::vector<u8> page;  // a string's bytes, or a text's in the wire form
        bool any_attribute = true, any_id = true;
        std::vector<u16> attributes;
        std::string id;
        Bounds amount;
        i8 operation = -1, slot = -1;
    };
    // CollectionPredicate
    struct Collection {
        bool asked = false;  // it is there at all
        bool has_contains = false, has_counts = false, has_size = false;
        std::vector<Part> contains;                   // each of them of one there is
        std::vector<std::pair<Part, Bounds>> counts;  // each of so many
        Bounds size;
    };

    Kind kind = kHas;
    u32 type = 0;
    Bounds a, b;  // kDamage: durability, damage; kFireworks: flight_duration; kWrittenBook: generation
    std::vector<EnchantmentFilter> enchantments;
    std::vector<u8> tag;  // kCustomData
    bool any[2] = {true, true};
    std::vector<u16> set[2];  // potions; material, pattern; song; the villager's types
    Collection all;
    Part one;  // kFireworkExplosion
    bool has_author = false, has_title = false;
    std::string author, title;
    i8 resolved = -1;

    bool matches(const Components& of, LootWork* work = nullptr) const;
};
// DataComponentPredicate.Type.CODEC: one of those by its name, or a component by its own. False: there is neither.
bool component_test_named(std::string_view name, ComponentTest& out);
// ...and its codec, of one that component_test_named has begun.
bool read_component_test(LootReading& r, nbt::Tag tag, ComponentTest& out);
// The names of DataComponentPredicates, in its order.
std::span<const std::string_view> component_test_names();

// ---------------------------------------------------------------------------- of places

// StatePropertiesPredicate
struct StateFilter {
    struct Each {
        std::string name;
        bool exact = true;
        std::string value;  // ExactMatcher
        bool has_min = false, has_max = false;
        std::string min, max;  // RangedMatcher
    };
    std::vector<Each> each;
    bool matches(world::BlockState state) const;
    bool matches_fluid(world::FluidState state) const;
};
// StatePropertiesPredicate.CODEC
bool read_state_filter(LootReading& r, nbt::Tag tag, StateFilter& out);
// BlockPredicate
struct BlockFilter {
    bool any_block = true;
    std::vector<u16> blocks;  // sorted
    StateFilter state;
    bool has_nbt = false;
    std::vector<u8> nbt;
    ComponentsFilter components;

    bool matches_state(world::BlockState s) const;
    bool asks_the_entity() const { return has_nbt || !components.empty(); }  // willMatchBlockEntity
    // matchesBlockEntity, of the one at `pos` (`there`: there is one).
    bool matches_entity(LootLevel& level, proto::BlockPos pos, bool there) const;
    bool matches(LootLevel& level, proto::BlockPos pos) const;
};
bool read_block_filter(LootReading& r, nbt::Tag tag, BlockFilter& out);
// FluidPredicate
struct FluidFilter {
    bool any_fluid = true;
    std::vector<u16> fluids;
    StateFilter state;
};
// LocationPredicate
struct LocationFilter {
    Bounds position[3];
    bool any_biome = true, any_structure = true, any_dimension = true;
    std::vector<u16> biomes, structures;
    std::string dimension;
    i8 smokey = -1, sees_sky = -1;
    bool has_light = false;
    Bounds light;
    std::vector<BlockFilter> block;  // none, or the one
    std::vector<FluidFilter> fluid;

    bool matches(LootLevel& level, double x, double y, double z) const;
};
bool read_location_filter(LootReading& r, nbt::Tag tag, LocationFilter& out);

// ---------------------------------------------------------------------------- of somebody

// DistancePredicate
struct DistanceFilter {
    Bounds x, y, z, horizontal, absolute;
    bool matches(const double (&from)[3], const double (&to)[3]) const;
};
bool read_distance_filter(LootReading& r, nbt::Tag tag, DistanceFilter& out);
// EntityPredicate: each EntitySubPredicate that is named, in the order they are asked (PREDICATE_TYPE_ORDER: the type first,
// what is with it behind the rest, its tag last - and of those of one kind the order they stand in; vanilla's is a hash map's).
struct EntityFilter {
    enum Kind : u8 {
        kType,
        kLocation,
        kSteppingOn,
        kMovementAffectedBy,
        kDistance,
        kMovement,
        kEffects,
        kNbt,
        kFlags,
        kEquipment,
        kPeriodicTick,
        kVehicle,
        kPassenger,
        kTargetedEntity,
        kTeam,
        kSlots,
        kComponents,
        kPredicates,
        kEntityTags,
        kLightning,
        kFishingHook,
        kPlayer,
        kCubeMob,
        kRaider,
        kSheep,
    };
    struct PlayerStat {
        u32 id = 0;  // stat::Id
        Bounds value;
    };
    struct PlayerAdvancement {
        std::string id;
        bool done = false, by_criteria = false;
        std::vector<std::pair<std::string, bool>> criteria;
    };
    struct Part {
        Kind kind = kType;
        std::vector<u16> types;
        std::vector<LocationFilter> location;
        DistanceFilter distance;
        Bounds number[7];  // movement: x y z speed horizontal_speed vertical_speed fall_distance; cube_mob: size; lightning:
                           // blocks; player: level, food level, saturation
        EffectsFilter effects;
        std::vector<u8> tag;
        i8 flag[9];  // EntityFlagsPredicate, in its codec's order; an InputPredicate's; raider's
        std::vector<std::pair<u8, ItemFilter>> equipment;  // by equip::k...
        std::vector<std::pair<std::vector<i32>, ItemFilter>> slots;
        i32 period = 1;
        std::vector<EntityFilter> other;  // vehicle, passenger, targeted_entity, entity_struck, looking_at: the one, or none
        std::string team;
        ComponentsFilter components;
        bool has_tags[3] = {false, false, false};  // any_of, all_of, none_of
        std::vector<std::string> tags[3];
        bool any_mode = true, has_input = false;
        u8 modes = 0;  // a bit each
        std::vector<PlayerStat> stats;
        std::vector<std::pair<std::string, bool>> recipes;
        std::vector<PlayerAdvancement> advancements;

        Part() {
            for (i8& f : flag) f = -1;
        }
    };
    std::vector<Part> parts;

    // matches(level, position, entity): `from` is where whoever is asked for stands (null: nowhere), `who` one of the level's
    // (LootLevel::kNobody: "if (entity == null) return false").
    bool matches(LootLevel& level, const double* from, u32 who) const;
};
bool read_entity_filter(LootReading& r, nbt::Tag tag, EntityFilter& out);

// DamageSourcePredicate
struct DamageFilter {
    struct Tagged {
        std::vector<u16> types;
        bool expected;
    };
    std::vector<Tagged> tags;
    std::vector<EntityFilter> direct, source;  // none, or the one
    i8 is_direct = -1;
};
bool read_damage_filter(LootReading& r, nbt::Tag tag, DamageFilter& out);

}  // namespace server
