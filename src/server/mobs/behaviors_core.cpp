// SPDX-License-Identifier: GPL-3.0-or-later
// The behaviours of a Brain that move and turn its mob, and what an animal does for being one
// (net.minecraft.world.entity.ai.behavior, 26.3), each read from the jar:
//   Swim                           it keeps itself up in water and in lava
//   LookAtTargetSink               it looks at what its LOOK_TARGET says
//   MoveToTargetSink               it walks to what its WALK_TARGET says - the one behaviour that asks for a path
//   CountDownCooldownTicks         a memory that is a count goes down by one a tick
//   SetEntityLookTargetSometimes   now and then it looks at somebody it sees
//   RandomLookAround               ...or just about
//   RandomStroll                   it walks somewhere, on land
//   SetWalkTargetFromLookTarget    ...or to what it looks at
//   AnimalPanic                    hurt by what makes it panic, it runs - to water, if it burns
//   AnimalMakeLove                 in love, it goes to another of its kind that is, and they have a young one
//   FollowTemptation               it follows a player who holds what it likes
//   BabyFollowAdult                a young one keeps near a grown one
//   SetEntityLookTarget            it looks at somebody it sees, whenever it is asked
// and the table of every kind (kBehaviorOps). docs/conventions/mob-ai.md has the rules: a draw is made in the
// form vanilla makes it and as often, and where in a function it is made is vanilla's place. (Vanilla draws some
// from the level's generator and some from the mob's; here both are the game's.)
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "ai/control.hpp"
#include "phys/mth.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;

namespace {

constexpr u32 kNone = entity::kNone;

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// Entity.distanceToSqr(entity)
ALWAYS_INLINE double distance_sqr(const Game::MobTick& t, const entity::Store& ents, u32 row) {
    const double dx = t.self.x - ents.x[row], dy = t.self.y - ents.y[row], dz = t.self.z - ents.z[row];
    return dx * dx + dy * dy + dz * dz;
}

// A path MoveToTargetSink.path is, of which nothing is known but that it is another than the navigation's.
ai::Path* const kOtherPath = reinterpret_cast<ai::Path*>(static_cast<uintptr_t>(1));

}  // namespace

// ---------------------------------------------------------------------------- Swim

// "body.isInFluidDeeperThan(body.getFluidJumpThreshold(), fluid) || body.isInLava()" - canStillUse is the same.
bool Behaviors::swim_can_start(T& t, const Row&, void*) {
    const phys::Body& body = t.g.movers_[t.slot].body;
    return body.water_height > phys::fluid_jump_threshold(t.self.eye_height) || t.self.in_lava;
}

void Behaviors::swim_tick(T& t, const Row& row, void*) {
    if (t.next_float() < row.f[0]) ai::jump(t.mind);
}

// ---------------------------------------------------------------------------- LookAtTargetSink

bool Behaviors::look_sink_can_still_use(T& t, const Row&, void*) {
    ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryLookTarget);
    return m && visible_by(t, m->v.tracker);
}

void Behaviors::look_sink_tick(T& t, const Row&, void*) {
    ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryLookTarget);
    if (!m) return;
    double at[3];
    current_position(t.g, m->v.tracker, at);
    ai::set_look_at(t.mind, t.self, at[0], at[1], at[2]);  // "getLookControl().setLookAt(target.currentPosition())"
}

void Behaviors::look_sink_stop(T& t, const Row&, void*) { ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLookTarget); }

// ---------------------------------------------------------------------------- MoveToTargetSink

namespace {

// reachedTarget: "walkTarget.getTarget().currentBlockPosition().distManhattan(body.blockPosition()) <= getCloseEnoughDist()"
bool reached_target(Game::MobTick& t, ai::WalkTarget& walk) {
    const BlockPos at = Behaviors::current_block(t.g, walk.target);
    const i32 far = std::abs(at.x - floor_i(t.self.x)) + std::abs(at.y - floor_i(t.self.y)) + std::abs(at.z - floor_i(t.self.z));
    return far <= walk.close_enough;
}

// tryComputePath: a path to the target - one that does not reach it is taken too, and since when it cannot be
// reached is remembered - or, with no path at all, to a place some ten blocks towards it. True: `s.path` is a
// path to start on (the navigation's own, or one that is this behaviour's until it is started on).
bool try_compute_path(Game::MobTick& t, MoveToTargetState& s, ai::WalkTarget& walk) {
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const BlockPos target = Behaviors::current_block(t.g, walk.target);
    ai::Path* path = ai::nav_create_path(t.way(), t.goer(), t.env, target, 0);
    s.speed = walk.speed;
    if (reached_target(t, walk)) {
        ai::erase_memory(b, d, mobs::kMemoryCantReachWalkTargetSince);
        // (The path is nobody's: here it is given back, and the field says only that there was one.)
        if (path && path != t.way().nav.path) t.env.pool.drop(path), path = kOtherPath;
        s.path = path;
        return false;
    }
    if (path && path->reached)
        ai::erase_memory(b, d, mobs::kMemoryCantReachWalkTargetSince);
    else if (!ai::has_memory(b, d, mobs::kMemoryCantReachWalkTargetSince))
        ai::set_time(b, d, mobs::kMemoryCantReachWalkTargetSince, t.env.game_time);
    if (path) {
        s.path = path;
        return true;
    }
    // "DefaultRandomPos.getPosTowards(body, 10, 7, Vec3.atBottomCenterOf(targetPos), (float) Math.PI / 2)"
    const double towards[3] = {static_cast<double>(target.x) + 0.5, static_cast<double>(target.y),
                               static_cast<double>(target.z) + 0.5};
    double step[3];
    s.path = nullptr;
    if (!ai::default_random_pos_towards(Goals::pos_ask(t), 10, 7, towards, 1.5707963705062866, step)) return false;
    s.path = ai::nav_create_path(t.way(), t.goer(), t.env, {floor_i(step[0]), floor_i(step[1]), floor_i(step[2])}, 0);
    return s.path != nullptr;
}

}  // namespace

