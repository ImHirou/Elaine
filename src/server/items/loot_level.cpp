// SPDX-License-Identifier: GPL-3.0-or-later
// The game, as a loot table that is read while the server runs asks it (server/items/loot_level.hpp): each question by what
// answers it for the rest of the game, so that a predicate says of a cow what the tracker shows of it. From the 26.3 jar, what is
// asked and of whom: LootParams and LootContext.Builder; Entity.get(DataComponentType) and its overrides (Chicken, Cow, Pig,
// Wolf, Cat, Frog, MushroomCow, Sheep, Shulker, Horse, Llama, Fox, Axolotl, Salmon, TropicalFish, ZombieNautilus, Villager,
// ZombieVillager, Parrot, Rabbit, Painting, Cushion, AreaEffectCloud, Mannequin, SulfurCube), Entity.getOnPos,
// NbtPredicate.getEntityTagToCompare, Nameable; ExecuteCommand.checkCustomPredicate, EntitySelectorOptions ("predicate");
// BlockBehaviour.getDrops, ShulkerBoxBlock.getDrops, DecoratedPotBlock.getDrops, BeehiveBlock's is Game::explode's;
// LivingEntity.dropFromLootTable.
//
// An entity is its slot in the entity table here, and is found again by it at every question.
#include "server/items/loot_level.hpp"

#include <algorithm>
#include <bit>

#include "entity/bucketed.hpp"
#include "entity/variants.hpp"
#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "item/using.hpp"
#include "server/commands/data_access.hpp"
#include "server/dimensions.hpp"
#include "server/entities/fishing.hpp"
#include "server/items/slots.hpp"
#include "server/items/trade_stock.hpp"
#include "server/mobs/cubes.hpp"
#include "server/packs/environment.hpp"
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
    bool has_finder = false, has_opener = false;
    Uuid finder{};  // whose luck it is filled by: "unpackLootTable(player)"
    Uuid opener{};  // who has clicked it, and how: it opens for them
    u32 hand = 0, face = 0;
    cmd::Source source;
    std::string line;     // the whole of it: its command is run for `source`, which what stands in front has made
    bool forked = false;  // (Invocation::forked: what is wrong with it is told to nobody, later as well)
    std::vector<MapPlace> places;
    u32 again = 0;         // how often it was begun again
    bool at_once = false;  // it is looked for here and now
};
struct Game::TableWaits::State {
    std::vector<std::unique_ptr<Tables::Waiting>> list;
    std::vector<std::unique_ptr<Tables::Waiting>> ready;  // lines whose places are known (run_lines)
    std::unique_ptr<Tables::Waiting> at_once;             // ...and one that has not waited: its handler is about to be run again
    const Tables::Waiting* now = nullptr;                 // the one that is carried out again, with its places known
    u32 ids = 0;
};

// ---------------------------------------------------------------------------- the level

namespace {

// The memory of the last T that went is the next one's: what a player's criteria are asked in is made once an event, and that is
// once a tick where a pack wants it so.
template <class T>
struct OneKept {
    static void* operator new(usize bytes) {
        void* const its = std::exchange(kept().at, nullptr);
        return its ? its : ::operator new(bytes);
    }
    static void operator delete(void* at) {
        if (kept().at) return ::operator delete(at);
        kept().at = at;
    }

  private:
    struct Kept {
        void* at = nullptr;
        ~Kept() { ::operator delete(at); }
    };
    static Kept& kept() {
        static thread_local Kept mine;
        return mine;
    }
};

}  // namespace

struct Game::Tables::Level final : LootLevel, OneKept<Game::Tables::Level> {
    // `line`: it is paid by the line that asks, together with all else it asks (Budget); else by itself, as a draw of the game's
    // own.
    Level(Game& game, bool line, LootWork* purse) : g(game) {
        if (purse)
            work = purse;
        else if (line && g.loot_work_)
            work = g.loot_work_;
        else if (!line)
            own.left = kWorkOfTheGame;
    }
    Game& g;
    std::unique_ptr<DataBudget> budget;  // what the texts and the storages that are asked for have had of it
    std::optional<BlockPos> gone;        // a block that is mined and stands there still: to who asks, `left` does
    world::BlockState left = world::kAir;
    std::vector<MapPlace> wanted;                   // maps whose places nobody has looked for
    const std::vector<MapPlace>* places = nullptr;  // ...and those that are known, for a line that is run again
    // A merchant's set is drawn (Tables::sell). It walks about while a place is looked for, so where it stood is not asked. The
    // places are looked for one at a time, for whether it comes to the next goes by what the last one was; and while not all are
    // known no map is made, for one is there for good.
    struct Sale {
        bool dry = false;    // ...none is made
        bool leads = false;  // "if (!generateStructures) return null": else a map leads nowhere, and nothing is looked for
    };
    std::optional<Sale> sale;

