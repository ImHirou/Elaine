// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of an animal for being one (net.minecraft.world.entity.ai.goal, 26.3), each read from the jar:
//   BreedGoal           in love, it goes to the nearest of its kind that is too - and they have a young one
//   FollowParentGoal    a young one keeps within three blocks of a grown one of its kind
//   EatBlockGoal        now and then it eats the grass it stands in, or on (a sheep's)
// docs/conventions/mob-ai.md has the rules; what love is, and what comes of it, is server/mobs/mob_animals.cpp.
//
// Who is about is asked of the grid the living push each other by (Game::push_grid_): of two as near, the
// first it gives is taken where vanilla takes the first of its entity sections.
#include <cmath>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "world/block.hpp"

namespace server {

using namespace proto;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// The goal objects' fields.
struct BreedState {
    u64 partner;    // partner: an entity handle
    i32 love_time;  // loveTime
};
struct FollowParentState {
    u64 parent;          // parent: an entity handle
    i32 time_to_recalc;  // timeToRecalcPath
};
struct EatBlockState {
    i32 eat_tick;  // eatAnimationTick
};

constexpr u32 kNone = entity::kNone;

// Entity.distanceToSqr(entity)
ALWAYS_INLINE double distance_sqr(const ai::Self& self, double x, double y, double z) {
    const double dx = self.x - x, dy = self.y - y, dz = self.z - z;
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace

const u16 Goals::kBreedState = sizeof(BreedState);
const u16 Goals::kFollowParentState = sizeof(FollowParentState);
const u16 Goals::kEatBlockState = sizeof(EatBlockState);

// ---------------------------------------------------------------------------- BreedGoal

// canUse: "animal.isInLove()", and getFreePartner - of its kind within eight blocks of its box
// ("level.getNearbyEntities(partnerClass, PARTNER_TARGETING, animal, getBoundingBox().inflate(8.0))":
// forNonCombat().range(8.0).ignoreLineOfSight()), the nearest that it can mate with and that does not panic.
bool Goals::breed_can_use(T& t, const Row&, void* state) {
    BreedState& s = *static_cast<BreedState*>(state);
    if (LIKELY(!(t.mind.bits & ai::kInLove))) return false;
    Game& g = t.g;
    if (!g.in_love(t.row)) return false;
    world::Aabb box = g.box_of(t.row);
    for (u32 a = 0; a < 3; ++a) box.min[a] -= 8.0, box.max[a] += 8.0;
    Game::Targeting how;
    how.range = 8.0;
    how.line_of_sight = false;
    u32 found = kNone;
    double best = 1.7976931348623157E308;
    const double reach = static_cast<double>(g.push_half_width_);
    g.push_grid_.for_each(g.push_cell_of(box.min[0] - reach), g.push_cell_of(box.min[2] - reach),
                          g.push_cell_of(box.max[0] + reach), g.push_cell_of(box.max[2] + reach), [&](u32 slot) {
                              const u32 other = g.ents_.by_slot(slot);
                              // (canMate: not itself, of its class - which is its type, but of a horse's - and both in love.)
                              if (other == kNone || other == t.row || !Game::may_mate(t.mind.type, g.ents_.type[other])) return;
                              if (!world::intersects(box, g.box_of(other)) || !g.can_target(t, other, how)) return;
                              if (!g.in_love(other) || g.panicking(other)) return;
                              if (UNLIKELY(t.type.classes & mobs::kClassTamableAnimal) && !g.tame_pair(t.row, other)) return;
                              if (UNLIKELY(entity::is_horse(t.mind.type)) && !(g.can_parent(t.row) && g.can_parent(other)))
                                  return;
                              if (const auto fn = hooks_of(t.mind.type).may_mate; UNLIKELY(fn != nullptr) && !fn(g, t.row, other))
                                  return;
                              const double d = distance_sqr(t.self, g.ents_.x[other], g.ents_.y[other], g.ents_.z[other]);
                              if (d < best) best = d, found = other;
                          });
    s.partner = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

bool Goals::breed_can_continue(T& t, const Row&, void* state) {
    const BreedState& s = *static_cast<BreedState*>(state);
    Game& g = t.g;
    const u32 partner = g.ents_.resolve(s.partner);
    return partner != kNone && g.alive(partner) && g.in_love(partner) && s.love_time < 60 && !g.panicking(partner);
}

void Goals::breed_stop(T&, const Row&, void* state) {
    BreedState& s = *static_cast<BreedState*>(state);
    s.partner = 0;
    s.love_time = 0;
}

void Goals::breed_tick(T& t, const Row& row, void* state) {
    BreedState& s = *static_cast<BreedState*>(state);
    Game& g = t.g;
    const u32 partner = g.ents_.resolve(s.partner);
    if (partner == kNone) return;  // (gone since the selector last asked: it asks again before the next tick)
    const double px = g.ents_.x[partner], py = g.ents_.y[partner], pz = g.ents_.z[partner];
    // "getLookControl().setLookAt(partner, 10.0f, getMaxHeadXRot())", "getNavigation().moveTo(partner, speedModifier)"
    ai::set_look_at(t.mind, px, py + static_cast<double>(g.size_of(partner).eyes), pz, 10.0f,
                    static_cast<float>(t.self.max_head_x));
    ai::nav_move_to_entity(t.way(), t.goer(), t.env, {floor_i(px), floor_i(py), floor_i(pz)}, row.speed);
    ++s.love_time;
    if (s.love_time >= ai::adjusted_tick_delay(60, (row.bits & mobs::kRowEveryTick) != 0) &&
        distance_sqr(t.self, px, py, pz) < 9.0)
        g.breed(t, partner);  // breed: "animal.spawnChildFromBreeding(level, partner)"
}

// ---------------------------------------------------------------------------- FollowParentGoal

// canUse: a young one, and of its kind within eight blocks of its box - four up and down - the nearest that is
// grown ("distSqr > closestDistSqr: continue" - of two as near, the later), if that is three blocks off or more.
bool Goals::follow_parent_can_use(T& t, const Row&, void* state) {
    FollowParentState& s = *static_cast<FollowParentState*>(state);
    Game& g = t.g;
    // (getAge() < 0: what is not grown has something kept of it - a tick of a grown one asks no more than this.)
    const entity::Cold* cold = g.ents_.cold(t.row);
    if (LIKELY(!cold || cold->age >= 0)) return false;
    world::Aabb box = g.box_of(t.row);
    box.min[0] -= 8.0, box.min[1] -= 4.0, box.min[2] -= 8.0;
    box.max[0] += 8.0, box.max[1] += 4.0, box.max[2] += 8.0;
    u32 found = kNone;
    double best = 1.7976931348623157E308;
    const double reach = static_cast<double>(g.push_half_width_);
    g.push_grid_.for_each(g.push_cell_of(box.min[0] - reach), g.push_cell_of(box.min[2] - reach),
                          g.push_cell_of(box.max[0] + reach), g.push_cell_of(box.max[2] + reach), [&](u32 slot) {
                              const u32 other = g.ents_.by_slot(slot);
                              if (other == kNone || !Game::same_class(t.mind.type, g.ents_.type[other])) return;
                              if (const entity::Cold* c = g.ents_.cold(other); c && c->age < 0) return;  // "parent.getAge() < 0"
                              if (!world::intersects(box, g.box_of(other))) return;
                              const double d = distance_sqr(t.self, g.ents_.x[other], g.ents_.y[other], g.ents_.z[other]);
                              if (d > best) return;
                              best = d, found = other;
                          });
    if (found == kNone || best < 9.0) return false;
    s.parent = g.ents_.handle(found);
    return true;
}

bool Goals::follow_parent_can_continue(T& t, const Row&, void* state) {
    const FollowParentState& s = *static_cast<FollowParentState*>(state);
    Game& g = t.g;
    const entity::Cold* cold = g.ents_.cold(t.row);
    if (!cold || cold->age >= 0) return false;
    const u32 parent = g.ents_.resolve(s.parent);
    if (parent == kNone || !g.alive(parent)) return false;
    const double d = distance_sqr(t.self, g.ents_.x[parent], g.ents_.y[parent], g.ents_.z[parent]);
    return !(d < 9.0 || d > 256.0);
}

void Goals::follow_parent_start(T&, const Row&, void* state) { static_cast<FollowParentState*>(state)->time_to_recalc = 0; }

void Goals::follow_parent_stop(T&, const Row&, void* state) { static_cast<FollowParentState*>(state)->parent = 0; }

void Goals::follow_parent_tick(T& t, const Row& row, void* state) {
    FollowParentState& s = *static_cast<FollowParentState*>(state);
    if (--s.time_to_recalc > 0) return;
    s.time_to_recalc = ai::adjusted_tick_delay(10, (row.bits & mobs::kRowEveryTick) != 0);
    Game& g = t.g;
    const u32 parent = g.ents_.resolve(s.parent);
    if (parent == kNone) return;
    ai::nav_move_to_entity(t.way(), t.goer(), t.env,
                           {floor_i(g.ents_.x[parent]), floor_i(g.ents_.y[parent]), floor_i(g.ents_.z[parent])}, row.speed);
}

// ---------------------------------------------------------------------------- EatBlockGoal

namespace {

// IS_EDIBLE: "state.is(BlockTags.EDIBLE_FOR_SHEEP)"
ALWAYS_INLINE bool edible(world::BlockState s) {
    const u32 block = world::block_of(s);
    for (const unsigned short b : mobs::kEdibleForSheep)
        if (b == block) return true;
    return false;
}
ALWAYS_INLINE bool grass_block(world::BlockState s) { return world::block_of(s) == world::block_of(gen::block::kGrassBlock); }

}  // namespace

// canUse: one look in a thousand of a grown one - in fifty of a young one, which grows of what it eats -
// ("nextInt(adjustedTickDelay(mob.isBaby() ? 50 : 1000)) != 0": a look of the selector's is every other tick),
// where it stands in something a sheep eats, or on grass.
bool Goals::eat_block_can_use(T& t, const Row& row, void*) {
    Game& g = t.g;
    const entity::Cold* cold = g.ents_.cold(t.row);
    const bool baby = UNLIKELY(cold != nullptr) && cold->age < 0;
    if (t.next_int(static_cast<u32>(ai::adjusted_tick_delay(baby ? 50 : 1000, (row.bits & mobs::kRowEveryTick) != 0))) != 0)
        return false;
    const i32 x = floor_i(t.self.x), y = floor_i(t.self.y), z = floor_i(t.self.z);
    return edible(g.world_.block(x, y, z)) || grass_block(g.world_.block(x, y - 1, z));
}

bool Goals::eat_block_can_continue(T&, const Row&, void* state) { return static_cast<EatBlockState*>(state)->eat_tick > 0; }

void Goals::eat_block_start(T& t, const Row& row, void* state) {
    static_cast<EatBlockState*>(state)->eat_tick = ai::adjusted_tick_delay(40, (row.bits & mobs::kRowEveryTick) != 0);
    t.g.entity_event(t.row, 10);  // "level.broadcastEntityEvent(mob, 10)": its head goes down, to whoever sees it
    ai::nav_stop(t.way().nav, t.env.pool);
}

void Goals::eat_block_stop(T&, const Row&, void* state) { static_cast<EatBlockState*>(state)->eat_tick = 0; }

// tick: four ticks (two looks) before its head is up again the block is eaten - what it stands in is broken with
// nothing dropped, or the grass it stands on is dirt - and the mob has eaten (Mob.ate: a sheep's wool grows).
// Without the rule mob_griefing it has eaten, and the block is as it was.
void Goals::eat_block_tick(T& t, const Row& row, void* state) {
    EatBlockState& s = *static_cast<EatBlockState*>(state);
    s.eat_tick = std::max(0, s.eat_tick - 1);
    if (s.eat_tick != ai::adjusted_tick_delay(4, (row.bits & mobs::kRowEveryTick) != 0)) return;
    Game& g = t.g;
    const BlockPos pos{floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)};
    if (edible(g.world_.block(pos.x, pos.y, pos.z))) {
        if (g.mob_griefing_) g.break_block(pos, false);  // "level.destroyBlock(pos, false)"
    } else {
        const BlockPos below{pos.x, pos.y - 1, pos.z};
        if (!grass_block(g.world_.block(below.x, below.y, below.z))) return;
        // "levelEvent(2001, below, Block.getId(GRASS_BLOCK.defaultBlockState())); setBlock(below, DIRT.defaultBlockState(), 2)"
        if (g.mob_griefing_) {
            g.level_event(2001, below, static_cast<i32>(gen::block::kGrassBlock));
            g.set_block(below, static_cast<world::BlockState>(gen::block::kDirt), Game::kUpdateClients);
        }
    }
    // (What a block that changes sets off is no entity's: the row is the mob's still - asked again all the same.)
    if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
    g.mob_ate(t.row);
}

}  // namespace server
