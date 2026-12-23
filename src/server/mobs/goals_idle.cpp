// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of a mob that is after nothing (net.minecraft.world.entity.ai.goal, 26.3), each read from the jar:
//   FloatGoal                         it keeps itself up in water and in lava
//   PanicGoal                         hurt by what makes it panic, it runs - to water, if it burns
//   TemptGoal                         it follows a player who holds what it likes
//   WaterAvoidingRandomStrollGoal     now and then it walks somewhere (RandomStrollGoal), on land
//   RandomStrollGoal                  ...wherever, water or land
//   RandomSwimmingGoal                ...wherever it can swim
//   LookAtPlayerGoal                  now and then it looks at a player who is near
//   RandomLookAroundGoal              ...or just about
//   ClimbOnTopOfPowderSnowGoal        what walks on powder snow and is in it jumps until it is on top
//   MoveBackToVillageGoal             out of a village, now and then it walks back towards one (an iron golem)
//   GolemRandomStrollInVillageGoal    now and then it walks somewhere - by a villager or a point of interest, if any
// and the table of every kind (kGoalOps). docs/conventions/mob-ai.md has the rules: a draw is made in the
// form vanilla makes it and as often, and where in a function it is made is vanilla's place.
#include <cmath>

#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/villager.hpp"

#include "ai/control.hpp"
#include "world/block.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// The goal objects' fields (PanicState, LookAtState, TemptState: goals.hpp).
struct LookAroundState {
    double rel_x, rel_z;
    i32 look_time;
};

constexpr u32 kNone = entity::kNone;

// Vec3.atBottomCenterOf(pos)
ALWAYS_INLINE void bottom_center(BlockPos p, double out[3]) {
    out[0] = static_cast<double>(p.x) + 0.5, out[1] = static_cast<double>(p.y), out[2] = static_cast<double>(p.z) + 0.5;
}

// RandomStrollGoal.canUse, of an interval and whether it asks how long nobody was near: "if (mob.hasControllingPassenger())
// return false; if (!forceTrigger) { if (checkNoActionTime && mob.getNoActionTime() >= 100) return false; if (mob.getRandom()
// .nextInt(reducedTickDelay(interval)) != 0) return false; }" - then its class's getPosition, and "forceTrigger = false".
template <class Position>
ALWAYS_INLINE bool random_stroll_draws(Game::MobTick& t, StrollState& s, i32 interval, bool check_no_action,
                                       Position&& position) {
    if (UNLIKELY(Goals::steered(t))) return false;
    if (!s.force_trigger) {
        if (check_no_action && t.mind.no_action_time >= 100) return false;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(interval))) != 0) return false;
    }
    if (!position()) return false;
    s.force_trigger = false;
    return true;
}

}  // namespace

// Entity.hasControllingPassenger: somebody sits on it and steers it.
bool Goals::steered(const T& t) { return UNLIKELY(t.g.ents_.mounted(t.row)) && t.g.controlling_passenger(t.row) != kNone; }

// What a place is worth to the mob that looks for one (PathfinderMob.getWalkTargetValue), and the question a
// place is asked with.
float Goals::walk_value(void* ctx, BlockPos pos) {
    const T& t = *static_cast<const T*>(ctx);
    if (const auto fn = hooks_of(t.mind.type).walk_value; UNLIKELY(fn != nullptr)) return fn(t, pos);
    // Hoglin.getWalkTargetValue: "if (HoglinAi.isPosNearNearestRepellent(this, pos)) return -1.0f" - of its brain, not
    // of the place.
    if (UNLIKELY(t.type.walk_value == mobs::kWalkValueHoglin) && Behaviors::near_repellent(t, pos)) return -1.0f;
    const float value = t.g.walk_target_value(t.type.walk_value, pos);
    // Strider.getWalkTargetValue: "... is(FluidTags.LAVA) ? 10.0f : (isInLava() ? Float.NEGATIVE_INFINITY : 0.0f)": one that is
    // in lava goes nowhere but to more of it (RandomPos takes no place that is worth no more than that).
    if (UNLIKELY(t.type.walk_value == mobs::kWalkValueStrider) && value == 0.0f && t.self.in_lava)
        return -std::numeric_limits<float>::infinity();
    return value;
}
ai::PosAsk Goals::pos_ask(T& t) { return {t.env.blocks, t.self, t.way().nav, t.random(), walk_value, &t}; }

// ---------------------------------------------------------------------------- FloatGoal

// "mob.getNavigation().setCanFloat(true)" - and what Mob.jumpInLiquid asks (phys::Steer)
void Goals::float_made(ai::Mind& mind, const Row&) { ai::nav_set_can_float(mind); }

// "mob.isInFluidDeeperThan(mob.getFluidJumpThreshold(), FluidTags.ENTITY_FLOATABLE) || mob.isInLava()" - by where its eyes
// are now: a chick, a polar bear's cub floats in water its mother stands in.
bool Goals::float_can_use(T& t, const Row&, void*) {
    const phys::Body& body = t.g.movers_[t.slot].body;
    return body.water_height > t.jump_threshold() || t.self.in_lava;
}

void Goals::float_tick(T& t, const Row&, void*) {
    if (t.next_float() < 0.8f) ai::jump(t.mind);
}

// ---------------------------------------------------------------------------- PanicGoal

// PanicGoal.lookForWater(level, mob, xzDist) and AnimalPanic.lookForWater: from a cell that is no block's, the nearest
// cell of water within so many blocks - five, of all but a turtle - and one up or down - nearest as
// BlockPos.withinBoxByManhattanDistance walks them. `wide`: AnimalPanic's, of a mob two blocks wide ("Mth.ceil(
// mob.getBbWidth()) == 2") - water with water south, east and south-east of it.
bool Goals::look_for_water(T& t, bool wide, BlockPos& found, i32 reach) {
    const i32 ox = floor_i(t.self.x), oy = floor_i(t.self.y), oz = floor_i(t.self.z);
    const world::Dimension& w = t.g.world_;
    double top;
    if (ai::collision_top(w, ox, oy, oz, w.block(ox, oy, oz), top)) return false;
    constexpr i32 kReachY = 1;
    for (i32 depth = 0; depth <= reach + kReachY + reach; ++depth) {
        const i32 max_x = std::min(reach, depth);
        for (i32 x = -max_x; x <= max_x; ++x) {
            const i32 max_y = std::min(kReachY, depth - std::abs(x));
            for (i32 y = -max_y; y <= max_y; ++y) {
                const i32 z = depth - std::abs(x) - std::abs(y);
                if (z > reach) continue;
                for (const i32 zz : {z, -z}) {
                    const i32 px = ox + x, py = oy + y, pz = oz + zz;
                    if (world::holds_water(w.block(px, py, pz)) &&
                        (!wide || (world::holds_water(w.block(px, py, pz + 1)) && world::holds_water(w.block(px + 1, py, pz)) &&
                                   world::holds_water(w.block(px + 1, py, pz + 1))))) {
                        found = {px, py, pz};
                        return true;
                    }
                    if (z == 0) break;  // (its mirror is itself)
                }
            }
        }
    }
    return false;
}