// checkExtraStartConditions: not while it waits to try again; where it is there already, or there is no way at
// all, the walk target is forgotten.
bool Behaviors::move_sink_can_start(T& t, const Row&, void* state) {
    MoveToTargetState& s = *static_cast<MoveToTargetState*>(state);
    if (s.cooldown > 0) {
        --s.cooldown;
        return false;
    }
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryWalkTarget);
    if (!m) return false;
    ai::WalkTarget& walk = m->v.walk;
    const bool reached = reached_target(t, walk);
    if (!reached && try_compute_path(t, s, walk)) {
        s.last = current_block(t.g, walk.target), s.has_last = true;
        return true;
    }
    ai::erase_memory(b, d, mobs::kMemoryWalkTarget);
    if (reached) ai::erase_memory(b, d, mobs::kMemoryCantReachWalkTargetSince);
    return false;
}

// "body.getBrain().setMemory(MemoryModuleType.PATH, path); body.getNavigation().moveTo(path, speedModifier)".
// (The memory of a path is how many nodes it has: what an operator is told of it.)
void Behaviors::move_sink_start(T& t, const Row&, void* state) {
    MoveToTargetState& s = *static_cast<MoveToTargetState*>(state);
    ai::set_number(*t.brain, *t.def, mobs::kMemoryPath, static_cast<i32>(s.path->count));
    ai::nav_move_to(t.way(), t.goer(), t.env, s.path, static_cast<double>(s.speed));
    s.path = t.way().nav.path;  // (one of the nodes it had is not taken: the navigation keeps its own)
}

bool Behaviors::move_sink_can_still_use(T& t, const Row&, void* state) {
    const MoveToTargetState& s = *static_cast<MoveToTargetState*>(state);
    if (!s.path || !s.has_last) return false;
    ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    if (!m || t.way().nav.done()) return false;
    // isWalkTargetSpectator: "target instanceof EntityTracker && entityTracker.getEntity().isSpectator()"
    const u32 walked_to = m->v.walk.target.entity ? t.g.ents_.resolve(m->v.walk.target.entity) : kNone;
    if (walked_to != kNone && walked_to < t.g.players_.size() && t.g.players_[walked_to].spectator()) return false;
    return !reached_target(t, m->v.walk);
}

// tick: the path the navigation has now is the one remembered; and a target that moved more than two blocks is
// asked a path to again.
void Behaviors::move_sink_tick(T& t, const Row& row, void* state) {
    MoveToTargetState& s = *static_cast<MoveToTargetState*>(state);
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    ai::Path* now = t.way().nav.path;
    const ai::Memory* kept = ai::memory_of(b, d, mobs::kMemoryPath);
    if (s.path != now || (now && kept && kept->v.number != static_cast<i32>(now->count))) {
        s.path = now;
        if (now)
            ai::set_number(b, d, mobs::kMemoryPath, static_cast<i32>(now->count));
        else
            ai::erase_memory(b, d, mobs::kMemoryPath);
    }
    if (!now || !s.has_last) return;
    ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryWalkTarget);
    if (!m) return;
    const BlockPos at = current_block(t.g, m->v.walk.target);
    const double dx = static_cast<double>(at.x - s.last.x), dy = static_cast<double>(at.y - s.last.y),
                 dz = static_cast<double>(at.z - s.last.z);
    if (dx * dx + dy * dy + dz * dz > 4.0 && try_compute_path(t, s, m->v.walk)) {
        s.last = current_block(t.g, m->v.walk.target);
        move_sink_start(t, row, state);
    }
}

// stop: one that is stuck short of its target waits up to two seconds before it tries again.
void Behaviors::move_sink_stop(T& t, const Row&, void* state) {
    MoveToTargetState& s = *static_cast<MoveToTargetState*>(state);
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    if (ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryWalkTarget); m && !reached_target(t, m->v.walk) && t.way().nav.stuck)
        s.cooldown = static_cast<i32>(t.next_int(40));
    ai::nav_stop(t.way().nav, t.env.pool);
    ai::erase_memory(b, d, mobs::kMemoryWalkTarget);
    ai::erase_memory(b, d, mobs::kMemoryPath);
    s.path = nullptr;
}

