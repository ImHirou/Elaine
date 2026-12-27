// SPDX-License-Identifier: GPL-3.0-or-later
// The triggers of advancements: what each asks, and of whom (docs/conventions/records.md, "Triggers").
//
// Every one is SimpleCriterionTrigger.trigger with a matcher of its own: of the criteria of that trigger that are still to be met
// for this player, those are met whose terms all hold - the trigger's own, and what is asked of the player ("instance.player()")
// -, and when all have been asked they are awarded, one after the other: an award may award more. What the terms are is a table
// (criteria::table, tools/mcgen/gen_criteria.py), what they mean is server/records/conditions.hpp's; here is what each trigger
// hands over, and what the game answers (World). Of what a trigger is told and no criterion can ask for its parameter has no
// name.
//
// What a data pack's criterion asks may be more than a row can say (cond::kBeside): then the condition as its codec read it is
// asked of a context of its own (Game::Tables::Asked), with what EntityPredicate.createContext or the trigger puts there.
#include "server/records/criteria.hpp"

#include <bitset>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "base/log.hpp"
#include "entity/variants.hpp"
#include "item/food.hpp"
#include "item/tool.hpp"
#include "phys/dragon.hpp"
#include "server/dimensions.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/asks.hpp"
#include "server/records/conditions.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using criteria::Hit;
using criteria::in;
using criteria::Met;
using criteria::within;
namespace table = criteria::table;
namespace field = criteria::field;
using Term = table::Term;
using Terms = std::span<const Term>;

// (gen_criteria.DIMENSIONS)
static_assert(kOverworldDimension == 0 && kNetherDimension == 1 && kEndDimension == 2);
static_assert(criteria::kNobody == entity::kNoEntity);
static_assert(std::size(table::kTriggerFirst) == trigger::kCount + 1);

// ---------------------------------------------------------------------------- what the game answers

struct Game::Criteria::World {
    Game& g;
    u32 pi;                        // whose criteria they are
    const double* here = nullptr;  // where that one is, if it is not where the entity table has it (Criteria::location)
    bool use = false;              // of DEFAULT_BLOCK_USE: with what it was used is not told (LootContextParamSets.BLOCK_USE)

    // ---- what no row says. One event has one context for all that is asked in it, made when something is, and one purse: as
    // much as a draw of the game's own (docs/conventions/mining-and-loot.md, "What it may cost"). Nothing changes while its
    // criteria are asked - what they award comes behind the last of them -, so whoever is wanted as NBT is saved once.
    mutable LootWork purse{kWorkOfTheGame};
    mutable std::optional<Tables::Asked> made = std::nullopt;
    LootWork* work() const { return &purse; }
    LootContext& context() const {
        if (!made) {
            made.emplace(g, Tables::kTheGame);
            made->ctx.level.work = &purse, made->ctx.level.keeps = true;
            made->stands(pi, here);
        }
        return made->ctx;
    }
    // EntityPredicate.createContext(player, entity): THIS_ENTITY, and ORIGIN is where the player is.
    LootContext& of_somebody() const {
        LootContext& ctx = context();
        double at[3];
        player_at(at);
        made->origin(at);
        ctx.has_state = ctx.has_entity = false, ctx.tool = nullptr;
        return ctx;
    }
    bool beside(u32 i, u32 row) const {
        LootContext& ctx = of_somebody();
        made->who(LootTarget::kThis, row);
        return holds(criteria::rows().beside->conditions[i], ctx);
    }
    bool beside_gone(u32 i, u32 type) const {
        LootContext& ctx = of_somebody();
        made->gone_one(LootTarget::kThis, type);
        return holds(criteria::rows().beside->conditions[i], ctx);
    }
    // "ORIGIN, Vec3.atCenterOf(pos); THIS_ENTITY, player; BLOCK_STATE, level.getBlockState(pos); BLOCK_ENTITY; TOOL, tool"
    bool beside_at(u32 i, const BlockPos& pos, const ItemStack& tool) const {
        LootContext& ctx = context();
        made->middle_of(pos);
        made->who(LootTarget::kThis, pi);
        made->block(pos, g.world_.block(pos.x, pos.y, pos.z));
        ctx.tool = use ? nullptr : &tool;
        if (use) ctx.has_entity = false;  // (BLOCK_USE has none)
        return holds(criteria::rows().beside->conditions[i], ctx);
    }
    // LocationPredicate.matches(level, x, y, z), of where a fall began
    bool beside_start(u32 i, const double (&at)[3]) const {
        return criteria::rows().beside->places[i].matches(context().level, at[0], at[1], at[2]);
    }
    // MobEffectsPredicate.matches(entity), of the player
    bool beside_effects(u32 i) const {
        std::vector<EffectFacts> has;
        context().level.effects(g.ents_.slot[pi], has);
        const std::vector<EffectsFilter::Each>& each = criteria::rows().beside->effects[i].each;
        return purse.pay(static_cast<i64>(has.size() + each.size())) &&
               std::all_of(each.begin(), each.end(), [&](const EffectsFilter::Each& e) {
                   return std::any_of(has.begin(), has.end(),
                                      [&](const EffectFacts& f) { return f.id == e.effect && e.matches(f); });
               });
    }

    // Whether criterion `c` is met, of which `is` was found. Where the purse came to its end meanwhile that is no answer -
    // neither the no it looks like nor the yes that `inverted` makes of it: it is met by none, and asked again with the next
    // event. (What asks nothing of the purse is answered all the same.)
    bool met_by(u32 c, bool is) const {
        if (LIKELY(!purse.spent)) return is;
        purse.spent = false;
        if (std::exchange(g.unanswered_said_, true)) return false;
        LOG_WARN(
            "The advancements ask more of one minecraft:%s than this server has time for: %s of %s is not answered, and there "
            "may "
            "be others",
            std::string(trigger::kNames[criteria::rows().criteria[c].trigger]).c_str(),
            std::string(advancement::criterion_name(c)).c_str(), std::string(advancement::id(advancement::of(c))).c_str());
        return false;
    }