// shouldPanic: "getLastDamageSource() != null && getLastDamageSource().is(panicCausingDamageTypes.apply(mob))" - what
// hurt it within the last forty ticks, of the tag PANIC_CAUSES; of a polar bear's (the row's first float) a grown
// one's is PANIC_ENVIRONMENTAL_CAUSES ("bear.isBaby() ? PANIC_CAUSES : PANIC_ENVIRONMENTAL_CAUSES") - and of a goal that was
// given that tag (the second: a wolf's), whatever its age.
bool Goals::should_panic(const T& t, const Row& row) {
    const entity::Vitals& v = t.g.movers_[t.slot].vitals;
    if (!v.has_last_damage || t.g.time_ - v.last_damage_stamp > 40) return false;
    const u64 causes = UNLIKELY(row.f[1] != 0.0f || (row.f[0] != 0.0f && t.g.age_of(t.row) >= 0))
                           ? dmg::kTagPanicEnvironmentalCauses
                           : dmg::kTagPanicCauses;
    return (dmg::kTypes[v.last_damage_type].tags & causes) != 0;
}

bool Goals::panic_can_use(T& t, const Row& row, void* state) {
    PanicState& s = *static_cast<PanicState*>(state);
    if (!should_panic(t, row)) return false;
    const phys::Body& body = t.g.movers_[t.slot].body;
    if (body.fire_ticks > 0 && !body.fire_immune) {  // isOnFire
        if (BlockPos water; look_for_water(t, false, water)) {
            s.pos[0] = static_cast<double>(water.x), s.pos[1] = static_cast<double>(water.y),
            s.pos[2] = static_cast<double>(water.z);
            return true;
        }
    }
    // findRandomPosition: DefaultRandomPos.getPos(mob, 5, 4)
    return ai::default_random_pos(pos_ask(t), 5, 4, s.pos);
}

void Goals::panic_start(T& t, const Row& row, void* state) {
    PanicState& s = *static_cast<PanicState*>(state);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.pos[0], s.pos[1], s.pos[2], 1, row.speed);
    s.running = true;
}

void Goals::panic_stop(T&, const Row&, void* state) { static_cast<PanicState*>(state)->running = false; }

bool Goals::panic_can_continue(T& t, const Row&, void*) { return !t.way().nav.done(); }

// ---------------------------------------------------------------------------- TemptGoal

// canUse - and canContinueToUse of a goal that cannot be scared (canScare), which is every one but an ocelot's and a cat's:
// theirs asks tempt_keeps_still before it.
bool Goals::tempt_can_use(T& t, const Row& row, void* state) {
    TemptState& s = *static_cast<TemptState*>(state);
    if (s.calm_down > 0) {
        --s.calm_down;
        return false;
    }
    // "getNearestPlayer(targetingConditions.range(mob.getAttributeValue(TEMPT_RANGE)), mob)": TEMPT_TARGETING is
    // forNonCombat().ignoreLineOfSight(), and its selector the player's hands (shouldFollow).
    Game& g = t.g;
    Game::Targeting how;
    how.range = g.ents_.attrs.value(t.slot, entity::attr::kTemptRange);
    how.line_of_sight = false;
    const std::span<const unsigned short> items{mobs::kItems + row.items, row.item_count};
    const u32 found = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [&](u32 pi) {
        for (const u32 hand : {item::equip::kMainhand, item::equip::kOffhand}) {
            const ItemStack& held = g.equipment(pi, hand);
            if (held.empty()) continue;
            for (const unsigned short food : items)
                if (held.item() == food) return true;
        }
        return false;
    });
    s.player = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

// canContinueToUse, of what it asks ahead of "canUse()" where canScare says that it may be scared: whoever holds the food and is
// less than six blocks away has neither moved - since it began, or since they were last further off than that - nor turned by
// more than five degrees either way since it was last asked. (What the angles are as it begins, start does not say: nought, or
// what they were the last time - so the first look of one who is near and looks elsewhere is one too many. Vanilla's.)
bool Goals::tempt_keeps_still(T& t, TemptState& s) {
    const entity::Store& e = t.g.ents_;
    const u32 player = e.resolve(s.player);
    if (player == kNone) return true;  // (gone: canUse finds another, or nobody)
    const double x = e.x[player], y = e.y[player], z = e.z[player];
    const float x_rot = e.pitch[player], y_rot = e.yaw[player];
    if (distance_sqr(t.self, x, y, z) < 36.0) {
        const double dx = x - s.p[0], dy = y - s.p[1], dz = z - s.p[2];
        if (dx * dx + dy * dy + dz * dz > 0.010000000000000002) return false;
        if (std::abs(static_cast<double>(x_rot) - static_cast<double>(s.rot[0])) > 5.0 ||
            std::abs(static_cast<double>(y_rot) - static_cast<double>(s.rot[1])) > 5.0)
            return false;
    } else {
        s.p[0] = x, s.p[1] = y, s.p[2] = z;
    }
    s.rot[0] = x_rot, s.rot[1] = y_rot;
    return true;
}

void Goals::tempt_start(T& t, const Row&, void* state) {
    TemptState& s = *static_cast<TemptState*>(state);
    const u32 player = t.g.ents_.resolve(s.player);
    if (player != kNone) s.p[0] = t.g.ents_.x[player], s.p[1] = t.g.ents_.y[player], s.p[2] = t.g.ents_.z[player];
    s.running = true;
}

void Goals::tempt_stop(T& t, const Row&, void* state) {
    TemptState& s = *static_cast<TemptState*>(state);
    s.player = 0;
    ai::nav_stop(t.way().nav, t.env.pool);  // stopNavigation
    s.calm_down = ai::reduced_tick_delay(100);
    s.running = false;
}