// ---------------------------------------------------------------------------- CountDownCooldownTicks

bool Behaviors::cooldown_can_still_use(T& t, const Row& row, void*) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, row.memory);
    return m && m->v.number > 0;
}

void Behaviors::cooldown_tick(T& t, const Row& row, void*) {
    if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, row.memory))
        ai::set_number(*t.brain, *t.def, row.memory, m->v.number - 1);
}

void Behaviors::cooldown_stop(T& t, const Row& row, void*) { ai::erase_memory(*t.brain, *t.def, row.memory); }

// ---------------------------------------------------------------------------- SetEntityLookTargetSometimes

// Its trigger: the nearest it sees of the type it looks at, within its distance - and then its Ticker, which is
// asked only while there is such a one: the tick it finds itself at nought it draws its interval and says no,
// and it says yes when it comes down to nought ("return --ticksUntilNextStart == 0").
bool Behaviors::look_sometimes_trigger(T& t, const Row& row, void* state) {
    LookSometimesState& s = *static_cast<LookSometimesState*>(state);
    Game& g = t.g;
    const double far = static_cast<double>(row.f[0] * row.f[0]);  // "maxDistSqr = maxDist * maxDist", a float
    const u32 target = visible_closest(t, [&](u32 who) {
        return (row.type == mobs::kAnyType || g.ents_.type[who] == row.type) && distance_sqr(t, g.ents_, who) <= far;
    });
    if (target == kNone) return false;
    if (s.until == 0) {
        s.until = row.n[0] + static_cast<i32>(t.next_int(static_cast<u32>(row.n[1] - row.n[0] + 1))) - 1;  // UniformInt.sample
        return false;
    }
    if (--s.until != 0) return false;
    set_look_target(t, entity_tracker(g, target, true));
    return true;
}

// ---------------------------------------------------------------------------- RandomLookAround

// start - and that is all of it: canStillUse is Behavior's own, and says no. It looks a block along a direction
// drawn about the way its body faces, and does not look about again for the interval it draws.
void Behaviors::look_around_start(T& t, const Row& row, void*) {
    const float max_yaw = row.f[0], min_pitch = row.f[1], pitch_range = row.f[2] - row.f[1];
    const float pitch = ai::clamp_f(t.next_float() * pitch_range + min_pitch, -90.0f, 90.0f);
    const float rotation = ai::wrap_degrees(t.self.yaw + 2.0f * t.next_float() * max_yaw - max_yaw);
    double look[3];
    phys::direction_from_rotation(pitch, rotation, look);
    // "new BlockPosTracker(body.getEyePosition().add(newLookVec))"
    const double at[3] = {t.self.x + look[0], t.self.eye_y() + look[1], t.self.z + look[2]};
    set_look_target(t, place_tracker(at));
    ai::set_number(*t.brain, *t.def, mobs::kMemoryGazeCooldownTicks,
                   row.n[0] + static_cast<i32>(t.next_int(static_cast<u32>(row.n[1] - row.n[0] + 1))));
}

// ---------------------------------------------------------------------------- RandomStroll, SetWalkTargetFromLookTarget

// RandomStroll.stroll(speedModifier): "LandRandomPos.getPos(body, 10, 7)" - of stroll(speedModifier, maxHorizontalDistance,
// maxVerticalDistance) those two, which are the row's (n) -: with no place found it has triggered all the same
// ("walkTarget.setOrErase(...)", of a memory that had no value).
bool Behaviors::stroll_trigger(T& t, const Row& row, void*) {
    const i32 across = row.n[0] ? row.n[0] : 10, up = row.n[1] ? row.n[1] : 7;
    double pos[3];
    if (ai::land_random_pos(Goals::pos_ask(t), across, up, pos))  // "new WalkTarget(pos, speedModifier, 0)": the block it is in
        set_walk_target(t, block_tracker({floor_i(pos[0]), floor_i(pos[1]), floor_i(pos[2])}), row.f[0], 0);
    return true;
}

// "walkTarget.set(new WalkTarget(lookTarget, speedModifier, closeEnoughDistance))"
bool Behaviors::walk_to_look_trigger(T& t, const Row& row, void*) {
    const ai::Memory* look = ai::memory_of(*t.brain, *t.def, mobs::kMemoryLookTarget);
    if (!look) return false;
    set_walk_target(t, look->v.tracker, row.f[0], row.n[0]);
    return true;
}

// ---------------------------------------------------------------------------- AnimalPanic

// checkExtraStartConditions: what hurt it (HURT_BY: its sensor's, of the last forty ticks) is of the damage types
// its class panics of - an armadillo's: the environment's alone - or it panics already.
bool Behaviors::panic_can_start(T& t, const Row& row, void*) {
    const ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const u64 causes = row.kind == mobs::kBehaviorArmadilloPanic ? dmg::kTagPanicEnvironmentalCauses : dmg::kTagPanicCauses;
    if (const ai::Memory* hurt = ai::memory_of(b, d, mobs::kMemoryHurtBy); hurt && (dmg::kTypes[hurt->v.hurt.type].tags & causes))
        return true;
    return ai::has_memory(b, d, mobs::kMemoryIsPanicking);
}