    bool listening(u32 criterion) const { return g.players_[pi].records.advancements.listening(criterion); }

    // ---- who somebody is
    u32 type(u32 row) const { return g.ents_.type[row]; }
    bool living(u32 row) const { return g.living(row); }
    // AgeableMob, Zombie, Piglin and Zoglin.isBaby - and ArmorStand's, which is that it is small, and is asked by nobody.
    bool young(u32 row) const {
        const entity::Cold* c = g.ents_.cold(row);
        return c && g.is_small(row, *c);
    }
    u32 variant(u32 row) const {
        const entity::Cold* c = g.ents_.cold(row);
        return c && c->variant ? c->variant - 1u : entity::variants_of(g.ents_.type[row]).standard;
    }
    u32 row_of(u32 slot) const { return g.row_of_slot(slot); }

    // ---- where
    void at(u32 row, double (&out)[3]) const {
        out[0] = g.ents_.x[row], out[1] = g.ents_.y[row], out[2] = g.ents_.z[row];
        if (UNLIKELY(here != nullptr) && row == pi) std::copy_n(here, 3, out);
    }
    void player_at(double (&out)[3]) const { at(pi, out); }
    BlockPos place_of(u32 row, double lower = 0.0) const {  // BlockPos.containing
        double is[3];
        at(row, is);
        return {floor_int(is[0]), floor_int(is[1] - lower), floor_int(is[2])};
    }
    u32 dimension() const { return g.dimension_; }
    // Level.isLoaded, without which a place has no biome, no structure, no smoke and no block (LocationPredicate.matches): not so
    // over the height that is built in and under it, either. Null: it is not.
    const world::Chunk* loaded(const BlockPos& pos) const {
        const bool within_height = pos.y >= g.world_.min_y() && pos.y <= g.world_.max_y();
        return within_height ? g.world_.find(pos.x >> 4, pos.z >> 4) : nullptr;
    }
    bool biome_at(const BlockPos& pos, u32 set) const { return loaded(pos) && in(set, g.biome_at(pos.x, pos.y, pos.z)); }
    bool in_biome(u32 row, u32 set) const { return biome_at(place_of(row), set); }
    bool in_structure(u32 row, u32 set) const {
        const BlockPos pos = place_of(row);
        const world::Chunk* c = loaded(pos);
        return c &&
               criteria::in_piece(world::boxes_of(*c), set, static_cast<u32>(pos.x) & 15, pos.y, static_cast<u32>(pos.z) & 15);
    }
    // (Of what is not loaded: air, for which no criterion asks - gen_criteria.py.)
    u32 block(const BlockPos& pos) const { return g.world_.block(pos.x, pos.y, pos.z); }
    bool smoke_is(const BlockPos& pos, bool wanted) const { return loaded(pos) && g.smoky(pos) == wanted; }
    // SteppingOnPredicate: "if (!entity.onGround()) return false; onPos = Vec3.atCenterOf(entity.getOnPos())" - the block that
    // holds it up, or the one its feet are over, no more than a hundred-thousandth down.
    bool stands_on(u32 row, u32 set) const {
        const u32 slot = g.ents_.slot[row];
        if (slot >= g.movers_.size() || !g.stands_on_ground(row)) return false;
        const phys::Body& body = g.movers_[slot].body;
        if (body.has_support) return in(set, block({body.support[0], body.support[1], body.support[2]}));
        return in(set, block(place_of(row, static_cast<double>(1.0E-5f))));
    }

    // ---- what it has, whom it is with
    const ItemStack& worn(u32 row, u32 slot) const { return g.equipment(row, slot); }
    u32 vehicle(u32 row) const { return g.vehicle_of(row); }
    template <class F>
    bool any_passenger(u32 row, F&& f) const {
        if (!g.ents_.mounted(row)) return false;
        for (const u32 slot : g.ents_.riding.passengers(g.ents_.slot[row]))
            if (const u32 who = g.ents_.by_slot(slot); who != kNone && f(who)) return true;
        return false;
    }
    bool has_made(u32 row, u32 advancement, bool is) const {
        return row < g.players_.size() && g.players_[row].records.advancements.done(advancement) == is;
    }
    bool has_met(u32 row, u32 criterion, bool is) const {
        return row < g.players_.size() && g.players_[row].records.advancements.met(criterion) == is;
    }
    i32 fires(u32 row) const {  // LightningBolt.getBlocksSetOnFire
        for (const Bolt& b : g.bolts_)
            if (b.slot == g.ents_.slot[row]) return b.fires;
        return -1;
    }
    bool has_effects(u32 set) const {  // MobEffectsPredicate.matches: "effects.get(effect)" is null of none
        const u64 has = g.ents_.effects.mask(g.ents_.slot[pi]);
        return !criteria::any_of_set(set, [&](u32 effect) { return !(has >> effect & 1); });
    }
    bool looks_at(u32 row, u32 types) const;
    bool in_the_way(u32 row, u32 types, const world::Aabb& area, const double (&from)[3], const double (&to)[3]) const;