void Goals::tempt_tick(T& t, const Row& row, void* state) {
    TemptState& s = *static_cast<TemptState*>(state);
    Game& g = t.g;
    const u32 player = g.ents_.resolve(s.player);
    if (player == kNone) return;  // (gone since the selector last asked: it asks again before the next tick)
    const double px = g.ents_.x[player], py = g.ents_.y[player], pz = g.ents_.z[player];
    // "getLookControl().setLookAt(player, getMaxHeadYRot() + 20, getMaxHeadXRot())"
    ai::set_look_at(t.mind, px, g.eye_y(player), pz, static_cast<float>(t.self.max_head_y + 20),
                    static_cast<float>(t.self.max_head_x));
    constexpr double kStopDistance = 2.5;  // DEFAULT_STOP_DISTANCE: every TemptGoal that is built has it
    if (distance_sqr(t.self, px, py, pz) < kStopDistance * kStopDistance)
        ai::nav_stop(t.way().nav, t.env.pool);
    else  // navigateTowards: "getNavigation().moveTo(player, speedModifier)"
        ai::nav_move_to_entity(t.way(), t.goer(), t.env, {floor_i(px), floor_i(py), floor_i(pz)}, row.speed);
}

// ---------------------------------------------------------------------------- WaterAvoidingRandomStrollGoal

bool Goals::stroll_can_use(T& t, const Row& row, void* state) {
    StrollState& s = *static_cast<StrollState*>(state);
    // RandomStrollGoal.canUse: not of a mob that somebody steers ("if (mob.hasControllingPassenger()) return false"), nor of one
    // no player has been near for a hundred ticks, and one time in sixty of the selector's - "nextInt(reducedTickDelay(
    // interval)) != 0", of the 120 it is made with.
    if (UNLIKELY(Goals::steered(t))) return false;
    if (!s.force_trigger) {
        if (t.mind.no_action_time >= 100) return false;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(120))) != 0) return false;
    }
    // WaterAvoidingRandomStrollGoal.getPosition: out of water, a place on land (or, one time in a thousand,
    // anywhere: PROBABILITY - of an enderman's, which is made with nought, never: the row's); in water, land
    // within fifteen blocks - or anywhere, if there is none.
    const ai::PosAsk ask = pos_ask(t);
    bool found;
    if (t.self.in_water) {
        found = ai::land_random_pos(ask, 15, 7, s.wanted) || ai::default_random_pos(ask, 10, 7, s.wanted);
    } else if (t.next_float() >= row.f[0]) {
        found = ai::land_random_pos(ask, 10, 7, s.wanted);
    } else {
        found = ai::default_random_pos(ask, 10, 7, s.wanted);
    }
    if (!found) return false;
    s.force_trigger = false;
    return true;
}

// RandomStrollGoal.canUse, as WaterAvoidingRandomStrollGoal's above, with its own getPosition: "DefaultRandomPos.getPos(mob,
// 10, 7)" - in water or out. (Every one that is built checks the mob's no action time; its interval is the row's: the 120 of
// DEFAULT_INTERVAL, or what its class says.)
bool Goals::random_stroll_can_use(T& t, const Row& row, void* state) {
    StrollState& s = *static_cast<StrollState*>(state);
    return random_stroll_draws(t, s, row.n, true, [&] { return ai::default_random_pos(pos_ask(t), 10, 7, s.wanted); });
}

// RandomSwimmingGoal: RandomStrollGoal's, with a getPosition of its own - "BehaviorUtils.getRandomSwimmablePos(mob, 10, 7)".
bool Goals::random_swim_can_use(T& t, const Row& row, void* state) {
    StrollState& s = *static_cast<StrollState*>(state);
    return random_stroll_draws(t, s, row.n, true, [&] { return ai::random_swimmable_pos(pos_ask(t), 10, 7, s.wanted); });
}

// MoveTowardsRestrictionGoal.canUse: it is not within its home, and goes to a place that lies towards the middle of that. (Of
// a blaze, which nobody leads, a home is a tag's to give; an elder guardian gives itself one.)
bool Goals::towards_home_can_use(T& t, const Row&, void* state) {
    if (t.self.within_home(BlockPos{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)})) return false;
    StrollState& s = *static_cast<StrollState*>(state);
    // "Vec3.atBottomCenterOf(mob.getHomePosition())"
    const double home[3] = {static_cast<double>(t.self.home_position[0]) + 0.5, static_cast<double>(t.self.home_position[1]),
                            static_cast<double>(t.self.home_position[2]) + 0.5};
    return ai::default_random_pos_towards(pos_ask(t), 16, 7, home, 1.5707963705062866, s.wanted);
}

// "return !this.mob.getNavigation().isDone()": whoever steers it.
bool Goals::towards_home_can_continue(T& t, const Row&, void*) { return !t.way().nav.done(); }

// "!mob.getNavigation().isDone() && !mob.hasControllingPassenger()"
bool Goals::stroll_can_continue(T& t, const Row&, void*) { return !t.way().nav.done() && !steered(t); }

void Goals::stroll_start(T& t, const Row& row, void* state) {
    const StrollState& s = *static_cast<StrollState*>(state);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.wanted[0], s.wanted[1], s.wanted[2], 1, row.speed);
}

void Goals::stroll_stop(T& t, const Row&, void*) { ai::nav_stop(t.way().nav, t.env.pool); }

// ---------------------------------------------------------------------------- an iron golem's strolls

// MoveBackToVillageGoal (RandomStrollGoal of 10): "if (level.isVillage(mob.blockPosition())) return false" -
// isCloseToVillage(pos, 1): within a section of one - then RandomStrollGoal's. getPosition: the section about it, of
// those two or less off every way, that is nearer a village than its own ("BehaviorUtils.findSectionClosestToVillage(
// level, sectionPos, 2)"), and a place drawn towards that one's middle - unless the answer is its own section ("==
// sectionPos": none is nearer), and then no place. Where no section is near a village, it draws, and goes nowhere.
bool Goals::move_back_to_village_can_use(T& t, const Row& row, void* state) {
    StrollState& s = *static_cast<StrollState*>(state);
    const BlockPos at{floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)};
    if (t.g.is_village(at)) return false;
    return random_stroll_draws(t, s, 10, row.f[0] != 0.0f, [&] {
        const world::poi::SectionPos here = world::poi::section_of(at), best = t.g.poi_.closest_to_village(here, 2);
        if (best == here) return false;
        // "DefaultRandomPos.getPosTowards(mob, 10, 7, Vec3.atBottomCenterOf(optimalSectionPos.center()), PI / 2)"
        double towards[3];
        bottom_center(world::poi::center_of(best), towards);
        return ai::default_random_pos_towards(pos_ask(t), 10, 7, towards, 1.5707963705062866, s.wanted);
    });
}