void Behaviors::panic_start(T& t, const Row&, void*) {
    ai::set_flag(*t.brain, *t.def, mobs::kMemoryIsPanicking, true);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    ai::nav_stop(t.way().nav, t.env.pool);
}

bool Behaviors::panic_can_still_use(T&, const Row&, void*) { return true; }

// tick: with no path, a place to run to - getPanicPos: water, if it burns and there is some near (lookForWater);
// else "LandRandomPos.getPos(mob, 5, 4)".
void Behaviors::panic_tick(T& t, const Row& row, void*) {
    if (!t.way().nav.done()) return;
    const phys::Body& body = t.g.movers_[t.slot].body;
    if (body.fire_ticks > 0 && !body.fire_immune) {  // isOnFire
        const bool wide = static_cast<i32>(std::ceil(t.self.width)) == 2;
        if (BlockPos water; Goals::look_for_water(t, wide, water))  // "map(Vec3::atBottomCenterOf)": the block again
            return set_walk_target(t, block_tracker(water), row.f[0], 0);
    }
    double pos[3];
    if (ai::land_random_pos(Goals::pos_ask(t), 5, 4, pos))
        set_walk_target(t, block_tracker({floor_i(pos[0]), floor_i(pos[1]), floor_i(pos[2])}), row.f[0], 0);
}

void Behaviors::panic_stop(T& t, const Row&, void*) { ai::erase_memory(*t.brain, *t.def, mobs::kMemoryIsPanicking); }

// ---------------------------------------------------------------------------- AnimalMakeLove

// Animal.canMate(partner): another of its class, both in love - and of a camel both fit to be parents (Camel.canMate,
// AbstractHorse.canParent): neither may have lost any of its health.
bool Behaviors::can_mate(T& t, u32 partner) {
    if (UNLIKELY(t.type.classes & mobs::kClassAbstractHorse) && !(t.g.can_parent(t.row) && t.g.can_parent(partner))) return false;
    // (Sniffer.canMate, before it: both of them idle, happy or scenting.)
    if (UNLIKELY(t.type.classes & mobs::kClassSniffer) &&
        (t.g.ents_.state(t.row) > entity::sniffer::kScenting || t.g.ents_.state(partner) > entity::sniffer::kScenting))
        return false;
    return partner != t.row && t.g.ents_.type[partner] == t.mind.type && t.g.in_love(t.row) && t.g.in_love(partner);
}
// findValidBreedPartner: the nearest it sees of the partner's type that it can mate with and that does not panic.
u32 Behaviors::breed_partner(T& t, const Row& row) {
    return visible_closest(t,
                           [&](u32 who) { return t.g.ents_.type[who] == row.type && can_mate(t, who) && !t.g.panicking(who); });
}
// BehaviorUtils.lockGazeAndWalkToEachOther(body, partner, speedModifier, closeEnoughDistance): each looks at the
// other's eyes, and walks to it.
void Behaviors::lock_gaze_and_walk(T& t, u32 partner, float speed, i32 close_enough) {
    const ai::Tracker to_partner = entity_tracker(t.g, partner, true), to_me = entity_tracker(t.g, t.row, true);
    set_look_target(t, to_partner);
    set_walk_target(t, to_partner, speed, close_enough);
    ai::Brain* theirs;
    const ai::BrainDef* def;
    if (!brain_at(t.g, partner, theirs, def)) return;
    if (ai::Memory* m = ai::set_memory(*theirs, *def, mobs::kMemoryLookTarget)) m->v.tracker = to_me;
    if (ai::Memory* m = ai::set_memory(*theirs, *def, mobs::kMemoryWalkTarget)) m->v.walk = {to_me, speed, close_enough};
}

bool Behaviors::make_love_can_start(T& t, const Row& row, void*) {
    if (LIKELY(!(t.mind.bits & ai::kInLove))) return false;
    return t.g.in_love(t.row) && breed_partner(t, row) != kNone;
}

void Behaviors::make_love_start(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const u32 partner = breed_partner(t, row);
    if (partner == kNone) return;
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryBreedTarget, g.ents_.handle(partner));
    ai::Brain* theirs;
    const ai::BrainDef* def;
    if (brain_at(g, partner, theirs, def)) ai::set_entity(*theirs, *def, mobs::kMemoryBreedTarget, g.ents_.handle(t.row));
    lock_gaze_and_walk(t, partner, row.f[0], row.n[0]);
    // "spawnChildAtTime = timestamp + 60 + body.getRandom().nextInt(50)"
    static_cast<MakeLoveState*>(state)->spawn_at = t.env.game_time + 60 + static_cast<i32>(t.next_int(50));
}

