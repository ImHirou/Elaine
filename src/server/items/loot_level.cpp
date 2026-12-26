// SPDX-License-Identifier: GPL-3.0-or-later
// The game, as a loot table that is read while the server runs asks it (server/items/loot_level.hpp): each question by what
// answers it for the rest of the game, so that a predicate says of a cow what the tracker shows of it. From the 26.3 jar, what is
// asked and of whom: LootParams and LootContext.Builder; Entity.get(DataComponentType) and its overrides (Chicken, Cow, Pig,
// Wolf, Cat, Frog, MushroomCow, Sheep, Shulker, Horse, Llama, Fox, Axolotl, Salmon, TropicalFish, ZombieNautilus, Villager,
// ZombieVillager, Parrot, Rabbit), Entity.getOnPos, NbtPredicate.getEntityTagToCompare, Nameable;
// ExecuteCommand.checkCustomPredicate, EntitySelectorOptions ("predicate"); BlockBehaviour.getDrops, ShulkerBoxBlock.getDrops,
// DecoratedPotBlock.getDrops, BeehiveBlock's is Game::explode's; LivingEntity.dropFromLootTable.
//
// An entity is its slot in the entity table here, and is found again by it at every question.
#include "server/items/loot_level.hpp"

#include <algorithm>

#include "entity/bucketed.hpp"
#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "server/commands/data_access.hpp"
#include "server/dimensions.hpp"
#include "server/entities/fishing.hpp"
#include "server/items/slots.hpp"
#include "server/mobs/cubes.hpp"
#include "server/records/advancements.hpp"
#include "server/records/criteria.hpp"
#include "server/records/recipe_book.hpp"
#include "server/records/scores.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
namespace comp = item::component;
namespace ed = gen::entity_data;

// What waits for the places its maps lead to (wait_for_maps).
struct Game::Tables::Waiting {
    u32 id = 0;
    bool chest = false;  // the container at `pos`; else a line
    proto::BlockPos pos{};
    cmd::Source source;
    std::string line;     // the whole of it: its command is run for `source`, which what stands in front has made
    bool forked = false;  // (Invocation::forked: what is wrong with it is told to nobody, later as well)
    std::vector<MapPlace> places;
    u32 again = 0;  // how often it was begun again
};
struct Game::TableWaits::State {
    std::vector<std::unique_ptr<Tables::Waiting>> list;
    std::vector<std::unique_ptr<Tables::Waiting>> ready;  // lines whose places are known (run_lines)
    const Tables::Waiting* now = nullptr;                 // the one that is carried out again, with its places known
    u32 ids = 0;
};

// ---------------------------------------------------------------------------- the level

struct Game::Tables::Level final : LootLevel {
    explicit Level(Game& game) : g(game) {}
    Game& g;
    std::vector<MapPlace> wanted;                   // maps whose places nobody has looked for
    const std::vector<MapPlace>* places = nullptr;  // ...and those that are known, for a line that is run again

    u32 row(u32 slot) const { return slot == kNobody ? kNone : g.ents_.by_slot(slot); }
    u32 slot_of(u32 row) const { return row == kNone ? kNobody : g.ents_.slot[row]; }

    const packs::Library* packs() override { return g.library_.get(); }
    std::string_view dimension() override { return kDimensions[g.dimension_].name; }
    bool raining() override { return g.raining(); }
    bool thundering() override { return g.thundering(); }
    i64 clock(u32 clock) override { return clock < std::size(g.clocks_) ? g.clocks_[clock].total_ticks : 0; }

    // Level.isLoaded: in a chunk that is there, at a height that is built in.
    bool loaded(BlockPos p) override {
        return p.y >= g.world_.min_y() && p.y <= g.world_.max_y() && g.world_.find(p.x >> 4, p.z >> 4) != nullptr;
    }
    world::BlockState state(BlockPos p) override { return g.world_.block(p.x, p.y, p.z); }
    u32 fluid(BlockPos p, i32& level, bool& falling) override {
        const u32 f = gen::state::kFluid[state(p)];
        level = gen::fluid::kAmount[f], falling = (gen::fluid::kFlags[f] & gen::fluid::kIsFalling) != 0;
        return gen::fluid::kType[f];
    }
    u32 biome(BlockPos p) override { return g.biome_at(p.x, p.y, p.z); }
    bool in_structure(BlockPos p, const std::vector<u16>& of) override {
        const world::Chunk* const c = g.world_.find(p.x >> 4, p.z >> 4);
        if (!c) return false;
        const auto boxes = world::boxes_of(*c);
        return std::any_of(boxes.begin(), boxes.end(), [&](const world::StructureBox& b) {
            return b.whole == 0 && std::find(of.begin(), of.end(), b.structure) != of.end() &&
                   b.contains(static_cast<u32>(p.x) & 15, p.y, static_cast<u32>(p.z) & 15);
        });
    }
    bool smoky(BlockPos p) override { return g.smoky(p); }
    i32 light(BlockPos p) override { return static_cast<i32>(g.raw_brightness(p)); }
    bool sees_sky(BlockPos p) override { return g.sees_sky(p); }