// GolemRandomStrollInVillageGoal (RandomStrollGoal of 240, with no count of the time nobody was near). getPosition, by
// the level's draws: three times in ten a place anywhere about it ("LandRandomPos.getPos(mob, 10, 7)"); else, seven
// times in ten, towards a villager within 32 that wants a golem and else a point of interest of a village section
// about it - the other way round the other three -, and anywhere where neither gives a place.
bool Goals::golem_stroll_can_use(T& t, const Row&, void* state) {
    StrollState& s = *static_cast<StrollState*>(state);
    return random_stroll_draws(t, s, 240, false, [&] {
        Game& g = t.g;
        const ai::PosAsk ask = pos_ask(t);
        if (t.next_float() < 0.3f) return ai::land_random_pos(ask, 10, 7, s.wanted);
        // getPositionTowardsVillagerWhoWantsGolem: "level.getEntities(EntityTypes.VILLAGER, getBoundingBox().inflate(32.0),
        // this::doesVillagerWantGolem)" - one of them by a draw, where there are any.
        const auto villager = [&] {
            static constexpr unsigned short kVillagers[] = {gen::entity_type::kVillager};
            if (g.count_of_types(kVillagers) == 0) return false;
            g.entities_in(world::inflated(g.box_of(t.row), 32.0, 32.0, 32.0), g.village_rows_);
            std::erase_if(g.village_rows_, [&](u32 row) {
                return g.ents_.type[row] != gen::entity_type::kVillager || !Villagers::wants_to_spawn_golem(g, row);
            });
            if (g.village_rows_.empty()) return false;
            const u32 one = g.village_rows_[t.next_int(static_cast<u32>(g.village_rows_.size()))];
            const double towards[3] = {g.ents_.x[one], g.ents_.y[one], g.ents_.z[one]};
            return ai::land_random_pos_towards(ask, 10, 7, towards, s.wanted);
        };
        // getPositionTowardsPoi: "SectionPos.cube(SectionPos.of(mob), 2).filter(s -> level.sectionsToVillage(s) == 0)" - one of
        // them by a draw, where there are any -, and of all that is held within eight blocks of its middle one by another.
        const auto place = [&] {
            namespace poi = world::poi;
            g.poi_.villages_in(poi::section_of({floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)}), 2,
                               g.village_sections_);
            if (g.village_sections_.empty()) return false;
            const BlockPos middle = poi::center_of(g.village_sections_[t.next_int(static_cast<u32>(g.village_sections_.size()))]);
            const i64 held = g.poi_.count_in_range(poi::kAllTypes, middle, 8, poi::Occupancy::kOccupied);
            if (held == 0) return false;
            u32 left = t.next_int(static_cast<u32>(held));
            double towards[3];
            g.poi_.in_range(poi::kAllTypes, middle, 8, poi::Occupancy::kOccupied, [&](const poi::Record& r) {
                if (left-- != 0) return false;
                bottom_center(r.pos, towards);
                return true;
            });
            return ai::land_random_pos_towards(ask, 10, 7, towards, s.wanted);
        };
        const bool found = t.next_float() < 0.7f ? villager() || place() : place() || villager();
        return found || ai::land_random_pos(ask, 10, 7, s.wanted);
    });
}

// ---------------------------------------------------------------------------- LookAtPlayerGoal

// (Of Player.class - or, kOptMobs, of Mob.class, or of the row's types, a strider's Strider.class: these look through the
// entities about.)
bool Goals::look_at_player_can_use(T& t, const Row& row, void* state) {
    if (t.next_float() >= row.f[1]) return false;  // probability: DEFAULT_PROBABILITY, 0.02f, where a goal is given none
    const u32 found = whom_to_look_at(t, row);
    static_cast<LookAtState*>(state)->look_at = found == kNone ? 0 : t.g.ents_.handle(found);
    return found != kNone;
}

u32 Goals::whom_to_look_at(T& t, const Row& row) {
    // ("if (mob.getTarget() != null) lookAt = mob.getTarget()" - and then the nearest one takes its place.)
    // "getNearestPlayer(lookAtContext, mob, mob.getX(), mob.getEyeY(), mob.getZ())": forNonCombat().range(lookDistance),
    // and nobody that sits on the mob, or on who sits on it ("EntitySelector.notRiding(mob)").
    Game::Targeting how;
    how.range = static_cast<double>(row.f[0]);
    u32 found;
    if (UNLIKELY((row.opts & mobs::kOptMobs) || row.type_count != 0)) {
        // A lookAtType that is not Player.class: "getNearestEntity(getEntitiesOfClass(lookAtType,
        // getBoundingBox().inflate(lookDistance, 3.0, lookDistance), e -> true), lookAtContext, mob, getX(), getEyeY(), getZ())".
        world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        for (u32 a = 0; a < 3; ++a) area.min[a] -= a == 1 ? 3.0 : how.range, area.max[a] += a == 1 ? 3.0 : how.range;
        found = row.type_count != 0 ? t.g.nearest_of(t, {mobs::kTypes + row.types, row.type_count}, area, how, t.self.x,
                                                     t.self.eye_y(), t.self.z, [](u32) { return true; })
                                    : t.g.nearest_where(
                                          t, [](u32 type) { return entity_type::kInfo[type].mob; }, area, how, t.self.x,
                                          t.self.eye_y(), t.self.z, [](u32) { return true; });
    } else {
        found = t.g.nearest_player(t, how, t.self.x, t.self.eye_y(), t.self.z, [&](u32 player) {
            for (u32 on = player; UNLIKELY(t.g.is_passenger(on));)
                if ((on = t.g.vehicle_of(on)) == t.row || on == kNone) return on == kNone;
            return true;
        });
    }
    return found;
}

bool Goals::look_at_player_can_continue(T& t, const Row& row, void* state) {
    const LookAtState& s = *static_cast<LookAtState*>(state);
    const u32 at = t.g.ents_.resolve(s.look_at);
    if (at == kNone || !t.g.alive(at)) return false;  // "!lookAt.isAlive()"
    const double far = static_cast<double>(row.f[0] * row.f[0]);
    if (distance_sqr(t.self, t.g.ents_.x[at], t.g.ents_.y[at], t.g.ents_.z[at]) > far) return false;
    return s.look_time > 0;
}

void Goals::look_at_player_start(T& t, const Row& row, void* state) {
    // "lookTime = adjustedTickDelay(40 + mob.getRandom().nextInt(40))"
    static_cast<LookAtState*>(state)->look_time =
        ai::adjusted_tick_delay(40 + static_cast<i32>(t.next_int(40)), (row.bits & mobs::kRowEveryTick) != 0);
}