bool Behaviors::make_love_can_still_use(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryBreedTarget);
    const u32 partner = m ? g.ents_.resolve(m->v.entity) : kNone;
    if (partner == kNone || g.ents_.type[partner] != row.type) return false;  // hasBreedTargetOfRightType
    return g.health(partner) > 0.0f && can_mate(t, partner) && visible_contains(t, partner) &&
           t.env.game_time <= static_cast<const MakeLoveState*>(state)->spawn_at && !g.panicking(t.row) && !g.panicking(partner);
}

// tick: they go on towards each other, and within three blocks of each other, once their time has come, there
// is a young one (Animal.spawnChildFromBreeding) and neither is after the other any more.
void Behaviors::make_love_tick(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryBreedTarget);
    const u64 handle = m ? m->v.entity : 0;
    u32 partner = g.ents_.resolve(handle);
    if (partner == kNone) return;
    lock_gaze_and_walk(t, partner, row.f[0], row.n[0]);
    if (!(distance_sqr(t, g.ents_, partner) < 9.0)) return;  // "body.closerThan(partner, 3.0)"
    if (t.env.game_time < static_cast<const MakeLoveState*>(state)->spawn_at) return;
    g.breed(t, partner);
    if (t.row == kNone) return;
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget);
    ai::Brain* theirs;
    const ai::BrainDef* def;
    if ((partner = g.ents_.resolve(handle)) != kNone && brain_at(g, partner, theirs, def))
        ai::erase_memory(*theirs, *def, mobs::kMemoryBreedTarget);
}

void Behaviors::make_love_stop(T& t, const Row&, void* state) {
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLookTarget);
    static_cast<MakeLoveState*>(state)->spawn_at = 0;
}

// ---------------------------------------------------------------------------- FollowTemptation

bool Behaviors::tempt_can_still_use(T& t, const Row&, void*) {
    const ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    return ai::has_memory(b, d, mobs::kMemoryTemptingPlayer) && !ai::has_memory(b, d, mobs::kMemoryBreedTarget) &&
           !ai::has_memory(b, d, mobs::kMemoryIsPanicking);
}

// tick: it looks the player in the eyes, and walks to within its distance of them (its class's: a young one comes nearer).
void Behaviors::tempt_tick(T& t, const Row& row, void*) {
    Game& g = t.g;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryTemptingPlayer);
    const u32 player = m ? g.ents_.resolve(m->v.entity) : kNone;
    if (player == kNone) return;  // (gone since its sensor looked: that forgets them with its next turn)
    set_look_target(t, entity_tracker(g, player, true));
    const double close_enough = static_cast<double>(is_baby(g, t.row) ? row.f[1] : row.f[2]);
    if (distance_sqr(t, g.ents_, player) < close_enough * close_enough)
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    else  // "new WalkTarget(new EntityTracker(player, lookInTheEyes, lookInTheEyes), getSpeedModifier(body), 2)"
        set_walk_target(t, entity_tracker(g, player, false, false), row.f[0], 2);
}

// stop: it is not tempted again for a hundred ticks (TEMPTATION_COOLDOWN).
void Behaviors::tempt_stop(T& t, const Row&, void*) {
    ai::set_number(*t.brain, *t.def, mobs::kMemoryTemptationCooldownTicks, 100);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLookTarget);
}

// ---------------------------------------------------------------------------- BabyFollowAdult

// Its trigger: a young one further than the near end of its range from the grown one it sees - and no further
// than a block beyond the far end - walks to within a block of the near end, and looks at it.
bool Behaviors::follow_adult_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    if (!is_baby(g, t.row)) return false;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleAdult);
    const u32 adult = m ? g.ents_.resolve(m->v.entity) : kNone;
    if (adult == kNone) return false;
    const double distance = distance_sqr(t, g.ents_, adult);
    const double far = static_cast<double>(row.n[1] + 1), near = static_cast<double>(row.n[0]);
    if (!(distance < far * far) || distance < near * near) return false;
    set_walk_target(t, entity_tracker(g, adult, false, false), row.f[0], row.n[0] - 1);
    set_look_target(t, entity_tracker(g, adult, true, false));
    return true;
}

// ---------------------------------------------------------------------------- SetEntityLookTarget

namespace {

// The Predicate<LivingEntity> of a SetEntityLookTarget: a class's own is a word of gen_brains.LOOKS and a case here.
bool looked_at(const Game& g, const mobs::BehaviorRow& row, u32 who) {
    switch (row.n[0]) {
        // "category.equals(mob.getType().getCategory())"
        case mobs::kLookCategory: return gen::spawning::kTypes[Behaviors::type_of(g, who)].category == row.n[1];
        default: return true;
    }
}

}  // namespace

// SetEntityLookTarget.create(type, maxDist), its trigger: the nearest it sees of the type - or of the MobCategory, or that its
// class's predicate takes (gen::mobs::kLook*) - and no further than that - "new EntityTracker(mob, true)". Whoever sits on it is
// not looked at ("&& !body.hasPassenger(mob)").
bool Behaviors::look_at_entity_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    const double far = static_cast<double>(row.f[0] * row.f[0]);  // "maxDistSqr = maxDist * maxDist", a float
    const u32 target = visible_closest(t, [&](u32 who) {
        return (row.type == mobs::kAnyType || g.ents_.type[who] == row.type) && looked_at(g, row, who) &&
               distance_sqr(t, g.ents_, who) <= far && !(g.is_passenger(who) && g.vehicle_of(who) == t.row);
    });
    if (target == kNone) return false;
    set_look_target(t, entity_tracker(g, target, true));
    return true;
}

