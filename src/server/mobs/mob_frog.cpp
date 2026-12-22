// SPDX-License-Identifier: GPL-3.0-or-later
// The frog (net.minecraft.world.entity.animal.frog.Frog, FrogAi, ShootTongue, 26.3): it walks and swims along one path
// (ai/navigation.cpp), croaks, catches the smallest slimes with its tongue, and leaps - onto a lily pad before anything
// else, every other time. Its brain's rows are generated (gen_brains.BRAINS); most of their kinds are every animal's
// (server/mobs/behaviors_core.cpp), whoever's lives where land meets water (server/mobs/behaviors_water.cpp) or whoever's
// jumps far (server/mobs/behaviors_jump.cpp), and what is its class's own is here, each function named for the method it
// follows:
//   Frog.customServerAiStep, FrogAi.updateActivity, initMemories    what it is at, and what its brain begins with
//   FrogAttackablesSensor, Frog.canEat                              whom it could catch
//   Croak, ShootTongue                                              two things only a frog does
//   LongJumpToPreferredBlock, FrogAi.isAcceptableLandingSpot        and where it leaps
// The rest of Frog is where the same of any mob is: its variant, what comes of two that were fed, and its food in
// server/mobs/mob_animals.cpp; how little a fall hurts it in Game::cause_fall_damage; that it keeps its head up while its
// tongue is out (FrogLookControl) in Game::think; how it moves in water, which does not carry it, in gen::physics.
//
// What is NOT here:
//   * its steps (playStepSound: nobody's are heard yet);
//   * what its client shows of its pose and its walk (onSyncedDataUpdated, updateWalkAnimation, tick).
#include <cmath>

#include "server/mobs/behaviors_jump.hpp"

#include "ai/path_type.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace path = proto::gen::path;
namespace pose = proto::gen::pose;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr float kEatingDistance = 1.75f;                                              // ShootTongue.EATING_DISTANCE
constexpr i32 kCatchTicks = 6, kTongueTicks = 10, kPathTicks = 10, kLostTicks = 100;  // CATCH_ANIMATION_DURATION ...
constexpr i32 kCroakTicks = 60;                                                       // Croak.CROAK_TICKS

// The one it is after (ATTACK_TARGET), where that is still somebody. kNone: gone.
u32 attack_target(Game::MobTick& t, const entity::Store& ents) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    return m ? ents.resolve(m->v.entity) : kNone;
}

BlockPos block_of(const entity::Store& ents, u32 row) {
    return {floor_int(ents.x[row]), floor_int(ents.y[row]), floor_int(ents.z[row])};
}

}  // namespace

// customServerAiStep, behind "getBrain().tick(level, this)": FrogAi.updateActivity - TONGUE, LAY_SPAWN, LONG_JUMP, SWIM,
// IDLE, the first whose memories are as it needs them. (Of one that comes down in water in the middle of a leap none is:
// it stays what it was, until LongJumpMidJump is over.)
void Game::frog_step(MobTick& t) {
    ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
}

// FrogAi.initMemories, of one that is made in the world: "setMemory(LONG_JUMP_COOLDOWN_TICKS,
// TIME_BETWEEN_LONG_JUMPS.sample(random))" - UniformInt.of(100, 140). (What a tag said of it stays: a spawn egg's is on the
// entity already, where vanilla puts it over this.)
void Game::frog_memories(u32 row) {
    const i32 ticks = 100 + static_cast<i32>(random_int(41));
    ai::Brain* brain;
    const ai::BrainDef* def;
    if (!Behaviors::brain_at(*this, row, brain, def)) return;
    if (!ai::has_memory(*brain, *def, mobs::kMemoryLongJumpCooldownTicks))
        ai::set_number(*brain, *def, mobs::kMemoryLongJumpCooldownTicks, ticks);
}

// Frog.canEat: "if (entity instanceof AbstractCubeMob cubeMob && cubeMob.getSize() != 1) return false; return
// entity.is(EntityTypeTags.FROG_FOOD)" - and of size one every cube here is (gen_attributes.SMALLEST_CUBE).
bool Game::frog_eats(u32 row) const {
    for (const unsigned short type : mobs::kFrogEats)
        if (type == ents_.type[row]) return true;
    return false;
}