void Goals::look_at_player_stop(T&, const Row&, void* state) { static_cast<LookAtState*>(state)->look_at = 0; }

void Goals::look_at_player_tick(T& t, const Row& row, void* state) {
    LookAtState& s = *static_cast<LookAtState*>(state);
    const u32 at = t.g.ents_.resolve(s.look_at);
    if (at == kNone || !t.g.alive(at)) return;
    // "double y = onlyHorizontal ? mob.getEyeY() : lookAt.getEyeY(); getLookControl().setLookAt(lookAt.getX(), y,
    // lookAt.getZ())" - onlyHorizontal: a shulker's (the row's third float).
    const double eye = row.f[2] != 0.0f ? t.self.eye_y()
                       : at < t.g.players_.size()
                           ? t.g.eye_y(at)
                           : t.g.ents_.y[at] + static_cast<double>(t.g.size_of(at).eyes);  // (a young one's are lower)
    ai::set_look_at(t.mind, t.self, t.g.ents_.x[at], eye, t.g.ents_.z[at]);
    --s.look_time;
}

// ---------------------------------------------------------------------------- RandomLookAroundGoal

bool Goals::look_around_can_use(T& t, const Row&, void*) { return t.next_float() < 0.02f; }

bool Goals::look_around_can_continue(T&, const Row&, void* state) { return static_cast<LookAroundState*>(state)->look_time >= 0; }

void Goals::look_around_start(T& t, const Row&, void* state) {
    LookAroundState& s = *static_cast<LookAroundState*>(state);
    const double angle = 6.283185307179586 * t.next_double();
    s.rel_x = std::cos(angle);  // Math.cos, Math.sin: HotSpot's own - the last bit may be another, of a place to look at
    s.rel_z = std::sin(angle);
    s.look_time = 20 + static_cast<i32>(t.next_int(20));
}

void Goals::look_around_tick(T& t, const Row&, void* state) {
    LookAroundState& s = *static_cast<LookAroundState*>(state);
    --s.look_time;
    ai::set_look_at(t.mind, t.self, t.self.x + s.rel_x, t.self.eye_y(), t.self.z + s.rel_z);
}

// ---------------------------------------------------------------------------- ClimbOnTopOfPowderSnowGoal

// "(mob.wasInPowderSnow || mob.isInPowderSnow) && mob.is(EntityTypeTags.POWDER_SNOW_WALKABLE_MOBS)", and above it
// "aboveBlockState.is(Blocks.POWDER_SNOW) || aboveBlockState.getCollisionShape(level, above) == Shapes.empty()" (the
// bytecode's "!= Shapes.empty()" goes to the `false`): it is in it, and over its head is more of it or nothing it
// would knock it against - it jumps on until it is out of it.
bool Goals::climb_snow_can_use(T& t, const Row&, void*) {
    const phys::Body& body = t.g.movers_[t.slot].body;
    if (!(body.was_in_powder_snow || body.in_powder_snow) || !phys::living_kind(t.mind.type).snow_walker) return false;
    const i32 x = floor_i(t.self.x), y = floor_i(t.self.y) + 1, z = floor_i(t.self.z);  // "blockPosition().above()"
    const world::BlockState above = t.g.world_.block(x, y, z);
    if (world::block_of(above) == world::block_of(gen::block::kPowderSnow)) return true;
    double top;
    return !ai::collision_top(t.g.world_, x, y, z, above, top);
}

void Goals::climb_snow_tick(T& t, const Row&, void*) { ai::jump(t.mind); }  // "mob.getJumpControl().jump()"

// ---------------------------------------------------------------------------- every kind

// (A kind's functions are a constant of its name, in the file that has them; these are the first ones'. Their sizes are other
// files' in part: they are made as this file starts, ahead of the table below. One that is in a file of its own is `constinit`:
// goals.hpp.)
const GoalOps kGoalOpsFloat = {Goals::float_can_use, nullptr, nullptr, nullptr, Goals::float_tick, 0, Goals::float_made};
const GoalOps kGoalOpsPanic = {
    Goals::panic_can_use, Goals::panic_can_continue, Goals::panic_start, Goals::panic_stop, nullptr, sizeof(PanicState), nullptr};
const GoalOps kGoalOpsTempt = {Goals::tempt_can_use, nullptr, Goals::tempt_start, Goals::tempt_stop, Goals::tempt_tick,
                               sizeof(TemptState),   nullptr};
const GoalOps kGoalOpsWaterAvoidingRandomStroll = {Goals::stroll_can_use,
                                                   Goals::stroll_can_continue,
                                                   Goals::stroll_start,
                                                   Goals::stroll_stop,
                                                   nullptr,
                                                   sizeof(StrollState),
                                                   nullptr};
const GoalOps kGoalOpsLookAtPlayer = {Goals::look_at_player_can_use,
                                      Goals::look_at_player_can_continue,
                                      Goals::look_at_player_start,
                                      Goals::look_at_player_stop,
                                      Goals::look_at_player_tick,
                                      sizeof(LookAtState),
                                      nullptr};
const GoalOps kGoalOpsRandomLookAround = {Goals::look_around_can_use,
                                          Goals::look_around_can_continue,
                                          Goals::look_around_start,
                                          nullptr,
                                          Goals::look_around_tick,
                                          sizeof(LookAroundState),
                                          nullptr};
// (goals_animals.cpp: the sizes of their states are that file's)
const GoalOps kGoalOpsBreed = {Goals::breed_can_use, Goals::breed_can_continue, nullptr, Goals::breed_stop,
                               Goals::breed_tick,    Goals::kBreedState,        nullptr};
const GoalOps kGoalOpsFollowParent = {Goals::follow_parent_can_use,
                                      Goals::follow_parent_can_continue,
                                      Goals::follow_parent_start,
                                      Goals::follow_parent_stop,
                                      Goals::follow_parent_tick,
                                      Goals::kFollowParentState,
                                      nullptr};
const GoalOps kGoalOpsEatBlock = {Goals::eat_block_can_use,
                                  Goals::eat_block_can_continue,
                                  Goals::eat_block_start,
                                  Goals::eat_block_stop,
                                  Goals::eat_block_tick,
                                  Goals::kEatBlockState,
                                  nullptr};
// (goals_target.cpp: TargetGoal's canContinueToUse and stop are every one's)
const GoalOps kGoalOpsNearestAttackableTarget = {Goals::nearest_target_can_use,
                                                 Goals::target_can_continue,
                                                 Goals::nearest_target_start,
                                                 Goals::target_stop,
                                                 nullptr,
                                                 Goals::kTargetState,
                                                 nullptr};