    // Somebody who is gone, of whom nothing is left to ask but what it was (Asked::gone_one).
    static constexpr u32 kGone = kNobody - 1;
    u32 gone_type = 0;
    // Where somebody is, if that is not where the entity table has it (Asked::stands).
    u32 stands = kNobody;
    const double* stands_at = nullptr;

    u32 row(u32 slot) const { return slot >= kGone ? kNone : g.ents_.by_slot(slot); }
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
    world::BlockState state(BlockPos p) override { return UNLIKELY(gone == p) ? left : g.world_.block(p.x, p.y, p.z); }
    u32 fluid(BlockPos p, i32& level, bool& falling) override {
        const u32 f = gen::state::kFluid[state(p)];
        level = gen::fluid::kAmount[f], falling = (gen::fluid::kFlags[f] & gen::fluid::kIsFalling) != 0;
        return gen::fluid::kType[f];
    }
    u32 biome(BlockPos p) override { return g.biome_at(p.x, p.y, p.z); }
    bool in_structure(BlockPos p, const std::vector<u16>& of) override {
        const world::Chunk* const c = g.world_.find(p.x >> 4, p.z >> 4);
        if (!c || !work->pay(static_cast<i64>(8 + of.size()))) return false;
        const auto boxes = world::boxes_of(*c);
        return std::any_of(boxes.begin(), boxes.end(), [&](const world::StructureBox& b) {
            return !b.whole() && std::find(of.begin(), of.end(), b.structure()) != of.end() &&
                   b.contains(static_cast<u32>(p.x) & 15, p.y, static_cast<u32>(p.z) & 15);
        });
    }
    bool smoky(BlockPos p) override { return g.smoky(p); }
    packs::AttributeValue environment(u32 attribute, const double* origin) override {
        namespace environment = gen::environment;
        packs::Surroundings& here = g.surroundings();
        // (A pack may have a thousand tracks run, each with a list as long as it likes: who asks pays for what is there.)
        const auto value = [&](u32 biome) {
            const bool paid = work->pay(4 + static_cast<i64>(here.cost(attribute, biome)));
            return paid ? here.value(attribute, biome) : packs::AttributeValue{};
        };
        const bool placed = environment::kAttributes[attribute].positional;
        if (placed && !origin) return work->pay(4) ? packs::default_value(attribute) : packs::AttributeValue{};
        if (!placed || !here.by_biome(attribute)) return value(~0u);
        const BlockPos at{floor_int(origin[0]), floor_int(origin[1]), floor_int(origin[2])};
        const bool whole = attribute == environment::attribute::kGameplayNaturalMobSpawns;  // isFullResolutionBiomes
        return value(whole ? g.biome_at(at.x, at.y, at.z) : g.noise_biome_at(at.x, at.y, at.z));
    }
    i32 light(BlockPos p) override { return static_cast<i32>(g.raw_brightness(p)); }
    bool sees_sky(BlockPos p) override { return g.sees_sky(p); }

    bool block_entity(BlockPos p) override { return gone != p && g.world_.block_entity(p.x, p.y, p.z) != nullptr; }
    // (What somebody saves as, or has under a component, is as large as it is: it is known, and paid for, when it is there.)
    bool had(base::ByteBuf& out, usize before) {
        const i64 bytes = static_cast<i64>(out.len - before);
        return work->pay(bytes / 8);
    }
    bool block_tag(BlockPos p, base::ByteBuf& out) override {
        const usize before = out.len;
        return work->pay(cost::kSaved) && g.save_block_entity(p.x, p.y, p.z, out) == Saved::kOk && had(out, before);
    }
    bool block_component(BlockPos p, u32 type, base::ByteBuf& value) override {
        const usize before = value.len;
        return work->pay() && g.block_entity_component(p, type, value) && had(value, before);
    }
    // "maybeNameable instanceof Nameable": what is a BaseContainerBlockEntity, a banner, a beacon, an enchanting table. (A head
    // that has a name, a command block, are none.)
    bool block_name(BlockPos p, std::vector<u8>& text) override {
        const u32 kind = world::block_info_of(g.world_.block(p.x, p.y, p.z)).kind;
        text.clear();
        if (!base_container(kind) && !banner_kind(kind) && kind != gen::block_kind::kBeacon &&
            kind != gen::block_kind::kEnchantingTable)
            return false;
        base::ByteBuf name;
        if (g.block_entity_component(p, comp::kCustomName, name)) text.assign(name.data, name.data + name.len);
        return true;
    }
    std::unique_ptr<SlotHolder> block_slots(BlockPos p) override {
        auto slots = std::make_unique<Slots::OfBlock>(g, p);
        if (slots->look(false) != Slots::OfBlock::kContainer) return nullptr;
        return slots;
    }