// FrogAttackablesSensor.doTick (NearestVisibleLivingEntitySensor's: every twenty ticks): the nearest it sees that it may
// attack and can eat, that is not one of those it could not get to lately, and nearer than ten blocks - or nobody.
void Behaviors::sense_frog_attackables(T& t) {
    Game& g = t.g;
    const ai::Memory* lost = ai::memory_of(*t.brain, *t.def, mobs::kMemoryUnreachableTongueTargets);
    const u32 found = visible_closest(t, [&](u32 row) {
        if (!g.frog_eats(row)) return false;
        if (lost && lost->v.handles.contains(g.ents_.handle(row))) return false;
        const double dx = g.ents_.x[row] - t.self.x, dy = g.ents_.y[row] - t.self.y, dz = g.ents_.z[row] - t.self.z;
        return dx * dx + dy * dy + dz * dz < 100.0 && attackable(t, row);  // "mob.closerThan(body, 10.0)"
    });
    // "setMemory(NEAREST_ATTACKABLE, getNearestEntity(level, body))": of nobody, the memory goes.
    if (found == kNone)
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryNearestAttackable);
    else
        ai::set_entity(*t.brain, *t.def, mobs::kMemoryNearestAttackable, g.ents_.handle(found));
}

// ---------------------------------------------------------------------------- Croak

bool Behaviors::croak_can_start(T& t, const Row&, void*) { return t.g.ents_.pose[t.row] == pose::kStanding; }

// start: "if (body.isInLiquid()) return; body.setPose(Pose.CROAKING); croakCounter = 0" - so that in a liquid it only runs
// out what its count had left, and nobody sees it.
void Behaviors::croak_start(T& t, const Row&, void* state) {
    if (t.self.in_water || t.self.in_lava) return;
    set_pose(t, pose::kCroaking);
    static_cast<CroakState*>(state)->ticks = 0;
}

bool Behaviors::croak_can_still_use(T&, const Row&, void* state) {
    return static_cast<const CroakState*>(state)->ticks < kCroakTicks;
}

void Behaviors::croak_tick(T&, const Row&, void* state) { ++static_cast<CroakState*>(state)->ticks; }

void Behaviors::croak_stop(T& t, const Row&, void*) { set_pose(t, pose::kStanding); }

// ---------------------------------------------------------------------------- ShootTongue

// checkExtraStartConditions: one it finds no way to - none that ends within 1.75 blocks of them - it is after no more, and
// remembers for a hundred ticks as one it could not get to (addUnreachableTargetToMemory); else it is off, unless it
// croaks, or could not eat them.
bool Behaviors::tongue_can_start(T& t, const Row&, void*) {
    Game& g = t.g;
    const u32 target = attack_target(t, g.ents_);
    if (target == kNone) return false;  // (gone in this tick: StopAttackingIfTargetInvalid lets it be, with its next)
    // canPathfindToTarget: "path = getNavigation().createPath(target, 0); path != null && path.getDistToTarget() < 1.75f"
    ai::Path* path = ai::nav_create_path(t.mind, t.self, t.env, block_of(g.ents_, target), 0);
    const bool reaches = path && path->dist_to_target < kEatingDistance;
    if (path && path != t.mind.nav.path) t.env.pool.drop(path);
    if (!reaches) {
        ai::Brain& b = *t.brain;
        const ai::BrainDef& d = *t.def;
        ai::erase_memory(b, d, mobs::kMemoryAttackTarget);
        const ai::Memory* had = ai::memory_of(b, d, mobs::kMemoryUnreachableTongueTargets);
        ai::HandleList lost = had ? had->v.handles : ai::HandleList{};
        lost.add(g.ents_.handle(target));
        if (ai::Memory* m = ai::set_memory(b, d, mobs::kMemoryUnreachableTongueTargets, kLostTicks)) m->v.handles = lost;
        return false;
    }
    return g.ents_.pose[t.row] != pose::kCroaking && g.frog_eats(target);
}