const GoalOps kGoalOpsHurtByTarget = {Goals::hurt_by_can_use,
                                      Goals::target_can_continue,
                                      Goals::hurt_by_start,
                                      Goals::target_stop,
                                      nullptr,
                                      Goals::kTargetState,
                                      nullptr};
const GoalOps kGoalOpsSpiderTarget = {Goals::spider_target_can_use,
                                      Goals::target_can_continue,
                                      Goals::nearest_target_start,
                                      Goals::target_stop,
                                      nullptr,
                                      Goals::kTargetState,
                                      nullptr};
// (goals_attack.cpp: a MeleeAttackGoal and the three classes of it are one set of functions, which ask the row's kind)
const GoalOps kGoalOpsMeleeAttack = {Goals::melee_can_use,
                                     Goals::melee_can_continue,
                                     Goals::melee_start,
                                     Goals::melee_stop,
                                     Goals::melee_tick,
                                     Goals::kMeleeState,
                                     nullptr};
const GoalOps kGoalOpsZombieAttack = {Goals::melee_can_use,
                                      Goals::melee_can_continue,
                                      Goals::melee_start,
                                      Goals::melee_stop,
                                      Goals::melee_tick,
                                      Goals::kMeleeState,
                                      nullptr};
const GoalOps kGoalOpsSpiderAttack = {Goals::spider_attack_can_use,
                                      Goals::spider_attack_can_continue,
                                      Goals::melee_start,
                                      Goals::melee_stop,
                                      Goals::melee_tick,
                                      Goals::kMeleeState,
                                      nullptr};
const GoalOps kGoalOpsSkeletonMelee = {Goals::melee_can_use,
                                       Goals::melee_can_continue,
                                       Goals::melee_start,
                                       Goals::melee_stop,
                                       Goals::melee_tick,
                                       Goals::kMeleeState,
                                       nullptr};
const GoalOps kGoalOpsSwell = {Goals::swell_can_use, nullptr, Goals::swell_start, Goals::swell_stop, Goals::swell_tick,
                               Goals::kSwellState,   nullptr};
const GoalOps kGoalOpsAvoidEntity = {Goals::avoid_can_use,
                                     Goals::avoid_can_continue,
                                     Goals::avoid_start,
                                     Goals::avoid_stop,
                                     Goals::avoid_tick,
                                     Goals::kAvoidState,
                                     nullptr};
const GoalOps kGoalOpsLeapAtTarget = {
    Goals::leap_can_use, Goals::leap_can_continue, Goals::leap_start, nullptr, nullptr, Goals::kLeapState, nullptr};
const GoalOps kGoalOpsRangedBowAttack = {Goals::bow_can_use, Goals::bow_can_continue, Goals::bow_start, Goals::bow_stop,
                                         Goals::bow_tick,    Goals::kBowState,        nullptr};
const GoalOps kGoalOpsRestrictSun = {
    Goals::restrict_sun_can_use, nullptr, Goals::restrict_sun_start, Goals::restrict_sun_stop, nullptr, 0, nullptr};
const GoalOps kGoalOpsFleeSun = {Goals::flee_sun_can_use,
                                 Goals::flee_sun_can_continue,
                                 Goals::flee_sun_start,
                                 nullptr,
                                 nullptr,
                                 Goals::kFleeSunState,
                                 nullptr};
// (mob_enderman.cpp)
const GoalOps kGoalOpsEndermanFreezeWhenLookedAt = {
    Goals::freeze_can_use, nullptr, Goals::freeze_start, nullptr, Goals::freeze_tick, Goals::kFreezeState, nullptr};
const GoalOps kGoalOpsEndermanLeaveBlock = {Goals::leave_block_can_use, nullptr, nullptr, nullptr,
                                            Goals::leave_block_tick,    0,       nullptr};
const GoalOps kGoalOpsEndermanTakeBlock = {Goals::take_block_can_use, nullptr, nullptr, nullptr,
                                           Goals::take_block_tick,    0,       nullptr};
const GoalOps kGoalOpsEndermanLookForPlayer = {Goals::look_for_player_can_use,
                                               Goals::look_for_player_can_continue,
                                               Goals::look_for_player_start,
                                               Goals::look_for_player_stop,
                                               Goals::look_for_player_tick,
                                               Goals::kLookForPlayerState,
                                               nullptr};
const GoalOps kGoalOpsResetUniversalAngerTarget = {
    Goals::reset_anger_can_use, nullptr, Goals::reset_anger_start, nullptr, nullptr, Goals::kResetAngerState, nullptr};
// (mob_shulker.cpp)
const GoalOps kGoalOpsShulkerAttack = {
    Goals::shulker_attack_can_use, nullptr, Goals::shulker_attack_start, Goals::shulker_attack_stop, Goals::shulker_attack_tick,
    Goals::kShulkerAttackState,    nullptr};
const GoalOps kGoalOpsShulkerPeek = {Goals::shulker_peek_can_use,
                                     Goals::shulker_peek_can_continue,
                                     Goals::shulker_peek_start,
                                     Goals::shulker_peek_stop,
                                     Goals::shulker_peek_tick,
                                     Goals::kShulkerPeekState,
                                     nullptr};
const GoalOps kGoalOpsShulkerNearestAttack = {Goals::shulker_nearest_can_use,
                                              Goals::target_can_continue,
                                              Goals::nearest_target_start,
                                              Goals::target_stop,
                                              nullptr,
                                              Goals::kTargetState,
                                              nullptr};
const GoalOps kGoalOpsShulkerDefenseAttack = {Goals::shulker_defense_can_use,
                                              Goals::target_can_continue,
                                              Goals::nearest_target_start,
                                              Goals::target_stop,
                                              nullptr,
                                              Goals::kTargetState,
                                              nullptr};
// (goals_blocks.cpp)
const GoalOps kGoalOpsZombieAttackTurtleEgg = {Goals::trample_can_use,
                                               Goals::trample_can_continue,
                                               Goals::trample_start,
                                               Goals::trample_stop,
                                               Goals::trample_tick,
                                               Goals::kTrampleState,
                                               nullptr};
// (an endermite's and a silverfish's)
const GoalOps kGoalOpsClimbOnTopOfPowderSnow = {Goals::climb_snow_can_use, nullptr, nullptr, nullptr,
                                                Goals::climb_snow_tick,    0,       nullptr};