    // ---- somebody
    u32 type(u32 who) override {
        const u32 r = row(who);
        return r == kNone ? who == kGone ? gone_type : 0 : g.ents_.type[r];
    }
    void place(u32 who, double (&at)[3]) override {
        const u32 r = row(who);
        if (r == kNone) return LootLevel::place(who, at);
        at[0] = g.ents_.x[r], at[1] = g.ents_.y[r], at[2] = g.ents_.z[r];
        if (UNLIKELY(who == stands)) std::copy_n(stands_at, 3, at);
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
        const usize before = out.len;
        return r != kNone && work->pay(cost::kSaved) && g.save_entity(r, out) == Saved::kOk && had(out, before);
    }
    bool entity_component(u32 who, u32 type, base::ByteBuf& value) override {
        const usize before = value.len;
        return work->pay() && component_of(who, type, value) && had(value, before);
    }
    bool component_of(u32 who, u32 type, base::ByteBuf& value);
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
    static constexpr i64 kLook = 256;  // a ray through a hundred blocks, and all that stand beside it
    u32 looked_at(u32 who) override {
        const u32 pi = player_row(who);
        if (pi == kNone || !work->pay(kLook)) return kNobody;
        return slot_of(Criteria::looked_at(g, pi));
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
    // What is read of the server's data is paid for as `/data` and a text count it (DataBudget), out of what there is here.
    template <class F>
    bool with_data(F&& read) {
        if (!budget) budget = std::make_unique<DataBudget>();
        const u64 before = std::min(work->tags(), DataBudget::kMostWork);
        budget->work = before;
        const bool is = read();
        work->paid_to(
            budget->work == 0 ? 0 : work->tags() - (before - budget->work));  // (what is not found for want of it is not read)
        return is && !work->spent;
    }
    bool storage(std::string_view id, const nbt::Path& path, base::ByteBuf& out) override {
        DataTarget target;
        target.kind = DataTarget::kStorage;
        target.storage = id;
        text::Text why;
        DataRead found;
        if (!work->pay(4) || !with_data([&] {
                const usize most = static_cast<usize>(work->left) * 16;
                return DataAccess::read(g, target, &path, DataAccess::Want::kTags, found, why, &budget->work, most);
            }))
            return false;
        nbt::Writer w(out);
        w.root(nbt::kList);
        w.begin_list(nbt::kCompound, static_cast<u32>(found.found.size()));
        usize bytes = 0;
        for (const nbt::Tag t : found.found) {
            bytes += t.bytes().size();
            w.entry(t.type, {});  // (wrapped, whatever it is: Elements takes that off)
            w.put_raw(t.bytes());
            w.end_compound();
        }
        // (Not all of them, where those that are together were longer than what is left to pay.)
        return found.found.size() == found.count ? work->pay(cost::of_bytes(bytes)) : work->pay(work->left + 1);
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
        return with_data([&] {
            budget->count = 0;  // (a ResolutionContext of its own, each)
            return Scores::resolve(g, text, source, r, nullptr, nullptr, budget.get());
        });
    }
    ItemStack make_map(const ItemStack& stack, const MapWanted& map, const double (&at)[3]) override {
        // (Anywhere, by a line: held to where every place the search may come to is an int still, as `/locate` holds it.)
        constexpr i32 kFarthest = 2'000'000'000;
        const BlockPos from{std::clamp(floor_int(at[0]), -kFarthest, kFarthest), floor_int(at[1]),
                            std::clamp(floor_int(at[2]), -kFarthest, kFarthest)};
        if (sale && (!sale->leads || !wanted.empty())) return stack;
        const auto same = [&](const MapPlace& p) {
            return (sale || p.from == from) && p.wanted.structures == map.structures && p.wanted.radius == map.radius &&
                   p.wanted.skip == map.skip;
        };
        // The how manyeth of such maps this is: each leads to a place of its own, where those that are a map's are passed over.
        usize nth = 0;
        if (map.skip)
            for (const MapPlace& p : asked) nth += same(p);
        MapPlace& mine = asked.emplace_back();
        mine.wanted = map, mine.from = from;
        if (places) {
            usize n = 0;
            for (const MapPlace& p : *places)
                if (same(p) && n++ == nth) {
                    if (!p.found) return stack;
                    return sale && sale->dry ? map_of(stack, 0, map.decoration, p.at)
                                             : g.found_map(stack, map.decoration, map.zoom, p.at, p.watery);
                }
            nth -= n;
            if (sale && places->size() >= kMostMaps) return stack;
        }
        if (static_cast<usize>(std::count_if(wanted.begin(), wanted.end(), same)) <= nth) wanted.push_back(mine);
        return stack;
    }
    std::vector<MapPlace> asked;  // every map this run has asked for
};

// Entity.get(type), of its class: what a mob is one of, as an item's component has it. (Of what a class has no component for it
// is null, and so it is of the ones a type has by itself: EntityType.components() is empty for all of the jar's.)
bool Game::Tables::Level::component_of(u32 who, u32 type, base::ByteBuf& value) {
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
        case entity_type::kPainting:  // (a Holder: the entry's id and one)
            return type == comp::kPaintingVariant && number(g.ents_.fuse[r] + 1);
        case entity_type::kCushion: return type == comp::kCushionColor && number(g.ents_.fuse[r]);
        case entity_type::kAreaEffectCloud: {
            if (!g.is_cloud(who) || (type != comp::kPotionContents && type != comp::kPotionDurationScale)) return false;
            const Cloud& cloud = g.clouds_[g.cloud_of_slot_[who]];
            if (type == comp::kPotionDurationScale) {
                value.commit(put_be32(value.reserve(4), std::bit_cast<u32>(cloud.duration_scale)));
                return true;
            }
            const item::Patches::Found has = item::effective(cloud.potion, comp::kPotionContents);
            constexpr u8 kNoPotion[] = {0, 0, 0, 0};  // PotionContents.EMPTY: no potion, no colour, no effects, no name
            const std::span<const u8> its = has.state == item::Patches::State::kSet ? has.value : std::span<const u8>(kNoPotion);
            value.append(its.data(), its.size());
            return true;
        }
        case entity_type::kMannequin: {  // (it has no profile here but the one it is made with: ResolvableProfile.Static.EMPTY)
            if (type != comp::kProfile) return false;
            // no whole one: no name, no id, no properties - and of a skin no texture and no model
            constexpr u8 kNobodys[] = {0, 0, 0, 0, 0, 0, 0, 0};
            value.append(kNobodys, sizeof kNobodys);
            return true;
        }
        case entity_type::kSulfurCube: {  // "itemStack.isEmpty() ? null : SulfurCubeContent.ofNonEmpty(itemStack)"
            const ItemStack held = g.equipment(r, item::equip::kBody);
            if (type != comp::kSulfurCubeContent || held.empty()) return false;
            item::put_template(value, held);
            return true;
        }
        default: return false;
    }
}