    bool block_entity(BlockPos p) override { return g.world_.block_entity(p.x, p.y, p.z) != nullptr; }
    bool block_tag(BlockPos p, base::ByteBuf& out) override { return g.save_block_entity(p.x, p.y, p.z, out) == Saved::kOk; }
    bool block_component(BlockPos p, u32 type, base::ByteBuf& value) override { return g.block_entity_component(p, type, value); }
    bool block_name(BlockPos p, std::vector<u8>& text) override {
        base::ByteBuf name;
        if (g.block_entity_component(p, comp::kCustomName, name)) {
            text.assign(name.data, name.data + name.len);
            return true;
        }
        // (Nameable without one. What is neither has no name to take away either: a sign, a skull.)
        const u32 kind = world::block_info_of(state(p)).kind;
        text.clear();
        return block_entity(p) && (chest_kind(kind) || kind == gen::block_kind::kFurnace);
    }
    std::unique_ptr<SlotHolder> block_slots(BlockPos p) override {
        auto slots = std::make_unique<Slots::OfBlock>(g, p);
        if (slots->look() != Slots::OfBlock::kContainer) return nullptr;
        return slots;
    }

    // ---- somebody
    u32 type(u32 who) override {
        const u32 r = row(who);
        return r == kNone ? 0 : g.ents_.type[r];
    }
    void place(u32 who, double (&at)[3]) override {
        const u32 r = row(who);
        if (r == kNone) return LootLevel::place(who, at);
        at[0] = g.ents_.x[r], at[1] = g.ents_.y[r], at[2] = g.ents_.z[r];
    }
    Flags flags(u32 who) override {
        namespace flag = entity::shared_flag;
        Flags f;
        const u32 r = row(who);
        if (r == kNone) return f;
        const auto shared = [&](u32 bit) { return (g.ents_.shared_flags[r] >> bit & 1) != 0; };
        const entity::Cold* const c = g.ents_.cold(r);
        f.living = g.living(r);
        f.on_ground = who < g.movers_.size() ? g.stands_on_ground(r) : (g.ents_.flags[r] & entity::flag::kOnGround) != 0;
        f.on_fire = g.on_fire(r);
        f.sneaking = g.ents_.pose[r] == gen::pose::kCrouching;  // isCrouching
        f.sprinting = shared(flag::kSprinting), f.swimming = shared(flag::kSwimming);
        f.flying = r < g.players_.size() && g.players_[r].flying;
        f.fall_flying = shared(flag::kFallFlying);
        f.baby = c && g.is_small(r, *c);
        f.in_water = r < g.players_.size() ? g.in_water(r) : g.in_any_water(r);
        return f;
    }
    BlockPos below(u32 who, float offset) const {  // Entity.getOnPos(offset)
        const u32 r = row(who);
        if (r == kNone) return {};
        const i32 y = floor_int(g.ents_.y[r] - static_cast<double>(offset));
        if (who < g.movers_.size() && g.movers_[who].body.has_support) {
            const auto& on = g.movers_[who].body.support;
            const BlockPos held{on[0], on[1], on[2]};
            // "if (offset <= 1.0E-5f) return it": deeper it is that block for a fence no more, for a wall and a gate still.
            if (offset <= 1.0E-5f) return held;
            const u32 kind = world::block_info_of(g.world_.block(held.x, held.y, held.z)).kind;
            if (kind == gen::block_kind::kWall || kind == gen::block_kind::kGate) return held;
            return {held.x, y, held.z};
        }
        return {floor_int(g.ents_.x[r]), y, floor_int(g.ents_.z[r])};
    }
    BlockPos on_pos(u32 who) override { return below(who, 1.0E-5f); }
    BlockPos slowed_at(u32 who) override { return below(who, 0.500001f); }
    void movement(u32 who, double (&v)[3], double& fall) override {
        const u32 r = row(who);
        if (r == kNone) return LootLevel::movement(who, v, fall);
        const std::array<double, 3> known = g.known_movement(r);
        std::copy(known.begin(), known.end(), v);
        fall = who < g.movers_.size() ? g.movers_[who].body.fall_distance : 0.0;
    }
    void effects(u32 who, std::vector<EffectFacts>& out) override {
        if (row(who) == kNone) return;
        for (const entity::Active& a : g.ents_.effects.list(who))
            out.push_back({a.now.effect, a.now.amplifier, a.now.duration, (a.now.flags & 1) != 0, (a.now.flags & 2) != 0});
    }
    ItemStack worn(u32 who, u32 slot) override {
        const u32 r = row(who);
        return r == kNone ? ItemStack() : g.equipment(r, slot);
    }
    i32 ticks(u32 who) override {
        const u32 r = row(who);
        return r == kNone ? 0 : g.tick_count(r);
    }
    u32 vehicle(u32 who) override {
        const u32 r = row(who);
        return r == kNone ? kNobody : slot_of(g.vehicle_of(r));
    }
    void passengers(u32 who, std::vector<u32>& out) override {
        const u32 r = row(who);
        if (r == kNone || !g.ents_.mounted(r)) return;
        for (const u32 slot : g.ents_.riding.passengers(who))
            if (g.ents_.by_slot(slot) != kNone) out.push_back(slot);
    }
    u32 target(u32 who) override {
        const u32 r = row(who);
        const ai::Mind* const mind = r == kNone ? nullptr : g.mind_of(who);
        return mind ? slot_of(g.target_of(r, *mind)) : kNobody;
    }
    std::string team(u32 who) override {
        const u32 r = row(who);
        return r == kNone ? std::string() : std::string(g.team_name(g.team_of(r)));
    }
    const std::vector<std::string>* tags(u32 who) override {
        const u32 r = row(who);
        const entity::Cold* const c = r == kNone ? nullptr : g.ents_.cold(r);
        return c ? &c->tags : nullptr;
    }
    bool entity_tag(u32 who, base::ByteBuf& out) override {
        const u32 r = row(who);
        return r != kNone && g.save_entity(r, out) == Saved::kOk;
    }
    bool entity_component(u32 who, u32 type, base::ByteBuf& value) override;
    bool entity_name(u32 who, std::vector<u8>& text) override {
        const u32 r = row(who);
        if (r == kNone) return false;
        const entity::Cold* const c = g.ents_.cold(r);
        text = c ? c->name : std::vector<u8>();
        return true;
    }
    std::string score_name(u32 who) override {
        const u32 r = row(who);
        return r == kNone ? std::string() : Scores::name_of(g, r);
    }
    std::unique_ptr<SlotHolder> slots(u32 who) override {
        if (row(who) == kNone) return nullptr;
        return std::make_unique<Slots::OfEntity>(g, who);
    }
    u32 of_damage(u32 slot) override { return slot == entity::kNoEntity || g.ents_.by_slot(slot) == kNone ? kNobody : slot; }
    i32 cube_size(u32 who) override {
        const u32 r = row(who);
        return r != kNone && CubeCode::is_cube(g.ents_.type[r]) ? CubeCode::size(g, r) : -1;
    }
    i32 open_water(u32 who) override {
        const u32 r = row(who);
        if (r == kNone || g.ents_.type[r] != entity_type::kFishingBobber) return -1;
        const FishingHook* const h = g.hooks_.find(who);
        return h ? static_cast<i32>(h->open_water) : -1;
    }
    i32 raider(u32 who) override {
        const u32 r = row(who);
        return r == kNone || !g.raider_own(r) ? -1 : (g.has_raid(r) ? 1 : 0) | (g.is_captain(r) ? 2 : 0);
    }
    i32 sheared(u32 who) override {
        const u32 r = row(who);
        if (r == kNone || g.ents_.type[r] != entity_type::kSheep) return -1;
        const entity::Cold* const c = g.ents_.cold(r);
        return c && (c->wool & 16) ? 1 : 0;
    }
    i32 fires(u32 who) override {
        for (const Bolt& b : g.bolts_)
            if (b.slot == who) return b.fires;
        return -1;
    }
    void struck(u32 who, std::vector<u32>& out) override {
        for (const Bolt& b : g.bolts_)
            if (b.slot == who)
                for (const entity::Handle h : b.hit)
                    if (const u32 r = g.ents_.resolve(h); r != kNone) out.push_back(g.ents_.slot[r]);
    }