// (mob_mites.cpp: a silverfish's - its MergeWithStoneGoal stops as a RandomStrollGoal does)
const GoalOps kGoalOpsSilverfishWakeUpFriends = {Goals::wake_friends_can_use, nullptr, nullptr, nullptr,
                                                 Goals::wake_friends_tick,    0,       nullptr};
const GoalOps kGoalOpsSilverfishMergeWithStone = {Goals::merge_can_use,
                                                  Goals::merge_can_continue,
                                                  Goals::merge_start,
                                                  Goals::stroll_stop,
                                                  nullptr,
                                                  Goals::kMergeState,
                                                  nullptr};
// (mob_blaze.cpp: a blaze's)
const GoalOps kGoalOpsBlazeAttack = {
    Goals::blaze_attack_can_use, nullptr, Goals::blaze_attack_start, Goals::blaze_attack_stop, Goals::blaze_attack_tick,
    Goals::kBlazeAttackState,    nullptr};
const GoalOps kGoalOpsMoveTowardsRestriction = {Goals::towards_home_can_use,
                                                Goals::towards_home_can_continue,
                                                Goals::stroll_start,
                                                nullptr,
                                                nullptr,
                                                sizeof(StrollState),
                                                nullptr};
// (goals_attack.cpp: a snow golem's; what it throws, mob_snow_golem.cpp)
const GoalOps kGoalOpsRangedAttack = {Goals::ranged_can_use, Goals::ranged_can_continue, nullptr, Goals::ranged_stop,
                                      Goals::ranged_tick,    Goals::kRangedState,        nullptr};
// (a RandomStrollGoal is WaterAvoidingRandomStrollGoal's but for where it goes)
const GoalOps kGoalOpsRandomStroll = {Goals::random_stroll_can_use,
                                      Goals::stroll_can_continue,
                                      Goals::stroll_start,
                                      Goals::stroll_stop,
                                      nullptr,
                                      sizeof(StrollState),
                                      nullptr};
const GoalOps kGoalOpsRandomSwimming = {.can_use = Goals::random_swim_can_use,
                                        .can_continue = Goals::stroll_can_continue,
                                        .start = Goals::stroll_start,
                                        .stop = Goals::stroll_stop,
                                        .state_size = sizeof(StrollState)};
// (mob_polar_bear.cpp: a polar bear's - its MeleeAttackGoal is MeleeAttackGoal's functions, which ask the row's kind)
const GoalOps kGoalOpsPolarBearMeleeAttack = {Goals::melee_can_use,
                                              Goals::melee_can_continue,
                                              Goals::melee_start,
                                              Goals::melee_stop,
                                              Goals::melee_tick,
                                              Goals::kMeleeState,
                                              nullptr};
const GoalOps kGoalOpsPolarBearHurtByTarget = {Goals::hurt_by_can_use,
                                               Goals::target_can_continue,
                                               Goals::polar_bear_hurt_by_start,
                                               Goals::target_stop,
                                               nullptr,
                                               Goals::kTargetState,
                                               nullptr};
const GoalOps kGoalOpsPolarBearAttackPlayers = {Goals::polar_bear_attack_players_can_use,
                                                Goals::target_can_continue,
                                                Goals::nearest_target_start,
                                                Goals::target_stop,
                                                nullptr,
                                                Goals::kTargetState,
                                                nullptr};
// (an iron golem's: goals_attack.cpp, this file's strolls, mob_iron_golem.cpp)
const GoalOps kGoalOpsMoveTowardsTarget = {Goals::move_towards_can_use,
                                           Goals::move_towards_can_continue,
                                           Goals::move_towards_start,
                                           Goals::move_towards_stop,
                                           nullptr,
                                           Goals::kMoveTowardsState,
                                           nullptr};
const GoalOps kGoalOpsMoveBackToVillage = {Goals::move_back_to_village_can_use,
                                           Goals::stroll_can_continue,
                                           Goals::stroll_start,
                                           Goals::stroll_stop,
                                           nullptr,
                                           sizeof(StrollState),
                                           nullptr};
const GoalOps kGoalOpsGolemRandomStrollInVillage = {Goals::golem_stroll_can_use,
                                                    Goals::stroll_can_continue,
                                                    Goals::stroll_start,
                                                    Goals::stroll_stop,
                                                    nullptr,
                                                    sizeof(StrollState),
                                                    nullptr};
const GoalOps kGoalOpsOfferFlower = {Goals::offer_flower_can_use,
                                     Goals::offer_flower_can_continue,
                                     Goals::offer_flower_start,
                                     Goals::offer_flower_stop,
                                     Goals::offer_flower_tick,
                                     Goals::kOfferFlowerState,
                                     nullptr};
const GoalOps kGoalOpsDefendVillageTarget = {Goals::defend_village_can_use,
                                             Goals::target_can_continue,
                                             Goals::defend_village_start,
                                             Goals::target_stop,
                                             nullptr,
                                             Goals::kTargetState,
                                             nullptr};
// (goals_doors.cpp)
const GoalOps kGoalOpsBreakDoor = {Goals::break_door_can_use,
                                   Goals::break_door_can_continue,
                                   Goals::break_door_start,
                                   Goals::break_door_stop,
                                   Goals::break_door_tick,
                                   Goals::kBreakDoorState,
                                   nullptr};
// (mob_vindicator.cpp)
const GoalOps kGoalOpsVindicatorJohnnyAttack = {Goals::johnny_can_use,
                                                Goals::target_can_continue,
                                                Goals::johnny_start,
                                                Goals::target_stop,
                                                nullptr,
                                                Goals::kTargetState,
                                                nullptr};
// (goals_blocks.cpp: a strider's own MoveToBlockGoal)
const GoalOps kGoalOpsStriderGoToLava = {Goals::to_lava_can_use,
                                         Goals::to_lava_can_continue,
                                         Goals::to_lava_start,
                                         nullptr,
                                         Goals::to_lava_tick,
                                         sizeof(MoveToBlockState),
                                         nullptr};
// (AbstractHorse.MountPanicGoal.shouldPanic: "!isMobControlled() && super.shouldPanic()" - and no horse that has this goal
// is ever steered by a mob: ZombieHorse and SkeletonHorse, which are, have none.)
const GoalOps kGoalOpsMountPanic = {
    Goals::panic_can_use, Goals::panic_can_continue, Goals::panic_start, Goals::panic_stop, nullptr, sizeof(PanicState), nullptr};
// (mob_horse.cpp)
const GoalOps kGoalOpsRunAroundLikeCrazy = {Goals::run_crazy_can_use,
                                            Goals::run_crazy_can_continue,
                                            Goals::run_crazy_start,
                                            nullptr,
                                            Goals::run_crazy_tick,
                                            Goals::kRunCrazyState,
                                            nullptr};