// ---------------------------------------------------------------------------- a context

struct Game::Tables::Asked::Source : OneKept<Game::Tables::Asked::Source> {
    Game& g;
    enum By : u8 { kLevel, kSequence, kSeed } by = kLevel;
    Shared::Taken taken;            // kSequence: as it was when it was taken out
    Shared::Taken* lent = nullptr;  // ...by somebody who draws more than once and puts it back
    worldgen::XoroshiroRandom sequence{1, 1};
    worldgen::LegacyRandom seeded{0};
};

Game::Tables::Asked::Asked(Game& game, Payer payer, LootWork* purse)
    : level_(std::make_unique<Level>(game, payer == kTheLine, purse)),
      source_(new Source{{}, game, Source::kLevel, {}}),
      outer_(std::exchange(game.loot_work_, level_->work)),  // (a selector in a text it resolves asks conditions too)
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
    level_->g.loot_work_ = outer_;
    if (source_->by != Source::kSequence) return;
    if (source_->lent) {
        if (!put_off_) source_->lent->its.lo = source_->sequence.lo, source_->lent->its.hi = source_->sequence.hi;
        return;
    }
    // (What a line that waits for its maps has drawn is drawn again when it is run again.)
    if (!put_off_) source_->taken.its.lo = source_->sequence.lo, source_->taken.its.hi = source_->sequence.hi;
    Shared::Held(source_->g.shared_).put_back(source_->taken);
}

