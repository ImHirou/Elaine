// SPDX-License-Identifier: GPL-3.0-or-later
// What a Mob keeps that its AI reads and writes (docs/conventions/mob-ai.md, "Where a mind is kept"):
// the two selectors' running goals, the controls' wishes, the navigation, the input its body is moved by.
// Plain data, by entity slot beside the entity table - what a plugin will read (docs/plugins.md).
//
// A mind knows no game. What it reads of its body and of the mob it belongs to is a Self: plain
// numbers made by whoever ticks it, for the length of that tick, and what the mind turned - its yRot,
// its pitch, its head - is written back from there.
#pragma once

#include <cstddef>

#include "ai/path.hpp"
#include "phys/physics.hpp"

namespace ai {

// What a mind reads of its mob, and the three angles it turns.
struct Self {
    double x, y, z;              // Entity.position()
    float yaw, pitch, head_yaw;  // yRot, xRot, yHeadRot (degrees): written here
    float width, height;         // getBbWidth(), getBbHeight()
    float eye_height;            // getEyeHeight()
    float max_up_step;           // maxUpStep(): its STEP_HEIGHT
    float follow_range;          // (float) getAttributeValue(FOLLOW_RANGE)
    double movement_speed;       // getAttributeValue(MOVEMENT_SPEED)
    bool on_ground;              // onGround()
    bool in_water, in_lava;      // isInWater() - which is isInFloatableFluid(): the tag is #water - and isInLava()
    bool eyes_in_water = false;  // isEyeInFluid(FluidTags.WATER), as its base tick found them
    i32 max_fall;                // Mob.getMaxFallDistance(), of one nobody answers for (NavEnv::max_fall: the game does)
    const float* malus;          // getPathfindingMalus by PathType
    // ...and those a search goes by, where they are others: what the mob makes of its own as NodeEvaluator.prepare begins
    // one (Mob.onPathfindingStart) and takes back as it is done (onPathfindingDone). Null: `malus`.
    const float* search_malus = nullptr;
    bool rides = false;                                        // isPassenger()
    bool look_held = false;  // !isLookControlActive(): somebody turned it since its last tick (Mind::bits, kLookHeld)
    world::Who who;                                            // who it is to a collision shape that asks
    u8 max_head_x = 40, max_head_y = 75, head_rot_speed = 10;  // getMaxHeadXRot(), getMaxHeadYRot(), getHeadRotSpeed()
    bool has_home = false;                                     // Creaking.getHomePos() is there: the heart it is bound to...
    i32 home[3] = {0, 0, 0};  // ...and which block that is: what its search goes no further from (kNavCreaking)
    // Mob.homeRadius and homePosition: what it may not stray from: whoever leads it, or a place of its own (Game::set_home). -1:
    // hasHome() is no. (Another thing than a creaking's heart, whatever vanilla calls both.)
    i32 home_radius = -1;
    i32 home_position[3] = {0, 0, 0};
    double eye_y() const { return y + static_cast<double>(eye_height); }  // getEyeY()
    // Mob.isWithinHome(BlockPos) - "homePosition.distSqr(pos) < (double) (homeRadius * homeRadius)" - and isWithinHome(Vec3).
    bool within_home(proto::BlockPos p) const {
        if (LIKELY(home_radius == -1)) return true;
        const double dx = static_cast<double>(home_position[0]) - static_cast<double>(p.x);
        const double dy = static_cast<double>(home_position[1]) - static_cast<double>(p.y);
        const double dz = static_cast<double>(home_position[2]) - static_cast<double>(p.z);
        return dx * dx + dy * dy + dz * dz < static_cast<double>(java_mul(home_radius, home_radius));
    }
    double home_distance_sqr(double px, double py, double pz) const {  // homePosition.distToCenterSqr(x, y, z)
        const double dx = static_cast<double>(home_position[0]) + 0.5 - px, dy = static_cast<double>(home_position[1]) + 0.5 - py;
        const double dz = static_cast<double>(home_position[2]) + 0.5 - pz;
        return dx * dx + dy * dy + dz * dz;
    }
    bool within_home(const double p[3]) const {
        return home_radius == -1 || home_distance_sqr(p[0], p[1], p[2]) < static_cast<double>(java_mul(home_radius, home_radius));
    }
    // GoalUtils.mobRestricted(mob, horizontalDist): it has a home, and is near enough to it that where it goes from here is asked
    // whether that is within. "homePosition.closerToCenterThan(position(), (double) homeRadius + horizontalDist + 1.0)"
    bool restricted(double horizontal) const {
        if (LIKELY(home_radius == -1)) return false;
        const double within = static_cast<double>(home_radius) + horizontal + 1.0;
        return home_distance_sqr(x, y, z) < within * within;
    }
};

// GlobalPos: a block of a dimension (server::kDimensions) - what a Brain may remember, and its tag keep.
struct Place {
    i32 pos[3];
    u32 dimension;
    bool operator==(const Place&) const = default;
};

// MoveControl.Operation
inline constexpr u8 kMoveWait = 0, kMoveTo = 1, kMoveStrafe = 2, kMoveJumping = 3;

// PathNavigation: what of it is a mob's own. A kind is a byte (gen::mobs::kNav*).
struct Nav {
    // ---- what a tick with no path reads and writes
    Path* path = nullptr;  // the path it follows; its own, given back when dropped (PathPool)
    i32 tick = 0;          // the navigation's own count
    bool has_target = false;
    bool delayed_recompute = false;  // hasDelayedRecomputation
    bool stuck = false;              // isStuck
    // ---- what its NodeEvaluator was told (a FloatGoal: can_float), and its own options
    bool can_float = false, can_open_doors = false, can_pass_doors = true, can_walk_over_fences = false;
    bool below_surface = false;  // canPathToTargetsBelowSurface
    bool avoid_sun = false;      // GroundPathNavigation.avoidSun: a path ends where the sky is over it (RestrictSunGoal)
    u8 kind = 0;  // gen::mobs::kNav*: the ground's, a wall climber's, what walks and swims, what only swims, a class's own
    bool has_path_to = false;  // WallClimberNavigation.pathToPosition is there: where it goes on to once its path is done
    // It walks and swims, and has searched: water costs it nothing from then on, whatever its type's malus says
    // (AmphibiousNodeEvaluator.prepare sets it, and done() gives back the other two alone).
    bool water_free = false;
    // (kNavTurtle: the turtle's to set.) "turtle.travelPos != null": it is off for a place far away, and stops nowhere but in a
    // block of water (Turtle.TurtlePathNavigation.isStableDestination).
    bool only_water = false;
    // It does not tick: nothing is recomputed, no node is passed and nobody is told where to go (Bee's anonymous navigation:
    // "if (!beePollinateGoal.isPollinating()) super.tick()"). The bee's to set.
    bool held = false;
    // ---- following one
    double speed_modifier = 0;
    i32 last_stuck_check = 0;              // lastStuckCheck
    double last_stuck_pos[3] = {0, 0, 0};  // lastStuckCheckPos
    i32 timeout_node[3] = {0, 0, 0};       // timeoutCachedNode
    i64 timeout_timer = 0, last_timeout_check = 0;
    double timeout_limit = 0;
    i64 time_last_recompute = 0;
    proto::BlockPos target{0, 0, 0};  // targetPos, if has_target
    i32 reach = 0;                    // reachRange
    i32 max_visited = 0;              // PathFinder.maxVisitedNodes
    float max_distance_to_waypoint = 0.5f;
    float visited_multiplier = 1.0f;  // maxVisitedNodesMultiplier
    float required_path_length = 16.0f;
    proto::BlockPos path_to{0, 0, 0};  // WallClimberNavigation.pathToPosition, if has_path_to
    // A path a goal was handed between its canUse and its start, where that is this navigation's own (createPath
    // answers with the path it has): whoever stops the navigation meanwhile leaves it to that goal (nav_stop).
    Path* lent = nullptr;
    bool done() const { return !path || path->done(); }  // isDone()
};

inline constexpr u8 kNoRow = 0xFF;
// Goal.Flag, a bit each in its order.
inline constexpr u8 kFlagMove = 1, kFlagLook = 2, kFlagJump = 4, kFlagTarget = 8;
// Mind::bits
inline constexpr u8 kJumpWish = 1;  // JumpControl.jump: for the tick it was asked in
// ...and of what its classes keep (the game's: server/mobs/goals.hpp), what a tick with nothing to do must not go and read:
inline constexpr u8 kOwnStep = 2;  // a class of it has something to do in every tick (AgeableMob's forty of particles), or in one
inline constexpr u8 kInLove = 4;   // Animal.inLove was above nought when it was last set or asked
// Its class makes a Brain (makeBrain: ai/brain.hpp), which is behind the mind with what its classes keep.
inline constexpr u8 kHasBrain = 8;
// Mob.overrideLookControl: a command turned it (Game::look_at, force_set_rotation), and in its next tick neither its look control
// nor the way it goes turns it elsewhere. Taken as that tick's thought begins (Mob.tick ends in "overrideLookControl = false").
inline constexpr u8 kLookHeld = 16;

struct Mind {
    // ---- what a tick with nothing to do reads and writes
    u32 running[2] = {0, 0};  // the goal selector's rows that run, and the target selector's: a bit a row
    // GoalSelector.lockedFlags: the row that holds MOVE, LOOK, JUMP, TARGET - of a goal that has stopped too,
    // until its selector next looks (kNoRow: nobody).
    u8 locked[2][4] = {{kNoRow, kNoRow, kNoRow, kNoRow}, {kNoRow, kNoRow, kNoRow, kNoRow}};
    u8 disabled = 0;         // the goal selector's disabledFlags (Mob.updateControlFlags)
    u8 move_op = kMoveWait;  // MoveControl.operation
    u8 look_cooldown = 0;    // LookControl.lookAtCooldown
    u8 bits = 0;
    i32 no_action_time = 0;      // LivingEntity.noActionTime
    i32 ambient_sound_time = 0;  // Mob.ambientSoundTime
    float body_yaw = 0;          // LivingEntity.yBodyRot
    float last_stable_head = 0;  // BodyRotationControl.lastStableYHeadRot
    i32 head_stable_time = 0;    // ...headStableTime
    phys::Steer steer;
    // The goals of the goal selector that are not there now: a bit a row, of the rows a class adds and takes
    // away while it lives (a skeleton's bow goal and its melee goal: gen::mobs::Mob::late).
    u32 absent = 0;
    u32 absent_targets = 0;  // ...and of the target selector's (what only a killer rabbit is after: Mob::late_targets)
    // ---- its navigation (what a tick with no path touches of it is its first sixteen bytes), its target
    Nav nav;
    u64 target = 0;  // Mob.target: an entity::Handle, 0 for none
    // ---- what the controls want
    double wanted[3] = {0, 0, 0};  // MoveControl.wantedX, wantedY, wantedZ
    double speed_modifier = 0;     // ...speedModifier
    float strafe_forwards = 0, strafe_right = 0;
    double look[3] = {0, 0, 0};                    // LookControl.wantedX, wantedY, wantedZ
    float look_yaw_speed = 0, look_pitch_max = 0;  // ...yMaxRotSpeed, xMaxRotAngle
    // ---- what it uses (LivingEntity.useItem; that it does, and which hand it is in, is shown: entity::living_flag. The game's:
    // server/mobs/item_use.cpp)
    i32 use_remaining = 0;  // useItemRemaining: the ticks until it is done with it
    i32 use_ticks = 0;      // getTicksUsingItem: ...and for how many it has used it
    u32 stabbed = ~0u;      // recentKineticEnemies: the first of whom the spear it holds out has touched (Game::stabs_)
    u16 use_item = 0;       // the item of useItem; 0: ItemStack.EMPTY
    // ---- whose it is, and the state of its rows (behind it: Mind::state)
    u16 type = 0;      // its entity type
    u16 size = 0;      // of this record with the state of its rows
    u32 slot = 0;      // its entity's
    u32 index = 0;     // where it is in its keeper's list of minds...
    u32 walker = ~0u;  // ...and in the list of those that follow a path (~0: it follows none)
    u8* state() { return reinterpret_cast<u8*>(this + 1); }
};

// What a tick with nothing to do reads and writes is the first two cache lines: the selectors' and the
// controls' own, the input, and the navigation's "no path".
static_assert(offsetof(Mind, steer) + sizeof(phys::Steer) <= 64 && offsetof(Mind, nav) + offsetof(Nav, speed_modifier) <= 128);

// Mth.wrapDegrees(float), degreesDifference, rotateIfNecessary; Control.rotateTowards.
ALWAYS_INLINE float wrap_degrees(float angle) {
    // "angle % 360.0f": what is less than a turn is itself - nearly every angle that is asked, and no call.
    float a = LIKELY(__builtin_fabsf(angle) < 360.0f) ? angle : __builtin_fmodf(angle, 360.0f);
    if (a >= 180.0f) a -= 360.0f;
    if (a < -180.0f) a += 360.0f;
    return a;
}
ALWAYS_INLINE float clamp_f(float v, float lo, float hi) { return v < lo ? lo : (v < hi || v != v ? v : hi); }  // Mth.clamp
ALWAYS_INLINE float rotate_towards(float from, float to, float max) { return from + clamp_f(wrap_degrees(to - from), -max, max); }
ALWAYS_INLINE float rotate_if_necessary(float base, float target, float max) {
    return target - clamp_f(wrap_degrees(target - base), -max, max);
}

}  // namespace ai