const GoalOps kGoalOpsRandomStand = {Goals::random_stand_can_use,
                                     Goals::random_stand_can_continue,
                                     Goals::random_stand_start,
                                     nullptr,
                                     nullptr,
                                     Goals::kRandomStandState,
                                     nullptr};
const GoalOps kGoalOpsSkeletonTrap = {Goals::skeleton_trap_can_use, nullptr, nullptr, nullptr,
                                      Goals::skeleton_trap_tick,    0,       nullptr};
// (mob_llama.cpp)
const GoalOps kGoalOpsLlamaFollowCaravan = {Goals::caravan_can_use, Goals::caravan_can_continue, nullptr, Goals::caravan_stop,
                                            Goals::caravan_tick,    Goals::kCaravanState,        nullptr};
const GoalOps kGoalOpsLlamaHurtByTarget = {Goals::hurt_by_can_use,
                                           Goals::llama_hurt_by_can_continue,
                                           Goals::hurt_by_start,
                                           Goals::target_stop,
                                           nullptr,
                                           Goals::kTargetState,
                                           nullptr};
const GoalOps kGoalOpsLlamaAttackWolf = {Goals::nearest_target_can_use,
                                         Goals::target_can_continue,
                                         Goals::nearest_target_start,
                                         Goals::target_stop,
                                         nullptr,
                                         Goals::kTargetState,
                                         nullptr};
// (goals_tame.cpp)
const GoalOps kGoalOpsSitWhenOrderedTo = {
    Goals::sit_can_use, Goals::sit_can_continue, Goals::sit_start, Goals::sit_stop, nullptr, 0, nullptr};
const GoalOps kGoalOpsFollowOwner = {Goals::follow_owner_can_use,
                                     Goals::follow_owner_can_continue,
                                     Goals::follow_owner_start,
                                     Goals::follow_owner_stop,
                                     Goals::follow_owner_tick,
                                     Goals::kFollowOwnerState,
                                     nullptr};
const GoalOps kGoalOpsOwnerHurtByTarget = {Goals::owner_hurt_by_can_use,
                                           Goals::target_can_continue,
                                           Goals::owner_hurt_by_start,
                                           Goals::target_stop,
                                           nullptr,
                                           Goals::kTargetState,
                                           nullptr};
const GoalOps kGoalOpsOwnerHurtTarget = {Goals::owner_hurt_can_use,
                                         Goals::target_can_continue,
                                         Goals::owner_hurt_start,
                                         Goals::target_stop,
                                         nullptr,
                                         Goals::kTargetState,
                                         nullptr};
const GoalOps kGoalOpsNonTameRandomTarget = {Goals::non_tame_can_use,
                                             Goals::non_tame_can_continue,
                                             Goals::nearest_target_start,
                                             Goals::target_stop,
                                             nullptr,
                                             Goals::kTargetState,
                                             nullptr};
const GoalOps kGoalOpsTamableAnimalPanic = {Goals::panic_can_use,
                                            Goals::panic_can_continue,
                                            Goals::panic_start,
                                            Goals::panic_stop,
                                            Goals::tame_panic_tick,
                                            sizeof(PanicState),
                                            nullptr};
// (goals_raid.cpp)
const GoalOps kGoalOpsLongDistancePatrol = {Goals::patrol_can_use, nullptr, nullptr, nullptr, Goals::patrol_tick,
                                            Goals::kPatrolState,   nullptr};
const GoalOps kGoalOpsObtainRaidLeaderBanner = {Goals::banner_can_use,
                                                Goals::banner_can_continue,
                                                Goals::banner_start,
                                                Goals::banner_stop,
                                                Goals::banner_tick,
                                                Goals::kBannerState,
                                                nullptr};
const GoalOps kGoalOpsPathfindToRaid = {Goals::to_raid_can_use, Goals::to_raid_can_continue, nullptr, nullptr,
                                        Goals::to_raid_tick,    Goals::kToRaidState,         nullptr};
const GoalOps kGoalOpsRaiderMoveThroughVillage = {Goals::through_village_can_use,
                                                  Goals::through_village_can_continue,
                                                  Goals::through_village_start,
                                                  Goals::through_village_stop,
                                                  Goals::through_village_tick,
                                                  Goals::kThroughVillageState,
                                                  nullptr};
const GoalOps kGoalOpsRaiderCelebration = {
    Goals::celebrate_can_use, nullptr, Goals::celebrate_start, Goals::celebrate_stop, Goals::celebrate_tick, 0, nullptr};
const GoalOps kGoalOpsVindicatorBreakDoor = {Goals::vindicator_break_door_can_use,
                                             Goals::vindicator_break_door_can_continue,
                                             Goals::vindicator_break_door_start,
                                             Goals::break_door_stop,
                                             Goals::break_door_tick,
                                             Goals::kBreakDoorState,
                                             nullptr};
const GoalOps kGoalOpsRaiderOpenDoor = {Goals::raider_open_door_can_use,
                                        Goals::open_door_can_continue,
                                        Goals::open_door_start,
                                        Goals::open_door_stop,
                                        nullptr,
                                        Goals::kOpenDoorState,
                                        nullptr};
const GoalOps kGoalOpsHoldGroundAttack = {
    Goals::hold_ground_can_use, nullptr, Goals::hold_ground_start, Goals::hold_ground_stop, Goals::hold_ground_tick, 0, nullptr};
const GoalOps kGoalOpsNearestHealableRaiderTarget = {Goals::heal_raider_can_use,
                                                     Goals::target_can_continue,
                                                     Goals::heal_raider_start,
                                                     Goals::target_stop,
                                                     nullptr,
                                                     Goals::kTargetState,
                                                     nullptr};
const GoalOps kGoalOpsNearestAttackableWitchTarget = {Goals::witch_attack_can_use,
                                                      Goals::target_can_continue,
                                                      Goals::nearest_target_start,
                                                      Goals::target_stop,
                                                      nullptr,
                                                      Goals::kTargetState,
                                                      nullptr};

// By the id of the kind: the generated list has every one in its place. A row that never runs has no functions.
const GoalOps kGoalOps[mobs::kGoalKinds] = {
#define MOBS_GOAL_OPS(id) kGoalOps##id,
#define MOBS_NO_GOAL_OPS(id) GoalOps{},
    MOBS_GOALS(MOBS_GOAL_OPS, MOBS_NO_GOAL_OPS)
#undef MOBS_GOAL_OPS
#undef MOBS_NO_GOAL_OPS
};

}  // namespace server