void Game::Tables::Asked::draws_of(const std::string& sequence, i64 seed) {
    if (seed != 0) {
        source_->by = Source::kSeed;
        source_->seeded = worldgen::LegacyRandom(seed);
    } else if (!sequence.empty()) {
        source_->by = Source::kSequence;
        source_->taken = Shared::Held(source_->g.shared_).take_out(sequence);
        source_->sequence = worldgen::XoroshiroRandom(source_->taken.its.lo, source_->taken.its.hi);
    }
}

void Game::Tables::Asked::draws_lent(Shared::Taken& from) {
    source_->by = Source::kSequence, source_->lent = &from;
    source_->sequence = worldgen::XoroshiroRandom(from.its.lo, from.its.hi);
}

// ---- a line's work

Game::Tables::Line::Line(Game& g, const cmd::Source* source) : g_(g), source_(source), outer_(g.loot_work_) {
    if (!source) work_.left = kWorkOfTheGame;
    if (source || !outer_) g.loot_work_ = &work_;
}
Game::Tables::Line::~Line() {
    g_.loot_work_ = outer_;
    if (UNLIKELY(source_ && work_.spent && !work_.told)) g_.command_failure(*source_, text::Text::literal(kTooMuch));
}

i32 Game::Tables::too_much(cmd::Invocation& in) { return in.fail(text::Text::literal(kTooMuch)); }

void Game::Tables::Asked::who(LootTarget as, u32 row) { ctx.of(as) = level_->slot_of(row); }
void Game::Tables::Asked::gone_one(LootTarget as, u32 type) { ctx.of(as) = Level::kGone, level_->gone_type = type; }
void Game::Tables::Asked::stands(u32 row, const double* at) {
    level_->stands = at ? level_->slot_of(row) : LootLevel::kNobody, level_->stands_at = at;
}
void Game::Tables::Asked::given(const loot::Params& all) {
    if (all.placed) origin(all.origin);
    who(LootTarget::kThis, all.self);
    who(LootTarget::kTargetEntity, all.target);
    who(LootTarget::kInteractingEntity, all.interacting);
    ctx.tool = all.tool, ctx.luck = all.luck;
}
void Game::Tables::Asked::gone(BlockPos pos, world::BlockState left) { level_->gone = pos, level_->left = left; }
bool Game::Tables::names_block(Game& g, const ItemStack& stack, u32 type, BlockPos pos, u32 pi) {
    if (LIKELY(!stack.has_patch())) return false;
    const item::Patches::Found f = item::patches().find(stack.patch(), type);
    if (f.state != item::Patches::State::kSet) return false;
    // (Sixteen kilobytes of them, all of other blocks, take 45 to 150 microseconds, and a click is seventeen bytes.)
    if (pi != kNone && !g.admit_copy(g.players_[pi], 16 * f.value.size())) return false;
    const world::BlockState state = g.world_.block(pos.x, pos.y, pos.z);
    std::optional<Level> level;
    item::BlockPredicates all(f.value);
    bool paid = pi == kNone;
    for (item::BlockPredicates::One one; all.next(one);) {
        if (!one.any_block && !one.blocks.has(world::block_of(state))) continue;
        BlockFilter filter;
        proto::Reader in(one.state);
        for (u32 i = 0; i < one.properties; ++i) {
            StateFilter::Each& e = filter.state.each.emplace_back();
            e.name = in.str(~0u);
            if ((e.exact = in.u8v() != 0)) {
                e.value = in.str(~0u);
                continue;
            }
            if ((e.has_min = in.u8v() != 0)) e.min = in.str(~0u);
            if ((e.has_max = in.u8v() != 0)) e.max = in.str(~0u);
        }
        if (!filter.state.matches(state)) continue;
        if (!one.nbt.empty()) {  // (the block entity is written as a tag for it, once for all of them)
            const world::BlockEntityRef* const be = g.world_.block_entity(pos.x, pos.y, pos.z);
            if (!paid && be && !g.admit_copy(g.players_[pi], g.kept_bytes(*be, world::block_info_of(state).kind))) return false;
            paid = true;
            filter.has_nbt = true, filter.nbt.assign(one.nbt.begin(), one.nbt.end());
        }
        if (!level) level.emplace(g, false, nullptr);
        if (filter.matches(*level, pos)) return true;
    }
    return false;
}