// ---------------------------------------------------------------------------- every kind

const BehaviorOps kBehaviorOps[mobs::kBehaviorKinds] = {
    /* kBehaviorSwim */ {Behaviors::swim_can_start, nullptr, Behaviors::swim_can_start, Behaviors::swim_tick, nullptr, 0},
    /* kBehaviorLookAtTargetSink */
    {nullptr, nullptr, Behaviors::look_sink_can_still_use, Behaviors::look_sink_tick, Behaviors::look_sink_stop, 0},
    /* kBehaviorMoveToTargetSink */
    {Behaviors::move_sink_can_start, Behaviors::move_sink_start, Behaviors::move_sink_can_still_use, Behaviors::move_sink_tick,
     Behaviors::move_sink_stop, sizeof(MoveToTargetState)},
    /* kBehaviorCountDownCooldownTicks */
    {nullptr, nullptr, Behaviors::cooldown_can_still_use, Behaviors::cooldown_tick, Behaviors::cooldown_stop, 0},
    /* kBehaviorSetEntityLookTargetSometimes */
    {Behaviors::look_sometimes_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(LookSometimesState)},
    /* kBehaviorRandomLookAround */ {nullptr, Behaviors::look_around_start, nullptr, nullptr, nullptr, 0},
    /* kBehaviorRandomStroll */ {Behaviors::stroll_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorSetWalkTargetFromLookTarget */ {Behaviors::walk_to_look_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    // (DoNothing and a gate are the engine's own: ai/brain.hpp)
    /* kBehaviorDoNothing */ {},
    /* kBehaviorRunOne */ {},
    /* kBehaviorAnimalPanic */
    {Behaviors::panic_can_start, Behaviors::panic_start, Behaviors::panic_can_still_use, Behaviors::panic_tick,
     Behaviors::panic_stop, 0},
    /* kBehaviorAnimalMakeLove */
    {Behaviors::make_love_can_start, Behaviors::make_love_start, Behaviors::make_love_can_still_use, Behaviors::make_love_tick,
     Behaviors::make_love_stop, sizeof(MakeLoveState)},
    /* kBehaviorFollowTemptation */
    {nullptr, nullptr, Behaviors::tempt_can_still_use, Behaviors::tempt_tick, Behaviors::tempt_stop, 0},
    /* kBehaviorBabyFollowAdult */ {Behaviors::follow_adult_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    // (behaviors_fight.cpp)
    /* kBehaviorStartAttacking */ {Behaviors::start_attacking_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorSetWalkTargetFromAttackTargetIfTargetOutOfReach */
    {Behaviors::walk_to_attack_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorMeleeAttack */ {Behaviors::melee_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorStopAttackingIfTargetInvalid */ {Behaviors::stop_attacking_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    // (mob_armadillo.cpp: ArmadilloAi's inner classes - an AnimalPanic that rolls out first, a MoveToTargetSink that
    // does not start while it hides)
    /* kBehaviorArmadilloPanic */
    {Behaviors::panic_can_start, Behaviors::armadillo_panic_start, Behaviors::panic_can_still_use, Behaviors::panic_tick,
     Behaviors::panic_stop, 0},
    /* kBehaviorArmadilloMoveToTargetSink */
    {Behaviors::armadillo_move_can_start, Behaviors::move_sink_start, Behaviors::move_sink_can_still_use,
     Behaviors::move_sink_tick, Behaviors::move_sink_stop, sizeof(MoveToTargetState)},
    /* kBehaviorArmadilloBallUp */
    {Behaviors::ball_up_can_start, Behaviors::ball_up_start, Behaviors::ball_up_can_still_use, Behaviors::ball_up_tick,
     Behaviors::ball_up_stop, sizeof(BallUpState)},
    /* kBehaviorArmadilloRollOut */ {Behaviors::roll_out_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorCamelPanic */
    {Behaviors::panic_can_start, Behaviors::camel_panic_start, Behaviors::panic_can_still_use, Behaviors::panic_tick,
     Behaviors::panic_stop, 0},
    /* kBehaviorRandomSitting */
    {Behaviors::random_sitting_can_start, Behaviors::random_sitting_start, nullptr, nullptr, nullptr, 0},
    // (behaviors_away.cpp)
    /* kBehaviorBecomePassiveIfMemoryPresent */ {Behaviors::become_passive_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorSetWalkTargetAwayFrom */ {Behaviors::walk_away_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorEraseMemoryIf */ {Behaviors::erase_memory_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorSetEntityLookTarget */ {Behaviors::look_at_entity_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    // (mob_sniffer.cpp: SnifferAi's inner classes - an AnimalPanic, an AnimalMakeLove and a FollowTemptation that end its
    // sniffing as they start, and what it does all day)
    /* kBehaviorSnifferPanic */
    {Behaviors::panic_can_start, Behaviors::sniffer_panic_start, Behaviors::panic_can_still_use, Behaviors::panic_tick,
     Behaviors::panic_stop, 0},
    /* kBehaviorSnifferMakeLove */
    {Behaviors::make_love_can_start, Behaviors::sniffer_love_start, Behaviors::make_love_can_still_use, Behaviors::make_love_tick,
     Behaviors::make_love_stop, sizeof(MakeLoveState)},
    /* kBehaviorSnifferFollowTemptation */
    {nullptr, Behaviors::sniffer_tempt_start, Behaviors::tempt_can_still_use, Behaviors::tempt_tick, Behaviors::tempt_stop, 0},
    /* kBehaviorSnifferDigging */
    {Behaviors::digging_can_start, Behaviors::digging_start, Behaviors::digging_can_still_use, nullptr, Behaviors::digging_stop,
     0},
    /* kBehaviorSnifferFinishedDigging */
    {nullptr, Behaviors::rising_start, Behaviors::rising_can_still_use, nullptr, Behaviors::rising_stop, 0},
    /* kBehaviorSnifferFeelingHappy */
    {nullptr, Behaviors::happy_start, Behaviors::sniffer_goes_on, nullptr, Behaviors::happy_stop, 0},
    /* kBehaviorSnifferScenting */
    {Behaviors::scenting_can_start, Behaviors::scenting_start, Behaviors::sniffer_goes_on, nullptr, Behaviors::scenting_stop, 0},
    /* kBehaviorSnifferSearching */
    {Behaviors::searching_can_start, Behaviors::searching_start, Behaviors::searching_can_still_use, nullptr,
     Behaviors::searching_stop, 0},
    /* kBehaviorSnifferSniffing */
    {Behaviors::sniffing_can_start, Behaviors::sniffing_start, Behaviors::sniffing_can_still_use, nullptr,
     Behaviors::sniffing_stop, 0},
    // (behaviors_jump.cpp)
    /* kBehaviorLongJumpMidJump */
    {nullptr, Behaviors::mid_jump_start, Behaviors::mid_jump_can_still_use, nullptr, Behaviors::mid_jump_stop, 0},
    /* kBehaviorLongJumpToRandomPos */
    {Behaviors::long_jump_can_start, Behaviors::long_jump_start, Behaviors::long_jump_can_still_use, Behaviors::long_jump_tick,
     nullptr, sizeof(LongJumpState)},
    // (mob_goat.cpp)
    /* kBehaviorRamTarget */
    {Behaviors::ram_can_still_use, Behaviors::ram_start, Behaviors::ram_can_still_use, Behaviors::ram_tick, nullptr,
     sizeof(RamState)},
    /* kBehaviorPrepareRamNearestTarget */
    {nullptr, Behaviors::prepare_ram_start, Behaviors::prepare_ram_can_still_use, Behaviors::prepare_ram_tick,
     Behaviors::prepare_ram_stop, sizeof(PrepareRamState)},
    // (behaviors_water.cpp, and a frog's own: mob_frog.cpp)
    /* kBehaviorGateBehavior */ {},
    /* kBehaviorTriggerIf */ {Behaviors::trigger_if, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorRandomSwim */ {Behaviors::random_swim_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorTryFindLand */ {Behaviors::find_land_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(FindLandState)},
    /* kBehaviorTryFindLandNearLiquid */
    {Behaviors::find_land_near_liquid_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(FindLandState)},
    /* kBehaviorTryLaySpawnOnFluidNearLand */ {Behaviors::lay_spawn_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorCroak */
    {Behaviors::croak_can_start, Behaviors::croak_start, Behaviors::croak_can_still_use, Behaviors::croak_tick,
     Behaviors::croak_stop, sizeof(CroakState)},
    /* kBehaviorShootTongue */
    {Behaviors::tongue_can_start, Behaviors::tongue_start, Behaviors::tongue_can_still_use, Behaviors::tongue_tick,
     Behaviors::tongue_stop, sizeof(ShootTongueState)},
    /* kBehaviorLongJumpToPreferredBlock */
    {Behaviors::long_jump_can_start, Behaviors::preferred_jump_start, Behaviors::long_jump_can_still_use,
     Behaviors::preferred_jump_tick, nullptr, sizeof(PreferredJumpState)},
    /* kBehaviorCreakingSwim */
    {Behaviors::creaking_swim_can_start, nullptr, Behaviors::creaking_swim_can_start, Behaviors::swim_tick, nullptr, 0},
    // (behaviors_shared.cpp)
    /* kBehaviorInteractWithDoor */ {Behaviors::door_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(DoorState)},
    /* kBehaviorGoToWantedItem */ {Behaviors::wanted_item_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorInteractWith */ {Behaviors::interact_with_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorSetLookAndInteract */ {Behaviors::look_and_interact_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorGoToTargetLocation */ {Behaviors::target_location_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorStopBeingAngryIfTargetDead */ {Behaviors::stop_being_angry_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    /* kBehaviorStrollToPoi */ {Behaviors::stroll_to_poi_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(StrollPoiState)},
    /* kBehaviorStrollAroundPoi */
    {Behaviors::stroll_around_poi_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(StrollPoiState)},
    /* kBehaviorStrollToPoiList */
    {Behaviors::stroll_to_poi_list_trigger, nullptr, nullptr, nullptr, nullptr, sizeof(StrollPoiState)},
    /* kBehaviorUpdateActivityFromSchedule */ {Behaviors::schedule_trigger, nullptr, nullptr, nullptr, nullptr, 0},
    // (the engine's own: ai/brain.hpp)
    /* kBehaviorTriggerGate */ {},
    /* kBehaviorSequence */ {},
};
static_assert(mobs::kBehaviorSwim == 0 && mobs::kBehaviorLookAtTargetSink == 1 && mobs::kBehaviorMoveToTargetSink == 2 &&
              mobs::kBehaviorCountDownCooldownTicks == 3 && mobs::kBehaviorSetEntityLookTargetSometimes == 4 &&
              mobs::kBehaviorRandomLookAround == 5 && mobs::kBehaviorRandomStroll == 6 &&
              mobs::kBehaviorSetWalkTargetFromLookTarget == 7 && mobs::kBehaviorDoNothing == 8 && mobs::kBehaviorRunOne == 9 &&
              mobs::kBehaviorAnimalPanic == 10 && mobs::kBehaviorAnimalMakeLove == 11 && mobs::kBehaviorFollowTemptation == 12 &&
              mobs::kBehaviorBabyFollowAdult == 13 && mobs::kBehaviorStartAttacking == 14 &&
              mobs::kBehaviorSetWalkTargetFromAttackTargetIfTargetOutOfReach == 15 && mobs::kBehaviorMeleeAttack == 16 &&
              mobs::kBehaviorStopAttackingIfTargetInvalid == 17 && mobs::kBehaviorArmadilloPanic == 18 &&
              mobs::kBehaviorArmadilloMoveToTargetSink == 19 && mobs::kBehaviorArmadilloBallUp == 20 &&
              mobs::kBehaviorArmadilloRollOut == 21);
static_assert(mobs::kBehaviorCamelPanic == 22 && mobs::kBehaviorRandomSitting == 23);
static_assert(mobs::kBehaviorBecomePassiveIfMemoryPresent == 24 && mobs::kBehaviorSetWalkTargetAwayFrom == 25 &&
              mobs::kBehaviorEraseMemoryIf == 26);
static_assert(mobs::kBehaviorSetEntityLookTarget == 27 && mobs::kBehaviorSnifferPanic == 28 &&
              mobs::kBehaviorSnifferMakeLove == 29 && mobs::kBehaviorSnifferFollowTemptation == 30 &&
              mobs::kBehaviorSnifferDigging == 31 && mobs::kBehaviorSnifferFinishedDigging == 32 &&
              mobs::kBehaviorSnifferFeelingHappy == 33 && mobs::kBehaviorSnifferScenting == 34 &&
              mobs::kBehaviorSnifferSearching == 35 && mobs::kBehaviorSnifferSniffing == 36);
static_assert(mobs::kBehaviorLongJumpMidJump == 37 && mobs::kBehaviorLongJumpToRandomPos == 38);
static_assert(mobs::kBehaviorRamTarget == 39 && mobs::kBehaviorPrepareRamNearestTarget == 40);
static_assert(mobs::kBehaviorGateBehavior == 41 && mobs::kBehaviorTriggerIf == 42 && mobs::kBehaviorRandomSwim == 43 &&
              mobs::kBehaviorTryFindLand == 44 && mobs::kBehaviorTryFindLandNearLiquid == 45 &&
              mobs::kBehaviorTryLaySpawnOnFluidNearLand == 46 && mobs::kBehaviorCroak == 47 && mobs::kBehaviorShootTongue == 48 &&
              mobs::kBehaviorLongJumpToPreferredBlock == 49);
static_assert(mobs::kBehaviorCreakingSwim == 50);
static_assert(mobs::kBehaviorInteractWithDoor == 51 && mobs::kBehaviorGoToWantedItem == 52 && mobs::kBehaviorInteractWith == 53 &&
              mobs::kBehaviorSetLookAndInteract == 54 && mobs::kBehaviorGoToTargetLocation == 55 &&
              mobs::kBehaviorStopBeingAngryIfTargetDead == 56 && mobs::kBehaviorStrollToPoi == 57 &&
              mobs::kBehaviorStrollAroundPoi == 58 && mobs::kBehaviorStrollToPoiList == 59 &&
              mobs::kBehaviorUpdateActivityFromSchedule == 60 && mobs::kBehaviorTriggerGate == 61 &&
              mobs::kBehaviorSequence == 62);
static_assert(mobs::kBehaviorKinds == 63);

}  // namespace server
