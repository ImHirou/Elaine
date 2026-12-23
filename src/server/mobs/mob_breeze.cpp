// SPDX-License-Identifier: GPL-3.0-or-later
// The breeze (net.minecraft.world.entity.monster.breeze.Breeze, BreezeAi, BreezeUtil, 26.3): a monster with a Brain that is after
// players and iron golems, jumps from behind them to behind them, and shoots a charge of wind where it comes down
// (server/entities/wind_charges.cpp: a breeze's burst). Its brain's rows are tools/mcgen/mobs/breeze.py's; what is its class's
// own is here, each function named for the method it follows:
//   LongJump                    it finds a place behind whom it is after, breathes in for half a second, and is off there; what
//                               it needs of the engine is the arithmetic of a jump (ai/long_jump.hpp)
//   Shoot, ShootWhenStuck       it takes aim, shoots, and rests; ...where it can not jump: in water, on somebody, in the air
//   Slide                       it glides over the ground: away from who is near, else about them
//   BreezeAi$SlideToTargetSink  a MoveToTargetSink that is seen and heard to glide
//   BreezeAttackEntitySensor    the nearest it may attack, and not only see
//   Breeze.canAttack, isInvulnerableTo, causeFallDamage, getFiringYPosition, withinInnerCircleRange, makeBrain's two finders,
//   registerDebugValues (DebugBreezeInfo)
// What flies at one is turned back by Game::shot_deflected (server/entities/projectiles.cpp).
//
// What is NOT here:
//   * what it says by itself, its whirling, and the dust it raises (Breeze.tick, playAmbientSound: Level.playLocalSound and
//     addParticle, which do nothing in a server's level): its client's.
#include <algorithm>
#include <cmath>

#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"

#include "ai/control.hpp"
#include "ai/long_jump.hpp"
#include "ai/random_pos.hpp"
#include "phys/mth.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace pose = proto::gen::pose;

namespace {

constexpr u32 kNone = entity::kNone;

// LongJump
constexpr i32 kAirAbove = 4;                                // REQUIRED_AIR_BLOCKS_ABOVE
constexpr i64 kInhalingTicks = 10;                          // INHALING_DURATION_TICKS
constexpr i64 kJumpCooldown = 10;                           // JUMP_COOLDOWN_TICKS
constexpr i64 kJumpCooldownWhenHurt = 2;                    // JUMP_COOLDOWN_WHEN_HURT_TICKS
constexpr float kVelocityByRange = 0.058333334f;            // MAX_JUMP_VELOCITY_MULTIPLIER
constexpr i32 kAngles[] = {40, 55, 60, 75, 80};             // ALLOWED_ANGLES
constexpr double kSurfaceWithin = 10.0;                     // snapToSurface: so far down, then so far up
constexpr float kInnerRadius = 4.0f, kMiddleRadius = 8.0f;  // BreezeAi.JUMP_CIRCLE_INNER_RADIUS, JUMP_CIRCLE_MIDDLE_RADIUS
// Shoot
constexpr double kShootRangeSqr = 256.0;                           // ATTACK_RANGE_MAX_SQRT
constexpr i64 kAimTicks = 15, kRecoverTicks = 4, kShotRests = 10;  // SHOOT_INITIAL_DELAY_TICKS, _RECOVER_DELAY_, _COOLDOWN_TICKS
constexpr float kShotPower = 0.7f;                                 // PROJECTILE_MOVEMENT_SCALE
// For how long it is to shoot once it has come down, and once it glided or is stuck: BREEZE_SHOOT's time.
constexpr i64 kShootsAfterJump = 100, kShootsAfterSlide = 60;
constexpr float kSlideSpeed = 0.6f;        // BreezeAi.SPEED_MULTIPLIER_WHEN_SLIDING
constexpr i32 kRemembersAttackable = 100;  // BreezeAi.TICKS_TO_REMEMBER_SEEN_TARGET
constexpr double kLandsLoud = 3.0;         // Breeze.FALL_DISTANCE_SOUND_TRIGGER_THRESHOLD

}  // namespace

struct Breeze;
template <>
struct ClassCode<Breeze> {
    using T = Game::MobTick;
    using Row = mobs::BehaviorRow;