i32 Game::Tables::resolved(Game& g, const item::Resolvable& n, BlockPos pos, world::BlockState state, i32 otherwise) {
    if (n.name.empty()) return static_cast<i32>(n.bits);
    const LootNumber* const number = named_number(g.library_.get(), n.name, true);
    if (!number) return otherwise;
    Asked asked(g, kTheGame);
    asked.middle_of(pos);
    asked.block(pos, state);
    return int_of(*number, asked.ctx);
}
float Game::Tables::resolved(Game& g, const item::Resolvable& n, BlockPos pos, world::BlockState state, float otherwise) {
    if (n.name.empty()) return std::bit_cast<float>(n.bits);
    const LootNumber* const number = named_number(g.library_.get(), n.name, false);
    if (!number) return otherwise;
    Asked asked(g, kTheGame);
    asked.middle_of(pos);
    asked.block(pos, state);
    return float_of(*number, asked.ctx);
}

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
    Asked asked(g, kTheLine);
    source_of(asked, source);
    return server::holds(condition, asked.ctx);
}

bool Game::Tables::selects(Game& g, std::string_view predicate, bool inverted, u32 row) {
    const LootCondition* const condition = named_condition(g.library_.get(), predicate);
    if (!condition || (g.loot_work_ && !g.loot_work_->pay(4))) return false;
    Asked asked(g, kTheLine);
    asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
    asked.who(LootTarget::kThis, row);
    const bool is = server::holds(*condition, asked.ctx) != inverted;
    return is && !asked.ctx.spent();  // (nobody is chosen for want of time to ask)
}

// ---------------------------------------------------------------------------- where the game draws

const LootTable* Game::Tables::in_place_of(Game& g, u32 table) {
    if (LIKELY(!any_changed(g)) || table == kNoTable || !g.library_->loot->tables_changed[table]) return nullptr;
    return &drawn_loot_table(g.library_.get(), jar_table_name(table));
}
const LootTable* Game::Tables::in_place_of_row(Game& g, u32 row) {
    return LIKELY(!any_changed(g)) ? nullptr : in_place_of(g, jar_table_of_row(row));
}
u32 Game::Tables::jar_table_of_row(u32 row) {
    const auto* const at = std::lower_bound(std::begin(gen::loot::kNamedRows), std::end(gen::loot::kNamedRows), row,
                                            [](const gen::loot::NamedRow& r, u32 n) { return r.table < n; });
    return at != std::end(gen::loot::kNamedRows) && at->table == row ? jar_table_named(at->name) : kNoTable;
}
const LootTable* Game::Tables::named(Game& g, std::string_view id, bool rows) {
    if (id.find(':') == std::string_view::npos) return named(g, "minecraft:" + std::string(id), rows);
    const u32 jar = jar_table_named(id);
    if (jar == kNoTable) return named_loot_table(g.library_.get(), id);
    return rows ? in_place_of(g, jar) : named_loot_table(g.library_.get(), id);
}

// BlockBehaviour.getDrops(state, params): ORIGIN, TOOL, BLOCK_STATE, BLOCK_ENTITY, THIS_ENTITY and EXPLOSION_RADIUS.
void Game::Tables::block(Game& g, const LootTable& table, world::BlockState state, BlockPos pos, const ItemStack& tool,
                         u32 breaker, bool interact, const float* radius, bool gone, std::vector<ItemStack>& out) {
    Asked asked(g, kTheGame);
    asked.middle_of(pos);
    asked.block(pos, state);
    asked.drops_of_block();
    if (gone) asked.gone(pos, static_cast<world::BlockState>(gen::state::fluid_legacy_of(state)));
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
    Asked asked(g, kTheGame);
    const auto row_of = [&](u32 slot) { return slot == entity::kNoEntity ? kNone : g.ents_.by_slot(slot); };
    asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
    asked.who(LootTarget::kThis, row);
    asked.who(LootTarget::kAttacker, row_of(source.cause));
    asked.who(LootTarget::kDirectAttacker, row_of(source.direct));
    asked.who(LootTarget::kAttackingPlayer, player);
    asked.ctx.damage = &source;
    if (player != kNone) asked.ctx.luck = g.luck_of(player);
    asked.draws_of(table, seed);
    random_items(table, asked.ctx, out);
    std::erase_if(out, [](const ItemStack& s) { return s.empty(); });
}

