// SPDX-License-Identifier: GPL-3.0-or-later
// A sulfur cube (server/mobs/mob_sulfur_cube.cpp): what others ask of one - a dispenser, what it splits into -, and how one with
// a block in it is kicked and pushed, which needs no game.
#pragma once

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"
#include "server/mobs/class_hooks.hpp"
#include "worldgen/random.hpp"

namespace server {

// A sulfur cube that holds a block is a ball.
namespace ball {

// Vec3.normalize
inline void normalize(double (&v)[3]) {
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    const bool none = length < 9.999999747378752E-6;
    for (double& c : v) c = none ? 0.0 : c / length;
}

struct Vec2 {
    float x, y;
};
// Vec2.rotate(angleRadians)
inline Vec2 rotated(Vec2 v, double angle) {
    const float cosine = phys::mth_cos(angle), sine = phys::mth_sin(angle);
    return {v.x * cosine - v.y * sine, v.y * cosine + v.x * sine};
}

// What SulfurCube.knockback goes by: who is behind the blow (source.getEntity()), and the cube.
struct Blow {
    double eyes[3], look[3], feet[3];  // getEyePosition(), getLookAngle(), position() of that one
    double at[3], centre[3];           // position(), getBoundingBox().getCenter() of the cube
    float height;                      // getBbHeight()
    float horizontal, vertical;        // knockbackModifier: its block's
    double resistance;                 // KNOCKBACK_RESISTANCE
    double power;                      // knockback(power, ..),
    float damage;                      // ...damage,
    bool from_effect;                  // ...comesFromEffect
};

// SulfurCube.knockback(power, xd, zd, source, damage, comesFromEffect), of what it does to its velocity: how hard it is thrown
// goes by its block and by the damage, and not by `power` (but for an effect's: a quarter of that). It goes further to a side
// than it was struck to it, and what it is struck low makes it fly higher and less far, the other way round what it is struck
// high.
inline void kicked(const Blow& b, double xd, double zd, double (&vel)[3]) {
    double aim[3] = {b.look[0], b.look[1], b.look[2]};  // "source.getEntity().getLookAngle().normalize()"
    normalize(aim);
    // applyHorizontalHitAngleScale(HORIZONTAL_HIT_ANGLE_SCALE, ..): "attackerToTarget = targetCenter.subtract(attackerPosition)
    // .normalize(); angleDiff = (float) Math.atan2(aim.x * to.z - aim.z * to.x, aim.x * to.x + aim.z * to.z); return
    // originalAngle.rotate((double) (angleDiff * horizontalAngleScale))"
    double to[3] = {b.centre[0] - b.eyes[0], b.centre[1] - b.eyes[1], b.centre[2] - b.eyes[2]};
    normalize(to);
    const float aside = static_cast<float>(std::atan2(aim[0] * to[2] - aim[2] * to[0], aim[0] * to[0] + aim[2] * to[2]));
    const Vec2 from = rotated({static_cast<float>(xd), static_cast<float>(zd)}, static_cast<double>(aside * 1.6f));
    // applyVerticalHitAnglePowerTransfer(VERTICAL_HIT_ANGLE_SCALE, ..): "verticalHitAngleFactor = (float) Mth.clampedMap(aim.y,
    // attackerToTargetTop.y, attackerToTargetBottom.y, -1.0, 1.0)", from its middle's half a height up and down
    const double half = static_cast<double>(0.5f * b.height);
    double top[3] = {b.centre[0] - b.eyes[0], (b.centre[1] + half) - b.eyes[1], b.centre[2] - b.eyes[2]};
    double bottom[3] = {b.centre[0] - b.eyes[0], (b.centre[1] + -half) - b.eyes[1], b.centre[2] - b.eyes[2]};
    normalize(top), normalize(bottom);
    const double part = (aim[1] - top[1]) / (bottom[1] - top[1]);
    const float low = static_cast<float>(part < 0.0 ? -1.0 : part > 1.0 ? 1.0 : -1.0 + part * 2.0);
    float moved = std::fabs(low * 0.5f);  // transferredPowerRatio
    if (low < 0.0f) moved = -moved;
    const Vec2 hit = {b.horizontal * (1.0f - moved), b.vertical * (1.0f + moved)};
    // applyVerticalPositionAnglePowerRotation(VERTICAL_POSITION_ANGLE_SCALE, ..): turned by how far over or under it who struck
    // it stands - and neither part of it more than the block's own
    const double dx = b.at[0] - b.feet[0], dy = b.at[1] - b.feet[1], dz = b.at[2] - b.feet[2];
    const float above = static_cast<float>(std::atan2(-dy, std::sqrt(dx * dx + dz * dz)));
    Vec2 turned = rotated(hit, static_cast<double>(-above * 0.8f));
    const float most = std::max(b.horizontal > 0.0f ? std::fabs(turned.x) / b.horizontal : 0.0f,
                                b.vertical > 0.0f ? std::fabs(turned.y) / b.vertical : 0.0f);
    if (most > 1.0f) {
        const float by = 1.0f / most;
        turned = {turned.x * by, turned.y * by};
    }
    // "powerMultiplier = Mth.sqrt(damage) * (comesFromEffect ? (float) power * EXTRA_KNOCKBACK_DAMPENING : 1.0f)", what it
    // resists, and "Math.clamp(horizontalPower * 0.4f, -128.0f, 128.0f)" (no more than a client is told of a velocity)
    const float times = static_cast<float>(std::sqrt(static_cast<double>(b.damage))) *
                        (b.from_effect ? static_cast<float>(b.power) * 0.25f : 1.0f);
    const float gives = static_cast<float>(1.0 - b.resistance);
    const auto held = [](float v) { return v < -128.0f ? -128.0f : std::min(v, 128.0f); };
    const float h = held(turned.x * times * gives * 0.4f), v = held(turned.y * times * gives);
    // "horizontalKnockback = new Vec3(xd, 0.0, zd).normalize().scale((double) horizontalPower); setDeltaMovement(deltaMovement.x
    // - horizontalKnockback.x, deltaMovement.y + (double) verticalPower * 1.2, deltaMovement.z - horizontalKnockback.z)" - which
    // lets be what it had, where that is no number.
    double way[3] = {static_cast<double>(from.x), 0.0, static_cast<double>(from.y)};
    normalize(way);
    const double now[3] = {vel[0] - way[0] * static_cast<double>(h), vel[1] + static_cast<double>(v) * 1.2,
                           vel[2] - way[2] * static_cast<double>(h)};
    if (std::isfinite(now[0]) && std::isfinite(now[1]) && std::isfinite(now[2])) std::copy_n(now, 3, vel);
}

// What SulfurCube.playerPush goes by: the player, or what is under all that one sits on (`by`), and the cube.
struct Shove {
    double by[3];     // position()
    float by_height;  // getBbHeight()
    bool rides;       // player.isPassenger()
    double speed;     // player.getKnownSpeed().length()
    double at[3];
    float height;
    bool on_ground;
    double resistance;  // KNOCKBACK_RESISTANCE
};
// SulfurCube.playerPush: whoever comes within PUSH_DISTANCE_THRESHOLD of its middle, and is no higher than it, pushes it on,
// twice as fast as they come times a share of it (PLAYER_PUSH_SPEED_SCALE_MULTIPLIER, VEHICLE_PUSH_SPEED_SCALE_MULTIPLIER), and
// no faster than half a block a tick (MAX_PLAYER_PUSH_SPEED). False: they do not touch it. `add`: what its velocity has on top by
// it.
inline bool shoved(const Shove& s, double (&add)[3]) {
    double way[3] = {s.at[0] - s.by[0], 0.0, s.at[2] - s.by[2]};
    if (!(std::sqrt(way[0] * way[0] + way[2] * way[2]) < 1.2999999523162842)) return false;
    if (s.by[1] > s.at[1] + static_cast<double>(s.height) || s.by[1] + static_cast<double>(s.by_height) <= s.at[1]) return false;
    const double gives = std::max(0.0, 1.0 - s.resistance);
    normalize(way);
    const double comes = s.speed * 2.0 * static_cast<double>(s.rides ? 0.16f : 0.3f);
    const double speed = comes < 0.0 ? 0.0 : std::min(comes, 0.5);
    add[0] = way[0] * gives * speed;
    add[1] = (s.on_ground ? gives * 0.30000001192092896 : 0.0) * speed;  // VERTICAL_PUSH_MULTIPLIER
    add[2] = way[2] * gives * speed;
    return true;
}

// Mth.wrapDegrees90: how far a yaw is past the nearest quarter of a turn.
inline float past_quarter(float angle) {
    float past = std::fmod(angle, 90.0f);
    if (past >= 45.0f) past = past - 90.0f;
    if (past < -45.0f) past = past + 90.0f;
    return past;
}

// How much whoever touches it is hurt (SulfurCubeArchetype.ContactDamage).
// FloatProvider.sample(random)
// (`dice`: its random's nextFloat and nextDouble.)
template <class Dice>
float sample(Dice&& dice, const mobs::sulfur_cube::Touch& touch) {
    const float (&v)[4] = touch.amount;
    switch (touch.kind) {
        case mobs::sulfur_cube::kAlways: break;
        case mobs::sulfur_cube::kUniform: return dice.next_float() * (v[1] - v[0]) + v[0];  // Mth.randomBetween
        case mobs::sulfur_cube::kClampedNormal: {  // "Math.clamp(Mth.normal(random, mean, deviation), min, max)"
            const float drawn = v[0] + static_cast<float>(worldgen::Gaussian{}.draw(dice)) * v[1];
            return drawn < v[2] ? v[2] : std::min(drawn, v[3]);
        }
        case mobs::sulfur_cube::kTrapezoid: {
            const float range = v[1] - v[0], begins = (range - v[2]) / 2.0f, ends = range - begins;
            const float first = dice.next_float() * ends;
            return v[0] + first + dice.next_float() * begins;
        }
    }
    return v[0];
}

}  // namespace ball

struct SulfurCube;
template <>
struct ClassCode<SulfurCube> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;
    using Archetype = mobs::sulfur_cube::Archetype;