    // ---- SimpleCriterionTrigger.trigger. `asks(world, terms)`: do the trigger's own hold? (Those of the player are asked here,
    // behind it.)
    template <class Asks>
    static void hear(Game& g, u32 pi, trigger::Trigger which, const Asks& asks) {
        if (LIKELY(!heard(g, pi, which))) return;
        Met met;
        World{g, pi, nullptr, which == trigger::kDefaultBlockUse}.find(which, asks, met);
        award(g, pi, met);
    }
    // ...where each term is a question by itself: `asks(world, term)`. They are asked in the order of the table, the cheapest
    // first: what a player looks at behind what it holds.
    template <class Asks>
    static void each(Game& g, u32 pi, trigger::Trigger which, const Asks& asks) {
        hear(g, pi, which, [&](const World& w, Terms terms) { return w.every(terms, asks); });
    }
    // ...and where a trigger has nothing of its own to be asked.
    static void each(Game& g, u32 pi, trigger::Trigger which) {
        each(g, pi, which, [](const World&, const Term&) { return false; });
    }

    template <class Asks>
    void find(trigger::Trigger which, const Asks& asks, Met& met) const {
        for (const u16 c : criteria::of_trigger(which))
            if (UNLIKELY(listening(c)) && met_by(c, asks(*this, criteria::terms_of(c)) && of_player(criteria::terms_of(c))))
                met.add(c);
        find_advanced(which, met);
    }
    // (Those that ask for the player's advancements alone. A pack that collects something has thousands of them, each to be asked
    // with every tick, and with nearly all of them nothing is new.)
    void find_advanced(trigger::Trigger which, Met& met) const {
        const std::span<const u16> all = criteria::of_advanced(which);
        if (LIKELY(all.empty()) || LIKELY(!g.players_[pi].records.advancements.to_be_asked(which))) return;
        for (const u16 c : all)
            if (listening(c) && of_player(criteria::terms_of(c))) met.add(c);
    }
    template <class Asks>
    bool every(Terms terms, const Asks& asks) const {
        return std::all_of(terms.begin(), terms.end(),
                           [&](const Term& t) { return t.field == field::kPlayer || asks(*this, t); });
    }
    bool of_player(Terms terms) const {  // "predicate.get().matches(playerContext)"
        return std::all_of(terms.begin(), terms.end(),
                           [&](const Term& t) { return t.field != field::kPlayer || criteria::of_entity(*this, t.cond, pi); });
    }
    static void award(Game& g, u32 pi, Met& met) {
        for (const u16 c : met.in_order()) g.award_criterion(pi, c);
    }
};

// PlayerPredicate.lookingAt: "from = player.getEyePosition(); viewVec = player.getViewVector(1); to = from.add(viewVec.x * 100,
// ...); hit = ProjectileUtil.getEntityHitResult(player.level(), player, from, to, new AABB(from, to).inflate(1), e ->
// !e.isSpectator(), 0); if (hit == null || hit.getType() != ENTITY) return false; e = hit.getEntity(); if
// (!lookingAt.get().matches(player, e) || !player.hasLineOfSight(e)) return false". So it is the nearest that its look comes
// upon, whatever that is - an item, an arrow, a dragon by the box around it or by a part - with no block asked about until it is
// known who that is.
//
// Asked every tick of a spyglass that is held up, and to find out who is nearest is to look through up to a hundred blocks a
// side. So what is asked first is whether there is anybody of such a type at all (Game::type_count has who lives; of what does
// not - an item, an arrow - nobody keeps count), and then whether the line meets one of them: where it does not, whoever is
// nearest is another.
bool Game::Criteria::World::looks_at(u32 row, u32 types) const {
    if (row >= g.players_.size()) return false;  // "if (!(entity instanceof ServerPlayer player)) return false"
    if (LIKELY(!criteria::any_of_set(types,
                                     [&](u32 type) { return g.type_count(type) != 0 || !gen::entity_type::kInfo[type].living; })))
        return false;
    constexpr double kRange = 100.0;
    double view[3];
    g.look_of(row, g.ents_.head_yaw[row], view);  // (LivingEntity.getViewYRot(1): its head's)
    const double from[3] = {g.ents_.x[row], g.eye_y(row), g.ents_.z[row]};
    const double to[3] = {from[0] + view[0] * kRange, from[1] + view[1] * kRange, from[2] + view[2] * kRange};
    world::Aabb way;
    for (u32 a = 0; a < 3; ++a) way.min[a] = std::min(from[a], to[a]), way.max[a] = std::max(from[a], to[a]);
    const world::Aabb area = world::inflated(way, 1.0, 1.0, 1.0);
    if (LIKELY(!in_the_way(row, types, area, from, to))) return false;
    return looked_at(g, row, types) != kNobody;
}