    // ---- of a player
    u32 player_row(u32 who) const {
        const u32 r = row(who);
        return r < g.players_.size() ? r : kNone;
    }
    bool player(u32 who, PlayerFacts& f) override {
        const u32 pi = player_row(who);
        if (pi == kNone) return false;
        const Player& p = g.players_[pi];
        f.level = p.xp.level, f.food = p.food.level, f.saturation = p.food.saturation, f.mode = static_cast<u32>(p.mode);
        for (u32 i = 0; i < std::size(f.input); ++i)
            f.input[i] = (p.input >> i & 1) != 0;  // (sb::PlayerInput's bits, in this order)
        return true;
    }
    i32 stat(u32 who, u32 id) override {
        const u32 pi = player_row(who);
        return pi == kNone ? 0 : g.players_[pi].records.stats.get(id);
    }
    bool knows_recipe(u32 who, std::string_view id) override {
        const u32 pi = player_row(who);
        const RecipeNumber recipe = find_recipe(id);
        return pi != kNone && recipe != kNoRecipe && g.players_[pi].records.recipes.knows(recipe);
    }
    i32 advancement(u32 who, std::string_view id, const std::string* criterion) override {
        const u32 pi = player_row(who), number = advancement::find(id);
        if (pi == kNone || number == advancement::kNone) return -1;
        const Advancements& has = g.players_[pi].records.advancements;
        if (!criterion) return has.done(number) ? 1 : 0;
        const u32 of = advancement::criterion(number, *criterion);
        return of == advancement::kNone ? -1 : has.met(of) ? 1 : 0;
    }
    u32 looked_at(u32 who) override {
        const u32 pi = player_row(who);
        return pi == kNone ? kNobody : slot_of(Criteria::looked_at(g, pi));
    }
    bool profile(u32 who, base::ByteBuf& value) override {
        const u32 pi = player_row(who);
        if (pi == kNone) return false;
        // ResolvableProfile.STREAM_CODEC of one that is resolved: whole - its UUID, its name, its properties -, and nothing of
        // a skin's own (PlayerSkin.Patch: three textures and a model, each of which may be).
        const std::vector<u8>& wire = g.players_[pi].profile_wire;
        const u8 whole = 1, none[4] = {0, 0, 0, 0};
        value.append(&whole, 1);
        value.append(wire.data(), wire.size());
        value.append(none, sizeof none);
        return true;
    }