    // ---- the block in it
    static bool has_block(const Game& g, u32 row);                         // hasBodyItem
    static const Archetype& made_of(const Game& g, u32 row);               // ...and what it makes of it, as its last tick had it
    static bool swallows(Game& g, u32 row, const item::ItemStack& stack);  // equipItem: false, it takes none of `stack`
    static bool shears_ready(const Game& g, u32 row);                      // readyForShearing
    static void shear(Game& g, u32 row);
    // EquipSulfurCubeDispenseBehavior.execute, IgniteDispenseBehavior.tryIgniteExplosiveEntities: of the cubes in the block
    // before a dispenser the first that takes one of `stack`, or that can blow up. False: there is none - or it was not lit.
    static bool feed(Game& g, proto::BlockPos at, const item::ItemStack& stack);
    static bool light(Game& g, proto::BlockPos at);
    // onChangedBlock, of one that has come down from a fall (LivingEntity.checkFallDamage). Its row may be another behind it, or
    // none.
    static void lands(Game& g, u32 row);
    // ---- its fuse
    static bool primed(const Game& g, u32 row);          // isPrimed
    static bool can_explode(const Game& g, u32 row);     // canExplode
    static bool prime(Game& g, u32 row, bool imminent);  // primeTime: true, it is lit now
    // setSize(size, true), of its class: one of size one is a young one.
    static void set_size(Game& g, u32 row, i32 size);