// `types`: a set of criteria::, whoever is of none of them is nobody; ~0: whoever it is.
u32 Game::Criteria::looked_at(const Game& g, u32 row, u32 types) {
    constexpr double kRange = 100.0;
    double view[3];
    g.look_of(row, g.ents_.head_yaw[row], view);
    const double from[3] = {g.ents_.x[row], g.eye_y(row), g.ents_.z[row]};
    const double to[3] = {from[0] + view[0] * kRange, from[1] + view[1] * kRange, from[2] + view[2] * kRange};
    world::Aabb way;
    for (u32 a = 0; a < 3; ++a) way.min[a] = std::min(from[a], to[a]), way.max[a] = std::max(from[a], to[a]);
    const world::Aabb area = world::inflated(way, 1.0, 1.0, 1.0);

    double nearest = std::numeric_limits<double>::max();
    u32 hit = kNobody, part = kNone;
    const auto meets = [&](const world::Aabb& box, u32 who, u32 which) {
        double at[3];
        if (!world::clip_box(box, from, to, at)) return;
        const double dx = at[0] - from[0], dy = at[1] - from[1], dz = at[2] - from[2], d = dx * dx + dy * dy + dz * dz;
        if (d < nearest) nearest = d, hit = who, part = which;
    };
    thread_local std::vector<u32> rows;  // (once it has grown: no allocation)
    g.entities_in(area, rows);
    for (const u32 who : rows)
        if (who != row) meets(g.box_of(who), who, kNone);
    g.parts_in(area, [&](u32 dragon, u32 which) { meets(g.dragon_part_box(dragon, which), dragon, which); });
    if (hit == kNobody || (types != ~0u && !in(types, g.ents_.type[hit]))) return kNobody;  // (a part's type is its dragon's)

    // LivingEntity.hasLineOfSight: from eye to eye, 128 blocks at the most, and no block's collision shape between them. (A
    // part's eyes: EntityDimensions.scalable has them at 0.85 of its height.)
    double eyes[3] = {g.ents_.x[hit], g.ents_.y[hit] + static_cast<double>(g.size_of(hit).eyes), g.ents_.z[hit]};
    if (part != kNone) {
        const double (&its)[3] = g.dragon_of(hit).body.part[part];
        eyes[0] = its[0], eyes[1] = its[1] + static_cast<double>(phys::kDragonPart[part].height * 0.85f), eyes[2] = its[2];
    }
    const double dx = eyes[0] - from[0], dy = eyes[1] - from[1], dz = eyes[2] - from[2];
    const bool seen = std::sqrt(dx * dx + dy * dy + dz * dz) <= 128.0 &&
                      !world::clip(g.world_, from, eyes, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
    return seen ? hit : kNobody;
}

// Does the line meet the box of anybody of these types, or of a part of one? Nearly all are of others, so their types are looked
// through first, sixty-four at a time: 0.15 us for a thousand entities about, 0.6 for five thousand - where to find out which of
// them is nearest takes 1.6 and 20 (and one entity at a time would take 1 and 5).
bool Game::Criteria::World::in_the_way(u32 row, u32 types, const world::Aabb& area, const double (&from)[3],
                                       const double (&to)[3]) const {
    double at[3];
    const table::Set& of = criteria::rows().sets[types];
    const table::Span* const spans = criteria::rows().spans + of.first;
    const u16 lo = spans[0].lo, reach = static_cast<u16>(spans[of.n - 1].hi - lo);
    const u16* const type = g.ents_.type;
    const u32 n = g.ents_.size();
    for (u32 begin = 0; begin < n; begin += 64) {
        const u32 end = std::min(n, begin + 64);
        u32 any = 0;
        for (u32 who = begin; who < end; ++who) any |= static_cast<u16>(type[who] - lo) <= reach;
        if (LIKELY(!any)) continue;
        for (u32 who = begin; who < end; ++who)
            if (static_cast<u16>(type[who] - lo) <= reach && in(types, type[who]) && who != row &&
                world::clip_box(g.box_of(who), from, to, at))
                return true;
    }
    bool part = false;
    g.parts_in(area, [&](u32 dragon, u32 which) {
        part |= in(types, type[dragon]) && world::clip_box(g.dragon_part_box(dragon, which), from, to, at);
    });
    return part;
}

// ---------------------------------------------------------------------------- what is asked of several

namespace {

// (A stack, of the triggers that ask for one and nothing else of their own.)
auto the_stack(const ItemStack& stack) {
    return [&stack](const auto& w, const Term& t) { return criteria::of_stack(t.cond, stack, w.work()); };
}
auto the_entity(u32 row) {
    return [row](const auto& w, const Term& t) { return criteria::of_entity(w, t.cond, row); };
}
// PickedUpItemTrigger, PlayerInteractTrigger: `item` and `entity`.
auto stack_and_entity(const ItemStack& stack, u32 row) {
    return [&stack, row](const auto& w, const Term& t) {
        return t.field == field::kItem ? criteria::of_stack(t.cond, stack, w.work()) : criteria::of_entity(w, t.cond, row);
    };
}
// KilledTrigger: `entity` and `killing_blow`.
auto killed(u32 row, const entity::DamageSource& blow) {
    return [row, &blow](const auto& w, const Term& t) {
        return t.field == field::kBlow ? criteria::of_hit(w, t.cond, Hit{blow}) : criteria::of_entity(w, t.cond, row);
    };
}
// ItemUsedOnLocationTrigger, AnyBlockInteractionTrigger: `location`.
auto the_place(const BlockPos& pos, const ItemStack& tool) {
    return [pos, &tool](const auto& w, const Term& t) { return criteria::of_place(w, t.cond, pos, tool); };
}
// (Of what is counted, and of a block's state, every row is one of a range, of a set - or, of a set of nothing, one of kAny.)
bool number_is(u32 cond, double n) {
    return criteria::asked(cond, [n](const table::Cond& c) { return within(c.a, n); });
}
bool state_is(u32 cond, world::BlockState state) {
    return criteria::asked(cond, [state](const table::Cond& c) { return in(c.a, state); });
}
auto the_number(i32 n) {
    return [n](const auto&, const Term& t) { return number_is(t.cond, n); };
}
auto the_state(world::BlockState state) {
    return [state](const auto&, const Term& t) { return state_is(t.cond, state); };
}
// One of those that may be gone by now (Criteria::Victim).
template <class World, class Victim>
bool of_victim(const World& w, u32 cond, const Victim& v) {
    return v.row != criteria::kNobody ? criteria::of_entity(w, cond, v.row) : criteria::of_gone(w, cond, v.type);
}
// DistanceTrigger: `start_position`, of where it began, and `distance`, from there to where the player is.
template <class World>
bool of_way(const World& w, const Term& t, const double (&from)[3]) {
    const table::Cond& c = criteria::cond_at(t.cond);
    if (t.field == field::kStart) return c.kind == criteria::cond::kBeside ? w.beside_start(c.a, from) : within(c.a, from[1]);
    double now[3];
    w.player_at(now);
    return criteria::far(c, from, now);
}
auto the_way(const double (&from)[3]) {
    return [&from](const auto& w, const Term& t) { return of_way(w, t, from); };
}
u32 cond_of(Terms terms, u8 of) {  // the condition of a field that a criterion has once; kNobody: it does not ask
    for (const Term& t : terms)
        if (t.field == of) return t.cond;
    return criteria::kNobody;
}

}  // namespace

// ---------------------------------------------------------------------------- the triggers

void Game::Criteria::player_killed_entity(Game& g, u32 pi, u32 entity, const DamageSource& blow) {
    World::each(g, pi, trigger::kPlayerKilledEntity, killed(entity, blow));
}
void Game::Criteria::entity_killed_player(Game& g, u32 pi, u32 entity, const DamageSource& blow) {
    World::each(g, pi, trigger::kEntityKilledPlayer, killed(entity, blow));
}
void Game::Criteria::kill_mob_near_sculk_catalyst(Game& g, u32 pi, u32 entity, const DamageSource& blow) {
    World::each(g, pi, trigger::kKillMobNearSculkCatalyst, killed(entity, blow));
}

// (Every tick, for every block a player is in: whether anybody at all asks for that one comes ahead of who still does.)
void Game::Criteria::enter_block(Game& g, u32 pi, world::BlockState state) {
    if (LIKELY(!heard(g, pi, trigger::kEnterBlock) || !in(criteria::rows().entered, state))) return;
    World::each(g, pi, trigger::kEnterBlock, the_state(state));
}
bool Game::Criteria::enters_any_block() {
    // (Of the jar's: water, and a gateway of the end. A fluid and what does something to who is in it is named anyway.)
    return criteria::any_of_set(criteria::rows().entered, [](u32 state) {
        namespace gp = gen::physics;
        return gp::kMaterials[gp::kState[state] >> gp::kMaterialShift].inside == gp::kInsideNone &&
               world::fluid_of(static_cast<world::BlockState>(state)) == 0;
    });
}
void Game::Criteria::slide_down_block(Game& g, u32 pi, world::BlockState state) {
    World::each(g, pi, trigger::kSlideDownBlock, the_state(state));
}

// InventoryChangeTrigger. A thousand nine hundred criteria listen to it for as long as a player does not know every recipe, and
// it is called for every stack that moves: so what is asked is the stack's item alone, for what it has that is still open - and
// of one whose recipes are known, nothing. `whole`: and the few that ask for more than one stack are asked, of all there are.
void Game::Criteria::inventory_changed(Game& g, u32 pi, const ItemStack& changed, bool whole) {
    if (UNLIKELY(!heard(g, pi, trigger::kInventoryChanged))) return;
    const World w{g, pi};
    const auto listening = [&](u32 c) { return w.listening(c); };
    const std::span<const ItemStack> all = g.players_[pi].menu.inv.items;
    // (Of a pack's: what else is asked of the stack that changed, how many slots have any, and of the player.)
    const auto rest = [&](u32 c) {
        const Terms terms = criteria::terms_of(c);
        return w.met_by(c, criteria::of_inventory(c, all, w.work()) &&
                               std::all_of(terms.begin(), terms.end(),
                                           [&](const Term& t) {
                                               return t.field != field::kItem || criteria::of_stack(t.cond, changed, w.work());
                                           }) &&
                               w.of_player(terms));
    };
    Met met;
    criteria::of_changed(changed, listening, rest, met);
    if (whole) {
        for (const u16 c : criteria::of_trigger(trigger::kInventoryChanged))
            if (listening(c) && w.met_by(c, criteria::of_inventory(c, all, w.work()) && w.of_player(criteria::terms_of(c))))
                met.add(c);
        w.find_advanced(trigger::kInventoryChanged, met);
    }
    World::award(g, pi, met);  // (`changed` is asked for no more: what follows may move it)
}

// The listener of ServerPlayer.initMenu, "slotChanged(menu, slot, changedItem)": INVENTORY_CHANGED of each slot of the player's
// own inventory that is found changed, in the order of the menu's slots. Those that ask for the whole inventory ask the same one
// for every slot of a look, so they are asked with the first.
void Game::Criteria::look(Game& g, u32 pi, bool own) {
    if (UNLIKELY(!g.has_.advancements)) return;  // (nobody asks what a slot has, ever)
    bool first = true;
    g.players_[pi].menu.look(own, [&](const ItemStack& changed) {  // (a stack of its own: an award may move the one in the slot)
        inventory_changed(g, pi, changed, std::exchange(first, false));
    });
}

void Game::Criteria::recipe_unlocked(Game& g, u32 pi, RecipeNumber recipe) {
    if (!heard(g, pi, trigger::kRecipeUnlocked)) return;
    // (The jar's criteria know a recipe by its place among the jar's, a pack's by its name.)
    const World w{g, pi};
    Met met;
    for (const u16 c : criteria::of_recipe(place_in_the_jar(recipe), recipe_id(recipe)))
        if (w.listening(c) && (LIKELY(!criteria::rows().criteria[c].asks) || w.met_by(c, w.of_player(criteria::terms_of(c)))))
            met.add(c);
    World::award(g, pi, met);
}

void Game::Criteria::player_hurt_entity(Game& g, u32 pi, u32 entity, const DamageSource& source, float dealt, float taken,
                                        bool blocked) {
    World::each(g, pi, trigger::kPlayerHurtEntity, [&](const World& w, const Term& t) {
        return t.field == field::kEntity ? criteria::of_entity(w, t.cond, entity)
                                         : criteria::of_hit(w, t.cond, Hit{source, dealt, blocked, taken});
    });
}
void Game::Criteria::entity_hurt_player(Game& g, u32 pi, const DamageSource& source, float dealt, float taken, bool blocked) {
    World::each(g, pi, trigger::kEntityHurtPlayer,
                [&](const World& w, const Term& t) { return criteria::of_hit(w, t.cond, Hit{source, dealt, blocked, taken}); });
}

void Game::Criteria::enchanted_item(Game& g, u32 pi, const ItemStack& stack, i32 levels) {
    World::each(g, pi, trigger::kEnchantedItem, [&](const World& w, const Term& t) {
        return t.field == field::kLevels ? number_is(t.cond, levels) : criteria::of_stack(t.cond, stack, w.work());
    });
}
void Game::Criteria::filled_bucket(Game& g, u32 pi, const ItemStack& bucket) {
    World::each(g, pi, trigger::kFilledBucket, the_stack(bucket));
}
// PotionsPredicate.matches(potionContents): "this.potions.get().contains(potion.get())", and of its effects. (They are the
// potion's here. What somebody has given a stack besides and then taken out of a brewing stand is not told.)
void Game::Criteria::brewed_potion(Game& g, u32 pi, i32 potion) {
    World::each(g, pi, trigger::kBrewedPotion, [&](const World& w, const Term& t) {
        const ItemStack stack =
            potion >= 0 ? item::potion_stack(gen::item::kPotion, static_cast<u32>(potion)) : ItemStack(gen::item::kPotion, 1);
        return criteria::rows().beside->potions[criteria::cond_at(t.cond).a].matches(StackComponents(stack), w.work());
    });
}
void Game::Criteria::construct_beacon(Game& g, u32 pi, i32 levels) {
    World::each(g, pi, trigger::kConstructBeacon, the_number(levels));
}
// "xd = player.getX() - feature.getX(); zd = player.getZ() - feature.getZ(); ... this.distance.matchesSqr(xd * xd + zd * zd)"
void Game::Criteria::used_ender_eye(Game& g, u32 pi, BlockPos stronghold) {
    const double xd = g.ents_.x[pi] - stronghold.x, zd = g.ents_.z[pi] - stronghold.z;
    World::each(g, pi, trigger::kUsedEnderEye,
                [far = xd * xd + zd * zd](const World&, const Term& t) { return number_is(t.cond, far); });
}
void Game::Criteria::summoned_entity(Game& g, u32 pi, u32 entity) {
    World::each(g, pi, trigger::kSummonedEntity, the_entity(entity));
}

// BredAnimalsTrigger: "if (child.isPresent() && (childContext == null || !child.get().test(childContext))) return false; return
// matches(parent, parentContext) && matches(partner, partnerContext) || matches(parent, partnerContext) && matches(partner,
// parentContext)".
void Game::Criteria::bred_animals(Game& g, u32 pi, u32 parent, u32 partner, u32 child) {
    World::hear(g, pi, trigger::kBredAnimals, [&](const World& w, Terms terms) {
        const auto is = [&](u8 of, u32 row) {
            const u32 cond = cond_of(terms, of);
            return cond == criteria::kNobody || criteria::of_entity(w, cond, row);
        };
        return is(field::kChild, child) && ((is(field::kParent, parent) && is(field::kPartner, partner)) ||
                                            (is(field::kParent, partner) && is(field::kPartner, parent)));
    });
}

// Once a second a player (ServerPlayer.doTick). Of the jar's all but six of its criteria are a biome each: where it is is looked
// up once, and says which of them it is. The structures ask what the chunk keeps, which for most chunks is nothing.
//
// Where it is, is where its own travel has just taken it (phys::OwnWay), for that is put right behind doTick only
// (ServerGamePacketListenerImpl.tickPlayer: "player.absSnapTo(firstGoodX, firstGoodY, firstGoodZ, ...)"): who falls is some way
// ahead of its client.
void Game::Criteria::location(Game& g, u32 pi) {
    if (LIKELY(!heard(g, pi, trigger::kLocation))) return;
    const Player& p = g.players_[pi];  // (Who looks through another's eyes has been taken there since: Game::tick_camera.)
    const World w{g, pi, LIKELY(p.camera == Player::kNoCamera) ? p.own.at : nullptr};
    Met met;
    if (const BlockPos pos = w.place_of(pi); w.loaded(pos))
        for (const u16 c : criteria::of_biome(g.biome_at(pos.x, pos.y, pos.z)))
            if (w.listening(c)) met.add(c);
    w.find(trigger::kLocation, [](const World&, Terms) { return true; }, met);  // (PlayerTrigger: the player is all it asks for)
    World::award(g, pi, met);
}
void Game::Criteria::tick(Game& g, u32 pi) { World::each(g, pi, trigger::kTick); }
void Game::Criteria::slept_in_bed(Game& g, u32 pi) { World::each(g, pi, trigger::kSleptInBed); }
void Game::Criteria::hero_of_the_village(Game& g, u32 pi) { World::each(g, pi, trigger::kHeroOfTheVillage); }
void Game::Criteria::voluntary_exile(Game& g, u32 pi) { World::each(g, pi, trigger::kVoluntaryExile); }
void Game::Criteria::avoid_vibration(Game& g, u32 pi) { World::each(g, pi, trigger::kAvoidVibration); }
void Game::Criteria::started_riding(Game& g, u32 pi) { World::each(g, pi, trigger::kStartedRiding); }

void Game::Criteria::cured_zombie_villager(Game& g, u32 pi, u32 zombie, u32 villager) {
    World::each(g, pi, trigger::kCuredZombieVillager, [&](const World& w, const Term& t) {
        if (t.field == field::kVillager) return criteria::of_entity(w, t.cond, villager);
        return of_victim(w, t.cond, Victim{gen::entity_type::kZombieVillager, zombie});
    });
}
void Game::Criteria::villager_trade(Game& g, u32 pi, u32 merchant, const ItemStack& bought) {
    World::each(g, pi, trigger::kVillagerTrade, stack_and_entity(bought, merchant));
}
// ItemDurabilityTrigger: "this.durability.matches(itemStack.getMaxDamage() - newDurability)", "this.delta.matches(
// itemStack.getDamageValue() - newDurability)".
void Game::Criteria::item_durability_changed(Game& g, u32 pi, const ItemStack& stack, i32 damage) {
    World::each(g, pi, trigger::kItemDurabilityChanged, [&](const World& w, const Term& t) {
        if (t.field == field::kDurability) return number_is(t.cond, java_sub(item::max_damage(stack), damage));
        if (t.field == field::kDelta) return number_is(t.cond, java_sub(item::damage_value(stack), damage));
        return criteria::of_stack(t.cond, stack, w.work());
    });
}

void Game::Criteria::levitation(Game& g, u32 pi, const double (&from)[3], i32 ticks) {
    World::each(g, pi, trigger::kLevitation, [&](const World& w, const Term& t) {
        return t.field == field::kDuration ? number_is(t.cond, ticks) : of_way(w, t, from);
    });
}
void Game::Criteria::nether_travel(Game& g, u32 pi, const double (&from)[3]) {
    World::each(g, pi, trigger::kNetherTravel, the_way(from));
}
void Game::Criteria::fall_from_height(Game& g, u32 pi, const double (&from)[3]) {
    World::each(g, pi, trigger::kFallFromHeight, the_way(from));
}
void Game::Criteria::ride_entity_in_lava(Game& g, u32 pi, const double (&from)[3]) {
    World::each(g, pi, trigger::kRideEntityInLava, the_way(from));
}
void Game::Criteria::fall_after_explosion(Game& g, u32 pi, const double (&from)[3], const Victim& cause) {
    World::each(g, pi, trigger::kFallAfterExplosion, [&](const World& w, const Term& t) {
        if (t.field != field::kCause) return of_way(w, t, from);
        return cause.type != kNobody && of_victim(w, t.cond, cause);  // "if (cause == null) return false"
    });
}
void Game::Criteria::changed_dimension(Game& g, u32 pi, u8 from, u8 to) {
    World::each(g, pi, trigger::kChangedDimension, [from, to](const World&, const Term& t) {
        return criteria::of_dimension(t.cond, t.field == field::kFrom ? from : to);
    });
}

void Game::Criteria::tame_animal(Game& g, u32 pi, u32 animal) { World::each(g, pi, trigger::kTameAnimal, the_entity(animal)); }
void Game::Criteria::consume_item(Game& g, u32 pi, const ItemStack& stack) {
    World::each(g, pi, trigger::kConsumeItem, the_stack(stack));
}
void Game::Criteria::used_totem(Game& g, u32 pi, const ItemStack& stack) {
    World::each(g, pi, trigger::kUsedTotem, the_stack(stack));
}
void Game::Criteria::shot_crossbow(Game& g, u32 pi, const ItemStack& crossbow) {
    World::each(g, pi, trigger::kShotCrossbow, the_stack(crossbow));
}
void Game::Criteria::using_item(Game& g, u32 pi, const ItemStack& stack) {
    World::each(g, pi, trigger::kUsingItem, the_stack(stack));
}

void Game::Criteria::placed_block(Game& g, u32 pi, BlockPos pos, const ItemStack& tool) {
    World::each(g, pi, trigger::kPlacedBlock, the_place(pos, tool));
}
void Game::Criteria::item_used_on_block(Game& g, u32 pi, BlockPos pos, const ItemStack& tool) {
    World::each(g, pi, trigger::kItemUsedOnBlock, the_place(pos, tool));
}
void Game::Criteria::allay_drop_item_on_block(Game& g, u32 pi, BlockPos pos, const ItemStack& stack) {
    World::each(g, pi, trigger::kAllayDropItemOnBlock, the_place(pos, stack));
}
void Game::Criteria::any_block_use(Game& g, u32 pi, BlockPos pos, const ItemStack& tool) {
    World::each(g, pi, trigger::kAnyBlockUse, the_place(pos, tool));
}
void Game::Criteria::default_block_use(Game& g, u32 pi, BlockPos pos) {
    World::each(g, pi, trigger::kDefaultBlockUse, the_place(pos, ItemStack()));
}

void Game::Criteria::effects_changed(Game& g, u32 pi, u32 source) {
    World::each(g, pi, trigger::kEffectsChanged, [&](const World& w, const Term& t) {
        if (t.field != field::kEffects) return criteria::of_entity(w, t.cond, source);
        const table::Cond& c = criteria::cond_at(t.cond);
        return c.kind == criteria::cond::kBeside ? w.beside_effects(c.a) : w.has_effects(c.a);
    });
}

// FishingRodHookedTrigger: `rod`; `entity`, of "hook.getHookedIn() != null ? hook.getHookedIn() : hook"; and `item`:
// "hookedIn.getOptional(THIS_ENTITY) instanceof ItemEntity item && this.item.get().test(item.getItem())", or one of what was
// caught.
void Game::Criteria::fishing_rod_hooked(Game& g, u32 pi, const ItemStack& rod, u32 hook, u32 hooked,
                                        std::span<const ItemStack> caught) {
    World::each(g, pi, trigger::kFishingRodHooked, [&](const World& w, const Term& t) {
        if (t.field == field::kRod) return criteria::of_stack(t.cond, rod, w.work());
        if (t.field == field::kHooked) return criteria::of_entity(w, t.cond, hooked != kNobody ? hooked : hook);
        if (hooked != kNobody && w.type(hooked) == gen::entity_type::kItem &&
            criteria::of_stack(t.cond, g.ents_.item[hooked], w.work()))
            return true;
        return std::any_of(caught.begin(), caught.end(),
                           [&](const ItemStack& s) { return criteria::of_stack(t.cond, s, w.work()); });
    });
}

// ChanneledLightningTrigger: of each of `victims` there is one that is so - which may be the same for two of them.
void Game::Criteria::channeled_lightning(Game& g, u32 pi, std::span<const Victim> victims) {
    World::each(g, pi, trigger::kChanneledLightning, [&](const World& w, const Term& t) {
        return std::any_of(victims.begin(), victims.end(), [&](const Victim& v) { return of_victim(w, t.cond, v); });
    });
}

// KilledByArrowTrigger: "if (firedFromWeapon.isPresent() && (weapon == null || !firedFromWeapon.get().test(weapon))) return
// false"; each of `victims` takes one of those there are; and how many kinds of them there are
// ("entityTypes.add(victim.getType())").
void Game::Criteria::killed_by_arrow(Game& g, u32 pi, std::span<const Victim> victims, const ItemStack* weapon) {
    World::hear(g, pi, trigger::kKilledByArrow, [&](const World& w, Terms terms) {
        std::bitset<gen::entity_type::kCount> kinds;
        for (const Victim& v : victims) kinds.set(v.type);
        for (const Term& t : terms) {
            if (t.field == field::kWeapon && !(weapon && criteria::of_stack(t.cond, *weapon, w.work()))) return false;
            if (t.field == field::kNumber && !number_is(t.cond, static_cast<double>(kinds.count()))) return false;
        }
        return criteria::each_takes_one(terms, field::kVictim, victims.size(),
                                        [&](u32 cond, usize i) { return of_victim(w, cond, victims[i]); });
    });
}
void Game::Criteria::spear_mobs(Game& g, u32 pi, i32 count) { World::each(g, pi, trigger::kSpearMobs, the_number(count)); }

void Game::Criteria::bee_nest_destroyed(Game& g, u32 pi, world::BlockState state, const ItemStack& tool, i32 bees) {
    World::each(g, pi, trigger::kBeeNestDestroyed, [&](const World& w, const Term& t) {
        return t.field == field::kState    ? state_is(t.cond, state)
               : t.field == field::kNumber ? number_is(t.cond, bees)
                                           : criteria::of_stack(t.cond, tool, w.work());
    });
}
void Game::Criteria::target_hit(Game& g, u32 pi, u32 projectile, const double (&)[3], i32 signal) {
    World::each(g, pi, trigger::kTargetHit, [&](const World& w, const Term& t) {
        return t.field == field::kNumber ? number_is(t.cond, signal) : criteria::of_entity(w, t.cond, projectile);
    });
}
void Game::Criteria::player_generates_container_loot(Game& g, u32 pi, std::string_view name) {
    World::each(g, pi, trigger::kPlayerGeneratesContainerLoot,
                [&](const World&, const Term& t) { return criteria::of_name(t.cond, name); });
}

void Game::Criteria::thrown_item_picked_up_by_entity(Game& g, u32 pi, const ItemStack& stack, u32 entity) {
    World::each(g, pi, trigger::kThrownItemPickedUpByEntity, stack_and_entity(stack, entity));
}
void Game::Criteria::thrown_item_picked_up_by_player(Game& g, u32 pi, const ItemStack& stack, u32 thrower) {
    World::each(g, pi, trigger::kThrownItemPickedUpByPlayer, stack_and_entity(stack, thrower));
}
void Game::Criteria::player_interacted_with_entity(Game& g, u32 pi, const ItemStack& stack, u32 entity) {
    World::each(g, pi, trigger::kPlayerInteractedWithEntity, stack_and_entity(stack, entity));
}
void Game::Criteria::player_sheared_equipment(Game& g, u32 pi, const ItemStack& stack, u32 entity) {
    World::each(g, pi, trigger::kPlayerShearedEquipment, stack_and_entity(stack, entity));
}

// LightningStrikeTrigger: `lightning`, and `bystander` - "entitiesAround.stream().noneMatch(bystander)" is what says no.
void Game::Criteria::lightning_strike(Game& g, u32 pi, u32 bolt, std::span<const u32> bystanders) {
    World::each(g, pi, trigger::kLightningStrike, [&](const World& w, const Term& t) {
        if (t.field == field::kLightning) return criteria::of_entity(w, t.cond, bolt);
        return std::any_of(bystanders.begin(), bystanders.end(), [&](u32 row) { return criteria::of_entity(w, t.cond, row); });
    });
}

namespace {

// RecipeCraftedTrigger: the recipe, and each of `ingredients` takes one of the stacks that went into it. (The jar's name a recipe
// by its place among the jar's, a pack's by what it is called.)
auto made(RecipeNumber recipe, std::span<const ItemStack> from) {
    return [recipe, place = place_in_the_jar(recipe), from](const auto& w, Terms terms) {
        const u32 cond = cond_of(terms, field::kRecipe);
        return cond != criteria::kNobody &&
               criteria::asked(cond,
                               [&](const table::Cond& c) {
                                   return c.kind == criteria::cond::kNamed ? criteria::rows().names[c.a] == recipe_id(recipe)
                                                                           : c.a == place;
                               }) &&
               criteria::each_takes_one(terms, field::kIngredient, from.size(),
                                        [&](u32 which, usize i) { return criteria::of_stack(which, from[i], w.work()); });
    };
}

}  // namespace

void Game::Criteria::recipe_crafted(Game& g, u32 pi, RecipeNumber recipe, std::span<const ItemStack> ingredients) {
    if (recipe != kNoRecipe) World::hear(g, pi, trigger::kRecipeCrafted, made(recipe, ingredients));
}
void Game::Criteria::crafter_recipe_crafted(Game& g, u32 pi, RecipeNumber recipe, std::span<const ItemStack> ingredients) {
    if (recipe != kNoRecipe) World::hear(g, pi, trigger::kCrafterRecipeCrafted, made(recipe, ingredients));
}

}  // namespace server