void Behaviors::tongue_start(T& t, const Row&, void* state) {
    ShootTongueState& s = *static_cast<ShootTongueState*>(state);
    Game& g = t.g;
    const u32 target = attack_target(t, g.ents_);
    if (target == kNone) return;
    set_look_target(t, entity_tracker(g, target, true));  // BehaviorUtils.lookAtEntity
    g.ents_.set_tongue_target(t.row, g.ents_.net_id(target));
    set_walk_target(t, block_tracker(block_of(g.ents_, target)), 2.0f, 0);  // "new WalkTarget(target.position(), 2.0f, 0)"
    s.path_counter = kPathTicks;
    s.step = ShootTongueState::kMove;
}

bool Behaviors::tongue_can_still_use(T& t, const Row&, void* state) {
    return ai::has_memory(*t.brain, *t.def, mobs::kMemoryAttackTarget) &&
           static_cast<const ShootTongueState*>(state)->step != ShootTongueState::kDone &&
           !ai::has_memory(*t.brain, *t.def, mobs::kMemoryIsPanicking);
}

// eatEntity: it is heard to eat, and hits them (Mob.doHurtTarget: its ATTACK_DAMAGE is ten) - and whom that killed is gone
// at once ("target.remove(Entity.RemovalReason.KILLED)": its effects hear of it, and it does not lie dying). Who lives
// through it got off. (`t.row` may be kNone after it.)
void Behaviors::tongue_eat(T& t, u32 target) {
    Game& g = t.g;
    const entity::Handle who = g.ents_.handle(target);
    // "level.playSound(null, body, eatSound, SoundSource.NEUTRAL, 2.0f, 1.0f)"
    g.entity_sound(t.slot, gen::sound::kEntityFrogEat, cb::Sound::kSourceNeutral, 2.0f, 1.0f);
    if (!(g.health(target) > 0.0f)) return;  // "target.isAlive()"
    g.mob_attack(t, target);
    if ((target = g.ents_.resolve(who)) == kNone || g.health(target) > 0.0f) return;
    g.effects_of_the_dead(target, true);
    if ((target = g.ents_.resolve(who)) != kNone) g.remove_entity(g.ents_.slot[target]);
    t.row = g.ents_.by_slot(t.slot);
}

// tick: it goes after them - every eleventh tick to where they are by then - until they are within 1.75 blocks. Then its
// tongue is out and they are drawn towards it, and in the seventh tick from there it eats them ("eatAnimationTimer++ >= 6"
// asks before it counts). It would hold its pose for four ticks more, but whom it ate is nobody to be after: its
// StopAttackingIfTargetInvalid ends it in the next.
void Behaviors::tongue_tick(T& t, const Row&, void* state) {
    ShootTongueState& s = *static_cast<ShootTongueState*>(state);
    Game& g = t.g;
    const u32 target = attack_target(t, g.ents_);
    if (target == kNone) return;  // (gone from the world: StopAttackingIfTargetInvalid, asked before this, forgot them)
    g.ents_.set_tongue_target(t.row, g.ents_.net_id(target));
    switch (s.step) {
        case ShootTongueState::kMove: {
            // Entity.distanceTo, in floats
            const float dx = static_cast<float>(g.ents_.x[target] - t.self.x),
                        dy = static_cast<float>(g.ents_.y[target] - t.self.y),
                        dz = static_cast<float>(g.ents_.z[target] - t.self.z);
            if (std::sqrt(dx * dx + dy * dy + dz * dz) < kEatingDistance) {
                g.entity_sound(t.slot, gen::sound::kEntityFrogTongue, cb::Sound::kSourceNeutral, 2.0f, 1.0f);
                set_pose(t, pose::kUsingTongue);
                // "target.setDeltaMovement(target.position().vectorTo(body.position()).normalize().scale(0.75))"
                const double x = t.self.x - g.ents_.x[target], y = t.self.y - g.ents_.y[target], z = t.self.z - g.ents_.z[target];
                const double length = std::sqrt(x * x + y * y + z * z);
                const bool none = length < 9.999999747378752e-6;
                g.ents_.vx[target] = none ? 0.0 : x / length * 0.75, g.ents_.vy[target] = none ? 0.0 : y / length * 0.75;
                g.ents_.vz[target] = none ? 0.0 : z / length * 0.75;
                g.wake(g.ents_.slot[target]);
                s.eat_timer = 0;
                s.step = ShootTongueState::kCatch;
            } else if (s.path_counter <= 0) {
                set_walk_target(t, block_tracker(block_of(g.ents_, target)), 2.0f, 0);
                s.path_counter = kPathTicks;
            } else {
                --s.path_counter;
            }
            return;
        }
        case ShootTongueState::kCatch:
            if (s.eat_timer++ < kCatchTicks) return;
            s.step = ShootTongueState::kEat;
            return tongue_eat(t, target);
        case ShootTongueState::kEat:
            if (s.eat_timer >= kTongueTicks)
                s.step = ShootTongueState::kDone;
            else
                ++s.eat_timer;
            return;
        default: return;
    }
}