    // ---- its hooks
    static bool before(Game& g, u32 slot, u32& row, ai::Mind& m);
    static void step(T& t);
    static void move_control(T& t);
    static void look_control(T& t);
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m);
    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource& source, bool death, u32 sound);
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage);
    static bool knockback(Game& g, u32 row, double& power, double& xd, double& zd, const Game::Thrown& by);
    static bool spear_proof(const Game& g, u32 row);
    static bool freezes(const Game& g, u32 row);
    static bool persists(const Game& g, u32 row);
    static void touched(Game& g, u32 row, u32 pi);
    static void pushes(Game& g, u32 row, u32 other);
    static void made(Game& g, ai::Mind& m);
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason);
    static void body(const Game& g, u32 row, phys::Kind& k);
    static void aged(Game& g, u32 row, bool was_baby);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used);
    static bool picks_up(const Game& g, u32 row);
    static Answer can_hold(const Game& g, u32 row, const item::ItemStack& stack);
    static bool pick_up(Game& g, u32 slot, u32 item);
    static Answer dispenser_slot(const Game& g, u32 row, u32 slot);
    static Answer can_use_slot(const Game& g, u32 row, u32 slot);
    static void equipped(Game& g, u32 row, const item::ItemStack* before, const item::ItemStack* now);

    // ---- its goals
    static bool lured_can_use(T& t, const Row& row, void* state);
    static void lured_stop(T& t, const Row& row, void* state);
    static void lured_tick(T& t, const Row& row, void* state);
    static bool seeks_can_use(T& t, const Row& row, void* state);
    static void seeks_tick(T& t, const Row& row, void* state);

  private:
    static bool young(const Game& g, u32 row);
    static void burns(Game& g, u32 row, u32 whom);
    static void goes_off(Game& g, u32 slot);
    static bool drop_block(Game& g, u32 row, item::ItemStack block);  // false: there was nothing of it to lie there
    static void acts(Game& g, u32 row, bool put_in, u32 had);
    static bool goes(Game& g, u32& row, ai::Mind& m);
};
using SulfurCubeCode = ClassCode<SulfurCube>;

}  // namespace server