    // ---- what its behaviours ask
    static bool has(const T& t, u32 memory) { return ai::has_memory(*t.brain, *t.def, memory); }
    static void forget(T& t, u32 memory) { ai::erase_memory(*t.brain, *t.def, memory); }
    static void remember(T& t, u32 memory, i64 ticks) { ai::set_unit(*t.brain, *t.def, memory, ticks); }
    static u8 pose_of(const T& t) { return t.g.ents_.pose[t.row]; }
    // ATTACK_TARGET, where that is still somebody. kNone: nobody. (Who is gone is let be at the head of every tick of its fight:
    // StopAttackingIfTargetInvalid.)
    static u32 target_of(const T& t) {
        const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
        return m ? t.g.ents_.resolve(m->v.entity) : kNone;
    }
    // "LivingEntity.lookAt(EntityAnchorArgument.Anchor.EYES, pos)": all of it is turned there at once, its body too.
    static void look_at(T& t, double x, double y, double z) {
        const double xd = x - t.self.x, yd = y - t.self.eye_y(), zd = z - t.self.z;
        const double sd = std::sqrt(xd * xd + zd * zd);
        t.self.pitch = phys::clamp_pitch(ai::wrap_degrees(static_cast<float>(-(phys::mth_atan2(yd, sd) * 57.2957763671875))));
        t.self.yaw = ai::wrap_degrees(static_cast<float>(phys::mth_atan2(zd, xd) * 57.2957763671875) - 90.0f);
        t.self.head_yaw = t.self.yaw;
        t.mind.body_yaw = t.self.head_yaw;
    }
    // BreezeUtil.hasLineOfSight(breeze, target): from its feet, no further than fifty blocks - or than it follows.
    static bool sees(const T& t, const double (&target)[3]) {
        const double from[3] = {t.self.x, t.self.y, t.self.z};
        const double dx = target[0] - from[0], dy = target[1] - from[1], dz = target[2] - from[2];
        const double far = std::max(50.0, t.g.ents_.attrs.value(t.slot, attr::kFollowRange));
        if (std::sqrt(dx * dx + dy * dy + dz * dz) > far) return false;
        return !world::clip(t.g.world_, from, target, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
    }
    // BreezeUtil.randomPointBehindTarget(enemy, random): four to eight blocks behind the head of that one, half a quarter turn to
    // either side of it by a bell curve.
    static void behind(T& t, u32 enemy, double (&out)[3]) {
        worldgen::Gaussian gaussian;
        const float angle = t.g.ents_.head_yaw[enemy] + 180.0f + static_cast<float>(gaussian.draw(t)) * 90.0f / 2.0f;
        const float r = kInnerRadius + t.next_float() * (kMiddleRadius - kInnerRadius);  // Mth.lerp
        double way[3];
        phys::direction_from_rotation(0.0f, angle, way);
        out[0] = t.g.ents_.x[enemy] + way[0] * static_cast<double>(r);
        out[1] = t.g.ents_.y[enemy] + way[1] * static_cast<double>(r);
        out[2] = t.g.ents_.z[enemy] + way[2] * static_cast<double>(r);
    }
    static BlockPos block_at(const double (&at)[3]) { return {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])}; }
    static double distance_sqr(const T& t, u32 who) {
        const double dx = t.g.ents_.x[who] - t.self.x, dy = t.g.ents_.y[who] - t.self.y, dz = t.g.ents_.z[who] - t.self.z;
        return dx * dx + dy * dy + dz * dz;
    }

    // ---- LongJump

    // snapToSurface: the block over the first thing below the place, within ten blocks - or, with nothing there, over the first
    // thing above it. False: there is neither.
    static bool surface(const T& t, const double (&at)[3], BlockPos& out) {
        for (const double way : {-1.0, 1.0}) {
            const double to[3] = {at[0], at[1] + kSurfaceWithin * way, at[2]};
            const world::ClipHit hit = world::clip(t.g.world_, at, to, world::ClipBlock::kCollider, world::ClipFluid::kNone);
            if (!hit.hit) continue;
            out = block_at(hit.at);
            ++out.y;
            return true;
        }
        return false;
    }
    // canJumpFromCurrentPosition: not out of honey, and with four blocks of air or water over the one it is in.
    static bool room_to_jump(const T& t) {
        const world::Dimension& w = t.g.world_;
        const BlockPos at{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        if (world::block_of(w.block(at.x, at.y, at.z)) == world::block_of(gen::block::kHoneyBlock)) return false;
        for (i32 up = 1; up <= kAirAbove; ++up)
            if (const world::BlockState s = w.block(at.x, at.y + up, at.z); !world::is_air(s) && !world::holds_water(s))
                return false;
        return true;
    }
    // canRun (checkExtraStartConditions): where it can jump from, after somebody who is neither too far off nor within four
    // blocks, to a place behind them that is not dangerous to stand on and that it sees, or sees the air over. The draws are made
    // every tick it is asked for as long as no place will do.
    static bool jump_can_start(T& t, const Row&, void*) {
        Game& g = t.g;
        if (!t.self.on_ground && !t.self.in_water) return false;
        // "isInFluidDeeperThan(getFluidJumpThreshold(), FluidTags.ENTITY_FLOATABLE) || isInLava()"
        if (g.movers_[t.slot].body.water_height > t.jump_threshold() || t.self.in_lava) return false;
        if (has(t, mobs::kMemoryBreezeJumpTarget)) return true;
        const u32 target = target_of(t);
        if (target == kNone) return false;
        // outOfAggroRange: "!attackTarget.closerThan(breeze, FOLLOW_RANGE)"
        const double range = g.ents_.attrs.value(t.slot, attr::kFollowRange);
        if (!(distance_sqr(t, target) < range * range)) {
            forget(t, mobs::kMemoryAttackTarget);
            return false;
        }
        // tooCloseForJump: "attackTarget.distanceTo(breeze) - 4.0f <= 0.0f" - in floats
        const float xd = static_cast<float>(g.ents_.x[target] - t.self.x), yd = static_cast<float>(g.ents_.y[target] - t.self.y),
                    zd = static_cast<float>(g.ents_.z[target] - t.self.z);
        if (std::sqrt(xd * xd + yd * yd + zd * zd) - kInnerRadius <= 0.0f) return false;
        if (!room_to_jump(t)) return false;
        double place[3];
        behind(t, target, place);
        BlockPos to;
        if (!surface(t, place, to)) return false;
        if (block_dangerous(g.world_.block(to.x, to.y - 1, to.z), t.mind.type)) return false;
        const double x = static_cast<double>(to.x) + 0.5, y = static_cast<double>(to.y) + 0.5,
                     z = static_cast<double>(to.z) + 0.5;
        if (!sees(t, {x, y, z}) && !sees(t, {x, static_cast<double>(to.y + kAirAbove) + 0.5, z})) return false;
        ai::set_pos(*t.brain, *t.def, mobs::kMemoryBreezeJumpTarget, to);
        return true;
    }
    static void jump_start(T& t, const Row&, void*) {
        if (!has(t, mobs::kMemoryBreezeJumpInhaling)) remember(t, mobs::kMemoryBreezeJumpInhaling, kInhalingTicks);
        Behaviors::set_pose(t, pose::kInhaling);
        t.g.entity_sound(t.slot, gen::sound::kEntityBreezeCharge, cb::Sound::kSourceHostile, 1.0f, 1.0f);
        if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryBreezeJumpTarget))
            look_at(t, static_cast<double>(m->v.pos.x) + 0.5, static_cast<double>(m->v.pos.y) + 0.5,
                    static_cast<double>(m->v.pos.z) + 0.5);
    }
    static bool jump_can_still_use(T& t, const Row&, void*) {
        return pose_of(t) != pose::kStanding && !has(t, mobs::kMemoryBreezeJumpCooldown);
    }
    // calculateOptimalJumpVector: at the first of its five angles, in an order that is drawn, at which it comes to the middle of
    // the block's bottom no faster than its follow range lets it - whatever is in the way -, and a jump boost has it go up faster
    // by what it goes up at all. False: none of them will do.
    static bool jump_vector(T& t, BlockPos to, double (&out)[3]) {
        Game& g = t.g;
        const phys::Body& body = g.movers_[t.slot].body;
        i32 angles[std::size(kAngles)];
        std::copy(std::begin(kAngles), std::end(kAngles), angles);
        for (u32 i = std::size(angles); i > 1; --i) std::swap(angles[i - 1], angles[t.next_int(i)]);  // Util.shuffle
        const float fastest = kVelocityByRange * static_cast<float>(g.ents_.attrs.value(t.slot, attr::kFollowRange));
        const double gravity = body.no_gravity ? 0.0 : g.ents_.attrs.value(t.slot, attr::kGravity);  // getGravity
        const double from[3] = {t.self.x, t.self.y, t.self.z};
        const double at[3] = {static_cast<double>(to.x) + 0.5, static_cast<double>(to.y), static_cast<double>(to.z) + 0.5};
        for (const i32 angle : angles) {
            if (!ai::jump_vector(from, at, fastest, angle, gravity, t.self.width, t.self.height, ai::Unchecked{}, out)) continue;
            if (UNLIKELY(body.jump_boost != 0)) {  // "velocity.normalize().y * (double) body.getJumpBoostPower()"
                const double length = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
                if (!(length < 9.999999747378752E-6))
                    out[1] = out[1] + out[1] / length * static_cast<double>(0.1f * static_cast<float>(body.jump_boost));
            }
            return true;
        }
        return false;
    }
    static void jump_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        const bool in_water = t.self.in_water;
        if (!in_water) forget(t, mobs::kMemoryBreezeLeavingWater);
        phys::Body& body = g.movers_[t.slot].body;
        if (pose_of(t) == pose::kInhaling && !has(t, mobs::kMemoryBreezeJumpInhaling)) {  // isFinishedInhaling
            const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryBreezeJumpTarget);
            double jump[3];
            if (!m || !jump_vector(t, m->v.pos, jump)) return Behaviors::set_pose(t, pose::kStanding);
            if (in_water) ai::set_unit(*t.brain, *t.def, mobs::kMemoryBreezeLeavingWater);
            g.mob_play_sound(t.row, gen::sound::kEntityBreezeJump, 1.0f, 1.0f);
            Behaviors::set_pose(t, pose::kLongJumping);
            t.self.yaw = t.mind.body_yaw;
            body.discard_friction = true;
            if (std::isfinite(jump[0]) && std::isfinite(jump[1]) && std::isfinite(jump[2]))  // Entity.setDeltaMovement
                g.ents_.vx[t.row] = jump[0], g.ents_.vy[t.row] = jump[1], g.ents_.vz[t.row] = jump[2];
            return;
        }
        // isFinishedJumping: on the ground - or in water, unless it is on its way out of that.
        if (pose_of(t) != pose::kLongJumping || !(t.self.on_ground || (in_water && !has(t, mobs::kMemoryBreezeLeavingWater))))
            return;
        g.mob_play_sound(t.row, gen::sound::kEntityBreezeLand, 1.0f, 1.0f);
        Behaviors::set_pose(t, pose::kStanding);
        body.discard_friction = false;
        remember(t, mobs::kMemoryBreezeJumpCooldown, has(t, mobs::kMemoryHurtBy) ? kJumpCooldownWhenHurt : kJumpCooldown);
        remember(t, mobs::kMemoryBreezeShoot, kShootsAfterJump);
    }
    static void jump_stop(T& t, const Row&, void*) {
        if (pose_of(t) == pose::kLongJumping || pose_of(t) == pose::kInhaling) Behaviors::set_pose(t, pose::kStanding);
        forget(t, mobs::kMemoryBreezeJumpTarget);
        forget(t, mobs::kMemoryBreezeJumpInhaling);
        forget(t, mobs::kMemoryBreezeLeavingWater);
    }

    // ---- Shoot, ShootWhenStuck

    // checkExtraStartConditions: it stands, and whom it is after is within sixteen blocks - further off it thinks no more of it.
    static bool shoot_can_start(T& t, const Row&, void*) {
        if (pose_of(t) != pose::kStanding) return false;
        const u32 target = target_of(t);
        if (target == kNone) return false;
        if (distance_sqr(t, target) < kShootRangeSqr) return true;
        forget(t, mobs::kMemoryBreezeShoot);
        return false;
    }
    static void shoot_start(T& t, const Row&, void*) {
        if (target_of(t) != kNone) Behaviors::set_pose(t, pose::kShooting);
        remember(t, mobs::kMemoryBreezeShootCharging, kAimTicks);
        t.g.mob_play_sound(t.row, gen::sound::kEntityBreezeInhale, 1.0f, 1.0f);
    }
    static bool shoot_can_still_use(T& t, const Row&, void*) {
        return has(t, mobs::kMemoryAttackTarget) && has(t, mobs::kMemoryBreezeShoot);
    }
    // tick: it looks at their feet - and once it has aimed it shoots at three tenths of their height, at eight of who sits on
    // something, the straighter the harder the game is.
    static void shoot_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 target = target_of(t);
        if (target == kNone) return;
        const double tx = g.ents_.x[target], ty = g.ents_.y[target], tz = g.ents_.z[target];
        look_at(t, tx, ty, tz);
        if (has(t, mobs::kMemoryBreezeShootCharging) || has(t, mobs::kMemoryBreezeShootRecovering)) return;
        remember(t, mobs::kMemoryBreezeShootRecovering, kRecoverTicks);
        // getFiringYPosition: "getY() + (double) (getBbHeight() / 2.0f) + 0.30000001192092896"
        const double from[3] = {t.self.x, t.self.y + static_cast<double>(t.self.height / 2.0f) + 0.30000001192092896, t.self.z};
        const double at_height =
            static_cast<double>(g.size_of(target).height) * (g.is_passenger(target) ? 0.8 : 0.3);  // getY(..)
        const double way[3] = {tx - t.self.x, ty + at_height - from[1], tz - t.self.z};
        // "(float) (5 - level.getDifficulty().getId() * 4)": what is less than nothing spreads as much
        const float uncertainty = static_cast<float>(5 - static_cast<i32>(g.difficulty_) * 4);
        if (LIKELY(!g.ents_.full())) {
            g.shoot_wind_charge(from, way, {}, kShotPower, uncertainty, entity_type::kBreezeWindCharge, t.row);
            t.row = g.ents_.by_slot(t.slot);
        }
        g.mob_play_sound(t.row, gen::sound::kEntityBreezeShoot, 1.5f, 1.0f);
    }
    static void shoot_stop(T& t, const Row&, void*) {
        if (pose_of(t) == pose::kShooting) Behaviors::set_pose(t, pose::kStanding);
        remember(t, mobs::kMemoryBreezeShootCooldown, kShotRests);
        forget(t, mobs::kMemoryBreezeShoot);
    }

    static bool stuck_can_start(T& t, const Row&, void*) {
        return t.g.is_passenger(t.row) || t.self.in_water || t.g.ents_.effects.has(t.slot, fx::kLevitation);
    }
    static void stuck_start(T& t, const Row&, void*) { remember(t, mobs::kMemoryBreezeShoot, kShootsAfterSlide); }

    // ---- Slide

    static bool slide_can_start(T& t, const Row&, void*) {
        return t.self.on_ground && !t.self.in_water && pose_of(t) == pose::kStanding;
    }
    // start: from who is within four blocks (withinInnerCircleRange) to a place away from them that it sees and that is further
    // from them than it is; else - one time in two each - behind them, or towards them to four to eight blocks from where they
    // are.
    static void slide_start(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 enemy = target_of(t);
        if (enemy == kNone) return;
        const double at[3] = {g.ents_.x[enemy], g.ents_.y[enemy], g.ents_.z[enemy]};
        // "target.closerThan(Vec3.atCenterOf(blockPosition()), 4.0, 10.0)"
        const double cx = static_cast<double>(floor_int(t.self.x)) + 0.5 - at[0],
                     cy = static_cast<double>(floor_int(t.self.y)) + 0.5 - at[1],
                     cz = static_cast<double>(floor_int(t.self.z)) + 0.5 - at[2];
        double to[3];
        bool found = false;
        if (cx * cx + cz * cz < 4.0 * 4.0 && std::abs(cy) < 10.0 &&
            ai::default_random_pos_away(Goals::pos_ask(t), 5, 5, at, to) && sees(t, to)) {
            const double dx = at[0] - to[0], dy = at[1] - to[1], dz = at[2] - to[2];
            found = dx * dx + dy * dy + dz * dz > distance_sqr(t, enemy);
        }
        if (!found) {
            if (t.next_int(2) != 0) {  // nextBoolean
                behind(t, enemy, to);
            } else {  // randomPointInMiddleCircle
                const double dx = at[0] - t.self.x, dy = at[1] - t.self.y, dz = at[2] - t.self.z;
                const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
                const double distance = length - (8.0 + t.next_double() * (4.0 - 8.0));  // "Mth.lerp(nextDouble(), 8.0, 4.0)"
                const bool none = length < 9.999999747378752E-6;
                to[0] = t.self.x + (none ? 0.0 : dx / length) * distance,
                to[1] = t.self.y + (none ? 0.0 : dy / length) * distance;
                to[2] = t.self.z + (none ? 0.0 : dz / length) * distance;
            }
        }
        Behaviors::set_walk_target(t, Behaviors::block_tracker(block_at(to)), kSlideSpeed, 1);
    }

    // ---- BreezeAi$SlideToTargetSink

    static void glide_start(T& t, const Row& row, void* state) {
        Behaviors::move_sink_start(t, row, state);
        t.g.mob_play_sound(t.row, gen::sound::kEntityBreezeSlide, 1.0f, 1.0f);
        Behaviors::set_pose(t, pose::kSliding);
    }
    static void glide_stop(T& t, const Row& row, void* state) {
        Behaviors::move_sink_stop(t, row, state);
        Behaviors::set_pose(t, pose::kStanding);
        if (has(t, mobs::kMemoryAttackTarget)) remember(t, mobs::kMemoryBreezeShoot, kShootsAfterSlide);
    }

    // ---- whom it finds, and whom it lets be

    // BreezeAttackEntitySensor.doTick: NearestLivingEntitySensor's - and of those the nearest that is no player in creative mode
    // or a spectator and that it may attack (Sensor.isEntityAttackable).
    static void sense(T& t) {
        Behaviors::sense_living(t);
        const Game& g = t.g;
        if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestLivingEntities))
            for (u32 i = 0; i < m->v.list.count; ++i) {
                const u32 who = g.ents_.resolve(m->v.list.items[i]);
                if (who == kNone) continue;
                if (who < g.players_.size() && (g.players_[who].spectator() || g.players_[who].instabuild())) continue;
                if (!Behaviors::attackable(t, who)) continue;
                return ai::set_entity(*t.brain, *t.def, mobs::kMemoryNearestAttackable, m->v.list.items[i]);
            }
        forget(t, mobs::kMemoryNearestAttackable);
    }
    // initIdleActivity's first: "getMemory(NEAREST_ATTACKABLE)"
    static u32 nearest(T& t) {
        const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestAttackable);
        return m ? t.g.ents_.resolve(m->v.entity) : kNone;
    }
    // ...and its second: "getMemory(HURT_BY).map(DamageSource::getEntity).filter(e -> e instanceof LivingEntity)"
    static u32 hurt_by(T& t) {
        const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryHurtBy);
        const u32 who = m && m->v.hurt.by ? t.g.ents_.resolve(m->v.hurt.by) : kNone;
        return who != kNone && t.g.living(who) ? who : kNone;
    }
    // "Sensor.wasEntityAttackableLastNTicks(body, 100).negate()" (Sensor.rememberPositives): it is after one that it may not
    // attack where they are - it does not see them, they are too far off - for a hundred ticks more.
    // "positivesLeft.decrementAndGet() >= 0" (Under nought it is counted no further: it says the same.)
    static bool loses(T& t, u32 target) {
        i32& left = own<BreezeOwn>(t.mind, mobs::kClassBreeze).attackable_left;
        left = Behaviors::attackable(t, target) ? kRemembersAttackable : std::max(left - 1, -1);
        return left < 0;
    }

    // ---- its class

    // customServerAiStep, behind "getBrain().tick(level, this)": BreezeAi.updateActivity - FIGHT, or IDLE.
    static void step(T& t) { ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count}); }
    // playAmbientSound: "level().playLocalSound(...)", which nobody hears of from here.
    static u32 ambient(Game&, u32, const ai::Mind&, u32) { return mobs::kNoSound; }
    // "if (target.is(PLAYER) || target.is(IRON_GOLEM)) return super.canAttack(target); return false"
    static Answer can_attack(const Game& g, u32, u32 target) {
        const u32 type = g.ents_.type[target];
        return type == entity_type::kPlayer || type == entity_type::kIronGolem ? Answer::kSuper : Answer::kNo;
    }
    // "source.getEntity() instanceof Breeze || super.isInvulnerableTo(level, source)"
    static bool invulnerable(const Game& g, u32, const entity::DamageSource& source) {
        if (source.cause == entity::kNoEntity) return false;
        const u32 by = g.ents_.by_slot(source.cause);
        return by != kNone && g.ents_.type[by] == entity_type::kBreeze;
    }
    // causeFallDamage: it is heard to come down - and #fall_damage_immune has it no worse for it.
    static bool fell(Game& g, u32 row, double distance) {
        if (distance > kLandsLoud) g.mob_play_sound(row, gen::sound::kEntityBreezeLand, 1.0f, 1.0f);
        return true;
    }
    // registerDebugValues: "registration.register(DebugSubscriptions.BREEZES, () -> new DebugBreezeInfo(
    // getMemory(ATTACK_TARGET).map(Entity::getId), getMemory(BREEZE_JUMP_TARGET)))"
    static u32 debug(const Game& g, u32, const ai::Mind& m, base::ByteBuf& out) {
        const ai::Brain& b = *brain_of(m);
        const ai::BrainDef& d = brain_def(b.def);
        const ai::Memory* target = ai::memory_of(b, d, mobs::kMemoryAttackTarget);
        const ai::Memory* jump = ai::memory_of(b, d, mobs::kMemoryBreezeJumpTarget);
        const u32 who = target ? g.ents_.resolve(target->v.entity) : kNone;
        const cb::DebugBreeze told{who != kNone, who != kNone ? g.ents_.net_id(who) : 0, jump != nullptr,
                                   jump ? jump->v.pos : BlockPos{}};
        out.commit(told.encode(out.reserve(cb::DebugBreeze::bound())));
        return gen::debug_subscription::kBreezes;
    }
};