void Behaviors::tongue_stop(T& t, const Row&, void*) {
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    t.g.ents_.set_tongue_target(t.row, 0);  // eraseTongueTarget
    set_pose(t, pose::kStanding);
}

// ---------------------------------------------------------------------------- its leap: LongJumpToPreferredBlock

namespace {

// BlockTags.FROG_PREFER_JUMP_TO - a lily pad, a big dripleaf -, which its LongJumpToPreferredBlock is made with.
ALWAYS_INLINE bool preferred(world::BlockState s) { return (path::kWalk[s] & path::kWalkFrogPreferJumpTo) != 0; }

}  // namespace

// start: LongJumpToRandomPos's, and "currentlyWantingPreferredOnes = body.getRandom().nextFloat() < preferredBlocksChance".
void Behaviors::preferred_jump_start(T& t, const Row& row, void* state) {
    long_jump_start(t, row, state);
    static_cast<PreferredJumpState*>(state)->wants = t.next_float() < 0.5f;
}

// tick: LongJumpToRandomPos's, with a getJumpCandidate and an acceptableLandingSpot of its own.
void Behaviors::preferred_jump_tick(T& t, const Row& row, void* state) {
    PreferredJumpState& s = *static_cast<PreferredJumpState*>(state);
    if (long_jump_take_off(t, s.jump)) return;
    --s.jump.tries;
    ai::JumpCandidates left({floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, static_cast<i32>(row.f[1]),
                            static_cast<i32>(row.f[2]));
    ai::PreferredJumps wanted;
    const world::Dimension& w = t.env.blocks;
    const auto draw = [&](u32 bound) { return t.next_int(bound); };
    const auto next = [&](BlockPos& pos) {
        if (s.wants) return wanted.next(left, draw, [&](BlockPos p) { return preferred(w.block(p.x, p.y - 1, p.z)); }, pos);
        pos = left.take(draw);
        return true;
    };
    long_jump_pick(t, row, s.jump, left, next, [&](BlockPos pos) { return frog_lands(t, pos); });
}

// FrogAi.isAcceptableLandingSpot: where there is no fluid - in the block, under it and over it -, on or in what it prefers
// to jump to, in a trapdoor's block or on one, or where any that jumps far would land. (A block is of the type TRAPDOOR by
// itself alone, whatever is around it: getPathTypeStatic goes on to ask only of one that is OPEN, and then never says
// that. So of the block itself is asked here, and of the one below.)
bool Behaviors::frog_lands(T& t, BlockPos pos) {
    const world::Dimension& w = t.env.blocks;
    const world::BlockState there = w.block(pos.x, pos.y, pos.z), below = w.block(pos.x, pos.y - 1, pos.z);
    if (world::fluid_of(there) || world::fluid_of(below) || world::fluid_of(w.block(pos.x, pos.y + 1, pos.z))) return false;
    if (preferred(there) || preferred(below)) return true;
    if (ai::state_type(there) == path::kTrapdoor || (world::is_air(there) && ai::state_type(below) == path::kTrapdoor))
        return true;
    return long_jump_lands(t, pos);
}

}  // namespace server