void Game::Tables::roll(Game& g, const LootTable& table, LootDraws by, const loot::Params& given, i64 seed,
                        std::vector<ItemStack>& out, bool empties) {
    Asked asked(g, kTheGame);
    asked.given(given);
    if (by != LootDraws::kLevel) asked.draws_of(table, by == LootDraws::kSeed ? seed : 0);
    random_items(table, asked.ctx, out);
    if (!empties) std::erase_if(out, [](const ItemStack& s) { return s.empty(); });
}

bool Game::Tables::fill(Game& g, const LootTable& table, i64 seed, const loot::Params& given, ItemStack* slots, u32 n,
                        const BlockPos* waits, u32 by) {
    Asked asked(g, kTheGame);
    asked.given(given);
    asked.draws_of(table, seed);
    std::vector<ItemStack> filled(slots, slots + n);
    fill_from(table, asked.ctx, filled.data(), n);
    if (waits && wait_for_chest(g, *waits, asked, by)) return false;
    std::move(filled.begin(), filled.end(), slots);
    return true;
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
    if (wanted.size() > kMostMaps || what->again > 3 || (!what->at_once && all.list.size() >= kMostWaits) ||
        !g.noise_generator_ || !g.noise_generator_->has_starts() || g.locating_.stopped) {
        wanted.clear();
        return false;
    }
    what->id = ++all.ids;
    for (const MapPlace& p : wanted) what->places.push_back(p);
    asked.put_off_ = true;
    if (!what->at_once) return look_for_next(g, *all.list.emplace_back(std::move(what))), true;
    for (MapPlace& p : what->places) {
        if (p.done) continue;
        worldgen::Search search = search_of(g, p);
        while (!search.done) g.noise_generator_->locate(search);
        leads_to(g, p, search);
    }
    all.at_once = std::move(what);
    all.now = all.at_once.get();
    return true;
}
void Game::Tables::forget_at_once(Game& g) {
    TableWaits::State& all = *g.table_waits_.state;
    all.now = nullptr;
    all.at_once.reset();
}

// "level.findNearestMapStructure(destination, lootBlockPos, searchRadius, skipKnownStructures)", of the first place that is not
// known: one after the other, for what one map leads to the next is not led to.
void Game::Tables::look_for_next(Game& g, Waiting& what) {
    const usize i = static_cast<usize>(
        std::find_if(what.places.begin(), what.places.end(), [](const MapPlace& p) { return !p.done; }) - what.places.begin());
    g.queue_search_for(static_cast<u64>(what.id) << 32 | i, search_of(g, what.places[i]), &Tables::found);
}
worldgen::Search Game::Tables::search_of(Game& g, const MapPlace& p) {
    worldgen::Search search;
    search.wanted = p.wanted.structures;
    search.x = p.from.x, search.y = p.from.y, search.z = p.from.z;
    search.max_radius = p.wanted.radius, search.zoom = p.wanted.zoom, search.skip_known = p.wanted.skip;
    if (p.wanted.skip) g.known_starts(search);
    return search;
}
void Game::Tables::leads_to(Game& g, MapPlace& p, const worldgen::Search& search) {
    g.claim_starts(search);
    p.done = true, p.found = search.found, p.watery = search.watery;
    std::copy_n(search.at, 3, p.at);
}