using Code = ClassCode<Breeze>;

constinit const ClassHooks kHooksBreeze = {.step = Code::step,
                                           .ambient = Code::ambient,
                                           .can_attack = Code::can_attack,
                                           .invulnerable = Code::invulnerable,
                                           .fell = Code::fell,
                                           .debug = Code::debug};

constinit const BehaviorOps kBehaviorOpsBreezeSlideToTargetSink = {
    Behaviors::move_sink_can_start, Code::glide_start, Behaviors::move_sink_can_still_use,
    Behaviors::move_sink_tick,      Code::glide_stop,  sizeof(MoveToTargetState)};
constinit const BehaviorOps kBehaviorOpsBreezeShoot = {Code::shoot_can_start, Code::shoot_start, Code::shoot_can_still_use,
                                                       Code::shoot_tick,      Code::shoot_stop,  0};
constinit const BehaviorOps kBehaviorOpsBreezeLongJump = {Code::jump_can_start, Code::jump_start, Code::jump_can_still_use,
                                                          Code::jump_tick,      Code::jump_stop,  0};
// (ShootWhenStuck.canStillUse: "return false" - and so says Slide, whose own is Behavior's.)
constinit const BehaviorOps kBehaviorOpsBreezeShootWhenStuck = {
    Code::stuck_can_start, Code::stuck_start, nullptr, nullptr, nullptr, 0};
constinit const BehaviorOps kBehaviorOpsBreezeSlide = {Code::slide_can_start, Code::slide_start, nullptr, nullptr, nullptr, 0};

void kSensorFnBreezeAttackEntitySensor(Game::MobTick& t) { Code::sense(t); }
u32 kFinderFnBreezeNearest(Game::MobTick& t) { return Code::nearest(t); }
u32 kFinderFnBreezeHurtBy(Game::MobTick& t) { return Code::hurt_by(t); }
bool kStopFnBreezeLosesSight(Game::MobTick& t, u32 target) { return Code::loses(t, target); }

}  // namespace server