    // ---- the server
    bool score(std::string_view holder, std::string_view objective, i32& value) override {
        const Scoreboard::Held board(g.shared_.scoreboard());
        const Score* const s = board.objective(objective) ? board.score(holder, objective) : nullptr;
        if (s) value = s->value;
        return s != nullptr;
    }
    bool storage(std::string_view id, base::ByteBuf& out) override {
        DataTarget target;
        target.kind = DataTarget::kStorage;
        target.storage = id;
        text::Text why;
        return DataAccess::get(g, target, out, why);
    }
    bool resolve(u32 who, std::vector<u8>& text) override {
        const u32 r = row(who);
        if (r == kNone) return false;
        // createCommandSourceStackForNameResolution, withPermission(GAMEMASTER)
        cmd::Source source = r < g.players_.size() ? g.source_of(r) : cmd::Source{};
        source.level = cmd::kGamemasters, source.silent = true, source.dimension = static_cast<u8>(g.dimension_);
        source.x = g.ents_.x[r], source.y = g.ents_.y[r], source.z = g.ents_.z[r];
        source.yaw = g.ents_.yaw[r], source.pitch = g.ents_.pitch[r];
        source.entity = g.ents_.handle(r), source.uuid = g.ents_.uuid[r];
        return Scores::resolve(g, text, source, r, nullptr);
    }
    ItemStack make_map(const ItemStack& stack, const MapWanted& map, const double (&at)[3]) override {
        const BlockPos from{floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
        const auto same = [&](const MapPlace& p) {
            return p.from == from && p.wanted.structures == map.structures && p.wanted.radius == map.radius &&
                   p.wanted.skip == map.skip;
        };
        if (places) {
            const auto its = std::find_if(places->begin(), places->end(), same);
            if (its != places->end())
                return its->found ? g.found_map(stack, map.decoration, map.zoom, its->at, its->watery) : stack;
        }
        // (Of several that ask for the same place the first finds it for all: vanilla looks again for each, and finds another
        // where those a map leads to are passed over.)
        if (std::none_of(wanted.begin(), wanted.end(), same)) {
            MapPlace& p = wanted.emplace_back();
            p.wanted = map, p.from = from;
        }
        return stack;
    }
};

// Entity.get(type), of its class: what a mob is one of, as an item's component has it. (Of what a class has no component for it
// is null, and so it is of the ones a type has by itself: EntityType.components() is empty for all of the jar's.)
bool Game::Tables::Level::entity_component(u32 who, u32 type, base::ByteBuf& value) {
    const u32 r = row(who);
    if (r == kNone) return false;
    const entity::Cold* const c = g.ents_.cold(r);
    const auto bytes = [&](const std::vector<u8>* v) {
        if (!v || v->empty()) return false;
        value.append(v->data(), v->size());
        return true;
    };
    const auto number = [&](i64 v) {
        value.commit(put_varint(value.reserve(kVarIntMaxBytes), static_cast<u32>(v)));
        return true;
    };
    if (type == comp::kCustomName) return bytes(c ? &c->name : nullptr);
    if (type == comp::kCustomData) {  // (`data`, of who has none: CustomData.EMPTY)
        if (bytes(c ? &c->data : nullptr)) return true;
        constexpr u8 kEmpty[] = {nbt::kCompound, nbt::kEnd};
        value.append(kEmpty, sizeof kEmpty);
        return true;
    }
    const u32 is = g.ents_.type[r];
    const entity::Variants v = entity::variants_of(is);
    const auto variant = [&] { return number(c && c->variant ? c->variant - 1 : v.standard); };
    const auto sound = [&] { return number(c && c->sound ? c->sound - 1 : v.sound_standard); };
    const auto shown = [&](u32 data) { return number(g.ents_.shown(r, data)); };
    const auto coat = [&](i32 mask) { return number((c ? c->horse_variant : 0) & mask); };
    switch (is) {
        case entity_type::kCow: return type == comp::kCowVariant ? variant() : type == comp::kCowSoundVariant && sound();
        case entity_type::kPig: return type == comp::kPigVariant ? variant() : type == comp::kPigSoundVariant && sound();
        case entity_type::kChicken:
            return type == comp::kChickenVariant ? variant() : type == comp::kChickenSoundVariant && sound();
        case entity_type::kWolf:
            return type == comp::kWolfVariant        ? variant()
                   : type == comp::kWolfSoundVariant ? sound()
                                                     : type == comp::kWolfCollar && shown(ed::wolf::kCollarColor);
        case entity_type::kCat:
            return type == comp::kCatVariant        ? variant()
                   : type == comp::kCatSoundVariant ? sound()
                                                    : type == comp::kCatCollar && shown(ed::cat::kCollarColor);
        case entity_type::kFrog: return type == comp::kFrogVariant && variant();
        case entity_type::kMooshroom: return type == comp::kMooshroomVariant && variant();
        case entity_type::kZombieNautilus: return type == comp::kZombieNautilusVariant && variant();
        case entity_type::kSheep: return type == comp::kSheepColor && number(c ? c->wool & 15 : 0);
        case entity_type::kShulker:  // "castComponentValue(type, getColor())": of one that has none, null
            return type == comp::kShulkerColor && c && c->variant && number(c->variant - 1);
        case entity_type::kHorse: return type == comp::kHorseVariant && coat(255);
        case entity_type::kLlama:
        case entity_type::kTraderLlama: return type == comp::kLlamaVariant && coat(-1);
        case entity_type::kFox: return type == comp::kFoxVariant && shown(ed::fox::kType);
        case entity_type::kParrot: return type == comp::kParrotVariant && shown(ed::parrot::kVariant);
        case entity_type::kRabbit: return type == comp::kRabbitVariant && shown(ed::rabbit::kType);
        case entity_type::kAxolotl: return type == comp::kAxolotlVariant && number(g.figure(r));
        case entity_type::kSalmon: return type == comp::kSalmonSize && number(g.figure(r));
        case entity_type::kTropicalFish: {
            const u32 fish = static_cast<u32>(g.figure(r));
            return type == comp::kTropicalFishPattern     ? number(fish & 0xFFFF)
                   : type == comp::kTropicalFishBaseColor ? number(fish >> 16 & 0xFF)
                                                          : type == comp::kTropicalFishPatternColor && number(fish >> 24);
        }
        case entity_type::kVillager:
        case entity_type::kZombieVillager:
            return type == comp::kVillagerVariant && number(c ? c->villager_type : entity::kPlainsVillager);
        default: return false;
    }
}

// ---------------------------------------------------------------------------- a context

struct Game::Tables::Asked::Source {
    Game& g;
    enum By : u8 { kLevel, kSequence, kSeed } by = kLevel;
    std::optional<Shared::Held> held;
    std::string name;
    worldgen::XoroshiroRandom sequence{1, 1};
    worldgen::LegacyRandom seeded{0};
};

Game::Tables::Asked::Asked(Game& game)
    : level_(std::make_unique<Level>(game)),
      source_(new Source{game, Source::kLevel, {}, {}}),
      ctx{*level_,
          {source_.get(),
           [](void* user, i32 bound) {
               Source& s = *static_cast<Source*>(user);
               return s.by == Source::kSequence ? s.sequence.next_int(bound)
                      : s.by == Source::kSeed   ? s.seeded.next_int(bound)
                                                : static_cast<i32>(s.g.random_int(static_cast<u32>(bound)));
           },
           [](void* user) {
               Source& s = *static_cast<Source*>(user);
               return s.by == Source::kSequence ? s.sequence.next_float()
                      : s.by == Source::kSeed   ? s.seeded.next_float()
                                                : s.g.random_float();
           }},
          [](void* user) {
              Source& s = *static_cast<Source*>(user);
              return s.by == Source::kSequence ? s.sequence.next_boolean()
                     : s.by == Source::kSeed   ? s.seeded.next_boolean()
                                               : s.g.random_int(2) != 0;
          }} {
    if (const TableWaits::State* const s = game.table_waits_.state.get(); s && s->now) level_->places = &s->now->places;
}

Game::Tables::Asked::~Asked() {
    // (Found again: a table that was run on the way may have begun another sequence. What a line that waits for its maps has
    // drawn is drawn again when it is run again.)
    if (source_->by != Source::kSequence || wants_maps()) return;
    RandomSequence& kept = source_->held->sequence(source_->name);
    kept.lo = source_->sequence.lo, kept.hi = source_->sequence.hi;
}

void Game::Tables::Asked::draws_of(const LootTable& table, i64 seed) {
    if (seed != 0) {
        source_->by = Source::kSeed;
        source_->seeded = worldgen::LegacyRandom(seed);
    } else if (!table.random_sequence.empty()) {
        source_->by = Source::kSequence;
        source_->name = table.random_sequence;
        source_->held.emplace(source_->g.shared_);
        const RandomSequence& kept = source_->held->sequence(source_->name);
        source_->sequence = worldgen::XoroshiroRandom(kept.lo, kept.hi);
    }
}

void Game::Tables::Asked::who(LootTarget as, u32 row) { ctx.of(as) = level_->slot_of(row); }
void Game::Tables::Asked::block(BlockPos pos, world::BlockState state) {
    ctx.has_state = true, ctx.state = state, ctx.block = pos;
    ctx.has_entity = level_->block_entity(pos);
}
void Game::Tables::Asked::drops_of_block() {
    ctx.dynamic_user = this;
    ctx.dynamic = [](void* user, std::string_view name, std::vector<ItemStack>& out) {
        Asked& a = *static_cast<Asked*>(user);
        Game& g = a.level_->g;
        const u32 kind = world::block_info_of(a.ctx.state).kind;
        if (!a.ctx.has_entity) return;
        if (name == "minecraft:sherds" && kind == gen::block_kind::kDecoratedPot) {
            g.pot_sherds(a.ctx.block, out);
        } else if (name == "minecraft:contents" && kind == gen::block_kind::kShulkerBox) {
            // "for (i < getContainerSize()) output.accept(getItem(i))": its empty places too
            if (const std::unique_ptr<SlotHolder> its = a.level_->block_slots(a.ctx.block))
                for (i32 i = 0; its->has(i); ++i) out.push_back(its->get(i));
        }
    };
}
bool Game::Tables::Asked::wants_maps() const { return !level_->wanted.empty(); }

// ---------------------------------------------------------------------------- what a line asks

void Game::Tables::source_of(Asked& asked, const cmd::Source& source) {
    asked.origin(source.x, source.y, source.z);
    asked.who(LootTarget::kThis, asked.level_->g.entity_of(source));
}
bool Game::Tables::alone(const cmd::Invocation& in) { return !in.part && !in.stacks; }

bool Game::Tables::holds(Game& g, const LootCondition& condition, const cmd::Source& source) {
    Asked asked(g);
    source_of(asked, source);
    return server::holds(condition, asked.ctx);
}

bool Game::Tables::selects(Game& g, std::string_view predicate, bool inverted, u32 row) {
    const LootCondition* const condition = named_condition(g.library_.get(), predicate);
    if (!condition) return false;
    Asked asked(g);
    asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
    asked.who(LootTarget::kThis, row);
    return server::holds(*condition, asked.ctx) != inverted;
}

// ---------------------------------------------------------------------------- where the game draws

bool Game::Tables::look_again(Game& g) {
    if (g.tables_version_ != g.library_->version) {
        g.tables_version_ = g.library_->version;
        g.tables_changed_ = tables_changed_by(*g.library_);
    }
    return !g.tables_changed_.empty();
}

const LootTable* Game::Tables::in_place_of(Game& g, u32 table) {
    if (LIKELY(!any_changed(g)) || table == kNoTable || !g.tables_changed_[table]) return nullptr;
    return named_loot_table(g.library_.get(), jar_table_name(table));
}
const LootTable* Game::Tables::in_place_of_row(Game& g, u32 row) {
    if (LIKELY(!any_changed(g))) return nullptr;
    const auto* const at = std::lower_bound(std::begin(gen::loot::kNamedRows), std::end(gen::loot::kNamedRows), row,
                                            [](const gen::loot::NamedRow& r, u32 n) { return r.table < n; });
    return at != std::end(gen::loot::kNamedRows) && at->table == row ? in_place_of(g, jar_table_named(at->name)) : nullptr;
}
const LootTable* Game::Tables::named(Game& g, std::string_view id, bool rows) {
    if (id.find(':') == std::string_view::npos) return named(g, "minecraft:" + std::string(id), rows);
    const u32 jar = jar_table_named(id);
    if (jar == kNoTable) return g.library_->loot_table(id);
    return rows ? in_place_of(g, jar) : named_loot_table(g.library_.get(), id);
}

// BlockBehaviour.getDrops(state, params): ORIGIN, TOOL, BLOCK_STATE, BLOCK_ENTITY, THIS_ENTITY and EXPLOSION_RADIUS.
void Game::Tables::block(Game& g, const LootTable& table, world::BlockState state, BlockPos pos, const ItemStack& tool,
                         u32 breaker, bool interact, const float* radius, std::vector<ItemStack>& out) {
    Asked asked(g);
    asked.middle_of(pos);
    asked.block(pos, state);
    asked.drops_of_block();
    asked.who(interact ? LootTarget::kInteractingEntity : LootTarget::kThis, breaker);
    asked.ctx.tool = &tool;
    asked.ctx.explosion_radius = radius;
    asked.draws_of(table);
    random_items(table, asked.ctx, out);
    std::erase_if(out, [](const ItemStack& s) { return s.empty(); });  // (what is dropped is nothing, then)
}

// LivingEntity.dropFromLootTable(level, source, playerKilled, lootTable, output). `player`: LAST_DAMAGE_PLAYER, whose luck it is
// ("params.withParameter(LAST_DAMAGE_PLAYER, player).withLuck(player.getLuck())"); kNone: nobody's.
void Game::Tables::death(Game& g, const LootTable& table, u32 row, const DamageSource& source, u32 player, i64 seed,
                         std::vector<ItemStack>& out) {
    Asked asked(g);
    const auto row_of = [&](u32 slot) { return slot == entity::kNoEntity ? kNone : g.ents_.by_slot(slot); };
    asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
    asked.who(LootTarget::kThis, row);
    asked.who(LootTarget::kAttacker, row_of(source.cause));
    asked.who(LootTarget::kDirectAttacker, row_of(source.direct));
    asked.who(LootTarget::kAttackingPlayer, player);
    asked.ctx.damage = &source;
    if (player != kNone) asked.ctx.luck = static_cast<float>(g.ents_.attrs.value(g.ents_.slot[player], entity::attr::kLuck));
    asked.draws_of(table, seed);
    random_items(table, asked.ctx, out);
    std::erase_if(out, [](const ItemStack& s) { return s.empty(); });
}

// LivingEntity.dropFromShearingLootTable (ORIGIN, THIS_ENTITY, TOOL), dropFromGiftLootTable (the first two). (Of
// dropFromEntityInteractLootTable, which is the armadillo's brushing alone, the mob is TARGET_ENTITY: it is that of all of them
// here.)
void Game::Tables::of_mob(Game& g, const LootTable& table, u32 row, const ItemStack* tool, std::vector<ItemStack>& out) {
    Asked asked(g);
    asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
    asked.who(LootTarget::kThis, row);
    asked.who(LootTarget::kTargetEntity, row);
    asked.ctx.tool = tool;
    asked.draws_of(table);
    random_items(table, asked.ctx, out);
    std::erase_if(out, [](const ItemStack& s) { return s.empty(); });
}

// FishingHook.retrieve: ORIGIN, TOOL, THIS_ENTITY - the hook - "and withLuck(this.luck + owner.getLuck())".
void Game::Tables::fishing(Game& g, const LootTable& table, u32 hook, const double (&at)[3], const ItemStack& rod, float luck,
                           std::vector<ItemStack>& out) {
    Asked asked(g);
    asked.origin(at);
    asked.who(LootTarget::kThis, hook);
    asked.ctx.tool = &rod, asked.ctx.luck = luck;
    asked.draws_of(table);
    random_items(table, asked.ctx, out);
    std::erase_if(out, [](const ItemStack& s) { return s.empty(); });
}

void Game::Tables::roll(Game& g, const LootTable& table, LootDraws by, const BlockPos* at, i64 seed,
                        std::vector<ItemStack>& out) {
    Asked asked(g);
    if (at) asked.middle_of(*at);
    if (by != LootDraws::kLevel) asked.draws_of(table, by == LootDraws::kSeed ? seed : 0);
    random_items(table, asked.ctx, out);
    std::erase_if(out, [](const ItemStack& s) { return s.empty(); });
}

bool Game::Tables::fill(Game& g, const LootTable& table, i64 seed, BlockPos pos, ItemStack* slots, u32 n, bool one, u32 opener,
                        bool may_wait) {
    Asked asked(g);
    asked.middle_of(pos);
    if (opener != kNone) {
        asked.who(LootTarget::kThis, opener);
        asked.ctx.luck = static_cast<float>(g.ents_.attrs.value(g.ents_.slot[opener], entity::attr::kLuck));
    }
    asked.draws_of(table, seed);
    if (one) {  // BrushableBlockEntity: "switch (loot.size()) { case 0: EMPTY; default: loot.getFirst() }"
        std::vector<ItemStack> made;
        random_items(table, asked.ctx, made);
        if (!made.empty()) slots[0] = made.front();
        return true;
    }
    std::vector<ItemStack> filled(slots, slots + n);
    fill_from(table, asked.ctx, filled.data(), n);
    if (may_wait && wait_for_chest(g, pos, asked)) return false;
    std::move(filled.begin(), filled.end(), slots);
    return true;
}

u32 Game::Tables::as_drops(const std::vector<ItemStack>& stacks, loot::Drop* out) {
    u32 n = 0;
    for (const ItemStack& s : stacks) {
        if (n == loot::kMaxDrops) break;
        loot::Drop& d = out[n++] = loot::Drop{s.item(), static_cast<i32>(s.count()), false};
        if (s.has_patch()) d.shaped = s.with_count(1);
    }
    return n;
}

// ---------------------------------------------------------------------------- maps

Game::TableWaits::TableWaits() = default;
Game::TableWaits::~TableWaits() = default;

bool Game::Tables::wait(Game& g, std::unique_ptr<Waiting> what, Asked& asked) {
    std::vector<MapPlace>& wanted = asked.level_->wanted;
    if (!g.table_waits_.state) g.table_waits_.state = std::make_unique<TableWaits::State>();
    TableWaits::State& all = *g.table_waits_.state;
    // (A table that draws again may want other maps than it did: three times over it is looked for, and then a map is what it is
    // where there is no such place.)
    if (all.now) what->again = all.now->again + 1, what->places = all.now->places;
    if (wanted.size() > kMostMaps || what->again > 3 || all.list.size() >= kMostWaits || !g.noise_generator_ ||
        !g.noise_generator_->has_starts() || g.locating_.stopped) {
        wanted.clear();
        return false;
    }
    what->id = ++all.ids;
    const usize first = what->places.size();
    for (const MapPlace& p : wanted) what->places.push_back(p);
    Waiting& waits = *all.list.emplace_back(std::move(what));
    for (usize i = first; i < waits.places.size(); ++i) {
        const MapPlace& p = waits.places[i];
        worldgen::Search search;  // "level.findNearestMapStructure(destination, lootBlockPos, searchRadius, skipKnownStructures)"
        search.wanted = p.wanted.structures;
        search.x = p.from.x, search.y = p.from.y, search.z = p.from.z;
        search.max_radius = p.wanted.radius, search.zoom = p.wanted.zoom, search.skip_known = p.wanted.skip;
        if (p.wanted.skip) g.known_starts(search);
        g.queue_search_for(static_cast<u64>(waits.id) << 32 | i, std::move(search), &Tables::found);
    }
    return true;
}

void Game::Tables::found(Game& g, entity::Handle which, const worldgen::Search& search) {
    TableWaits::State& all = *g.table_waits_.state;
    const auto its = std::find_if(all.list.begin(), all.list.end(), [&](const auto& w) { return w->id == which >> 32; });
    if (its == all.list.end()) return;
    std::vector<MapPlace>& places = (*its)->places;
    MapPlace& p = places[static_cast<usize>(which & 0xFFFFFFFF)];
    g.claim_starts(search);
    p.done = true, p.found = search.found, p.watery = search.watery;
    std::copy_n(search.at, 3, p.at);
    if (!std::all_of(places.begin(), places.end(), [](const MapPlace& x) { return x.done; })) return;
    std::unique_ptr<Waiting> what = std::move(*its);
    all.list.erase(its);
    // (A line may reach into another dimension, and this may be the middle of anything: it is done where lines are.)
    if (!what->chest) return all.ready.push_back(std::move(what));
    const Waiting* const was = std::exchange(all.now, what.get());
    const world::BlockEntityRef* const ref = g.world_.block_entity(what->pos.x, what->pos.y, what->pos.z);
    if (ref && !(ref->data & kOpaqueBlockEntity) && g.has_loot_table(ref->data)) g.unpack_loot(ref->data);
    all.now = was;
}

// In the order their places were found. (One that wants other maps than it did waits again, and is not among these.)
void Game::Tables::run_lines(Game& g) {
    TableWaits::State& all = *g.table_waits_.state;
    std::vector<std::unique_ptr<Waiting>> ready;
    ready.swap(all.ready);
    for (const std::unique_ptr<Waiting>& what : ready) {
        all.now = what.get();
        g.do_command(what->source, what->line, what->source.level, what->forked);
        all.now = nullptr;
    }
}
bool Game::Tables::lines_ready(const Game& g) { return g.table_waits_.state && !g.table_waits_.state->ready.empty(); }
void Game::Tables::stop_lines(Game& g) {
    if (!g.table_waits_.state) return;
    TableWaits::State& all = *g.table_waits_.state;
    for (auto* const list : {&all.ready, &all.list})
        for (const std::unique_ptr<Waiting>& what : *list)
            if (!what->chest) g.not_done(what->source, what->line);
    all.ready.clear();
    all.list.clear();
}
const void* Game::Tables::carrying_out(Game& g, const void* what) {
    return g.table_waits_.state ? std::exchange(g.table_waits_.state->now, static_cast<const Waiting*>(what)) : nullptr;
}

bool Game::Tables::wait_for_maps(cmd::Invocation& in, Asked& asked) {
    if (!asked.wants_maps() || !alone(in)) return false;
    auto held = std::make_unique<Waiting>();
    held->source = in.source, held->line = in.input, held->forked = in.forked;
    return wait(in.game, std::move(held), asked);
}
bool Game::Tables::wait_for_chest(Game& g, BlockPos pos, Asked& asked) {
    if (!asked.wants_maps()) return false;
    auto held = std::make_unique<Waiting>();
    held->chest = true, held->pos = pos;
    return wait(g, std::move(held), asked);
}
bool Game::Tables::again(const Game& g) { return g.table_waits_.state && g.table_waits_.state->now; }
bool Game::Tables::chest_waits(Game& g, BlockPos pos) {
    if (LIKELY(!g.table_waits_.state)) return false;
    const auto& list = g.table_waits_.state->list;
    return std::any_of(list.begin(), list.end(), [&](const auto& w) { return w->chest && w->pos == pos; });
}

}  // namespace server