void Game::Tables::found(Game& g, entity::Handle which, const worldgen::Search& search) {
    TableWaits::State& all = *g.table_waits_.state;
    const auto its = std::find_if(all.list.begin(), all.list.end(), [&](const auto& w) { return w->id == which >> 32; });
    if (its == all.list.end()) return;
    std::vector<MapPlace>& places = (*its)->places;
    leads_to(g, places[static_cast<usize>(which & 0xFFFFFFFF)], search);
    if (!std::all_of(places.begin(), places.end(), [](const MapPlace& x) { return x.done; })) return look_for_next(g, **its);
    std::unique_ptr<Waiting> what = std::move(*its);
    all.list.erase(its);
    // (A line may reach into another dimension, and this may be the middle of anything: it is done where lines are.)
    if (!what->chest) return all.ready.push_back(std::move(what));
    const Waiting* const was = std::exchange(all.now, what.get());
    const auto row_of = [&](const Uuid& who) {
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            if (g.players_[pi].uuid == who) return pi;
        return kNone;
    };
    const world::BlockEntityRef* const ref = g.world_.block_entity(what->pos.x, what->pos.y, what->pos.z);
    if (ref && !(ref->data & kOpaqueBlockEntity) &&
        chest_kind(world::block_info_of(g.world_.block(what->pos.x, what->pos.y, what->pos.z)).kind) &&
        g.has_loot_table(ref->data) &&
        g.unpack_loot(ref->data, false, 0, kNone, what->has_finder ? row_of(what->finder) : kNone) && what->has_opener)
        g.open_waited(what->pos, what->opener, what->hand, what->face);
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
    held->at_once = in.wanted;
    const bool waits = wait(in.game, std::move(held), asked);
    in.again = waits && in.wanted;
    return waits;
}
bool Game::Tables::wait_for_chest(Game& g, BlockPos pos, Asked& asked, u32 by) {
    if (!asked.wants_maps()) return false;
    // A map is there for good: whoever has had many made of late has this container as it is (Game::unpack_loot).
    MapThrottle& made = by != kNone ? g.players_[by].maps_made : g.chest_maps_;
    if (made.spent(g.tick_)) return asked.put_off_ = true;
    const u32 maps = static_cast<u32>(asked.level_->wanted.size());
    auto held = std::make_unique<Waiting>();
    held->chest = true, held->pos = pos;
    if (const u32 who = asked.level_->row(asked.ctx.of(LootTarget::kThis)); who < g.players_.size())
        held->has_finder = true, held->finder = g.players_[who].uuid;
    if (!wait(g, std::move(held), asked)) return false;
    made.take(g.tick_, maps * (by != kNone ? MapThrottle::kPlayer : MapThrottle::kWorld));
    return true;
}

bool Game::Tables::sell(Game& g, u32 row, const trades::Stock& stock, u32 set, i64 seed, std::shared_ptr<MerchantPlaces>& places,
                        item::Offers& out) {
    const trades::Stock::Set* const of = stock.set(set);
    if (!of) return true;
    const std::vector<MapPlace> known = places ? std::move(places->all) : std::vector<MapPlace>();
    const bool leads = g.noise_generator_ && g.noise_generator_->has_starts() && !g.locating_.stopped;
    std::optional<MapPlace> missing;
    // The sequence is taken out once for all of it: a merchant of the same set in another dimension that drew in between would
    // have the second draw come to other offers than the first.
    struct Lent {
        Shared& shared;
        std::optional<Shared::Taken> its;
        ~Lent() {
            if (its) Shared::Held(shared).put_back(*its);
        }
    } lent{g.shared_, {}};
    if (!of->sequence.empty()) lent.its = Shared::Held(g.shared_).take_out(of->sequence);
    // "new LootParams.Builder(level).withParameter(ORIGIN, position()).withParameter(THIS_ENTITY, this)
    // .withParameter(ADDITIONAL_COST_COMPONENT_ALLOWED, Unit.INSTANCE)", and "create(tradeSet.randomSequence())"
    const auto draw = [&](bool dry) {
        Asked asked(g, kTheGame);
        asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
        asked.who(LootTarget::kThis, row);
        asked.ctx.priced = true;
        asked.level_->places = &known, asked.level_->sale = {dry, leads};
        lent.its ? asked.draws_lent(*lent.its) : asked.draws_of(of->sequence, seed);
        out.clear();
        trades::add_offers(stock, set, asked.ctx, out);
        if (!asked.level_->wanted.empty()) missing = std::move(asked.level_->wanted.front());
        asked.put_off_ = missing || (dry && !known.empty());  // (it is drawn once more, from where the sequence stood)
    };
    draw(true);
    if (missing) {
        out.clear();
        places = std::make_shared<MerchantPlaces>();
        places->all = known;
        places->all.push_back(std::move(*missing));
        return false;
    }
    if (!known.empty()) draw(false);
    places.reset();
    return true;
}
void Game::Tables::opens_for(Game& g, BlockPos pos, u32 pi, u32 hand, u32 face) {
    if (LIKELY(!g.table_waits_.state)) return;
    for (const auto& w : g.table_waits_.state->list)
        if (w->chest && w->pos == pos) w->has_opener = true, w->opener = g.players_[pi].uuid, w->hand = hand, w->face = face;
}
bool Game::Tables::again(const Game& g) { return g.table_waits_.state && g.table_waits_.state->now; }
bool Game::Tables::chest_waits(Game& g, BlockPos pos) {
    if (LIKELY(!g.table_waits_.state)) return false;
    const auto& list = g.table_waits_.state->list;
    return std::any_of(list.begin(), list.end(), [&](const auto& w) { return w->chest && w->pos == pos; });
}

}  // namespace server
