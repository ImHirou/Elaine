// SPDX-License-Identifier: GPL-3.0-or-later
#include "phys/minecart.hpp"

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"
#include "world/rail.hpp"

namespace phys {

namespace {

using world::BlockState;
namespace rail = world::rail;

i32 floor_i(double v) {  // Mth.floor, of a place that may be any number
    if (UNLIKELY(!(std::fabs(v) < 2147483648.0))) return v > 0.0 ? 2147483647 : v < 0.0 ? -2147483647 - 1 : 0;
    return static_cast<i32>(std::floor(v));
}
double clamp(double v, double lo, double hi) { return v < lo ? lo : std::min(v, hi); }  // Math.clamp

struct Vec {
    double x, y, z;
    double horizontal() const { return std::sqrt(x * x + z * z); }  // horizontalDistance
    double horizontal2() const { return x * x + z * z; }            // horizontalDistanceSqr
    double length2() const { return x * x + y * y + z * z; }
    double length() const { return std::sqrt(length2()); }
    Vec plus(double a, double b, double c) const { return {x + a, y + b, z + c}; }
    Vec times(double a, double b, double c) const { return {x * a, y * b, z * c}; }
    Vec scaled(double s) const { return times(s, s, s); }
    Vec normal() const {  // normalize
        const double dist = length();
        if (dist < 9.999999747378752e-6) return {0, 0, 0};
        return {x / dist, y / dist, z / dist};
    }
};
Vec vel_of(const Motion& m) { return {m.vel[0], m.vel[1], m.vel[2]}; }
// Entity.setDeltaMovement: "if (deltaMovement.isFinite())".
void set_vel(Motion& m, const Vec& v) {
    if (LIKELY(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z))) m.vel[0] = v.x, m.vel[1] = v.y, m.vel[2] = v.z;
}
void set_pos(Motion& m, double x, double y, double z) { m.pos[0] = x, m.pos[1] = y, m.pos[2] = z; }

// AbstractMinecart.EXITS: the two ends of a rail, by its shape; a slope's lower one is a block down.
struct Exits {
    i8 a[3], b[3];
};
constexpr Exits kExits[10] = {
    {{0, 0, -1}, {0, 0, 1}},   // NORTH_SOUTH
    {{-1, 0, 0}, {1, 0, 0}},   // EAST_WEST
    {{-1, -1, 0}, {1, 0, 0}},  // ASCENDING_EAST
    {{-1, 0, 0}, {1, -1, 0}},  // ASCENDING_WEST
    {{0, 0, -1}, {0, -1, 1}},  // ASCENDING_NORTH
    {{0, -1, -1}, {0, 0, 1}},  // ASCENDING_SOUTH
    {{0, 0, 1}, {1, 0, 0}},    // SOUTH_EAST
    {{0, 0, 1}, {-1, 0, 0}},   // SOUTH_WEST
    {{0, 0, -1}, {-1, 0, 0}},  // NORTH_WEST
    {{0, 0, -1}, {1, 0, 0}},   // NORTH_EAST
};

// getCurrentBlockPosOrRailBelow, and what is there.
BlockState rail_or_block(const World& w, double x, double y, double z, i32 at[3]) {
    at[0] = floor_i(x), at[1] = floor_i(y), at[2] = floor_i(z);
    if (const BlockState under = w.blocks.block(at[0], at[1] - 1, at[2]); rail::is_rail(under)) {
        at[1] -= 1;
        return under;
    }
    return w.blocks.block(at[0], at[1], at[2]);
}

bool conductor(const World& w, i32 x, i32 y, i32 z) {  // isRedstoneConductor
    return (world::state::kFlags[w.blocks.block(x, y, z)] & world::state::kRedstoneConductor) != 0;
}

// applyEffectsFromBlocks, AbstractMinecart's: "applyEffectsFromBlocks(position(), position()); clearMovementThisTick()". Where it
// is, and none of the way there. Every look is a prick where a cactus is, and what it is in is told of it once a tick here
// (Body::told: the places it was in before a second look are kept, in front).
void look_at_blocks(World& w, const Kind& k, Motion& m, Body& b, CartRun& run) {
    const u8 before = b.told;
    i32 kept[Body::kMaxTold][3];
    for (u32 i = 0; i < before; ++i)
        for (u32 a = 0; a < 3; ++a) kept[i][a] = b.told_at[i][a];
    b.told = 0, b.moves = 0;
    const double here[3] = {m.pos[0], m.pos[1], m.pos[2]};
    apply_effects_from_blocks(w, k, m, b, here);
    if (UNLIKELY(b.hurts & kHurtCactus)) ++run.pricks;
    b.hurts = 0;
    if (LIKELY(before == 0)) return;
    const auto known = [&](const i32 at[3]) {
        for (u32 i = 0; i < before; ++i)
            if (kept[i][0] == at[0] && kept[i][1] == at[1] && kept[i][2] == at[2]) return true;
        return false;
    };
    i32 met[Body::kMaxTold][3];
    u32 n = 0;
    for (u32 i = 0; i < b.told; ++i)
        if (!known(b.told_at[i])) {
            for (u32 a = 0; a < 3; ++a) met[n][a] = b.told_at[i][a];
            ++n;
        }
    b.told = before;
    for (u32 i = 0; i < before; ++i)
        for (u32 a = 0; a < 3; ++a) b.told_at[i][a] = kept[i][a];
    for (u32 i = 0; i < n && b.told < Body::kMaxTold; ++i, ++b.told)
        for (u32 a = 0; a < 3; ++a) b.told_at[b.told][a] = met[i][a];
}

// AbstractMinecart.move, of the old behaviour: "super.move(moverType, delta); applyEffectsFromBlocks()" - which counts a fall of
// no way at all, where it is by now: on the ground it comes down there from as high as it fell before this move - and then
// "updateFallDistanceAndCheckFallDamage(position().y - oldPosition.y, onGround(), ...)", by which it does once more, from as high
// as the move alone took it down.
void cart_move(World& w, const Kind& k, Motion& m, Body& b, CartRun& run, double dx, double dy, double dz) {
    const double from = m.pos[1];
    move(w, k, m, b, dx, dy, dz);
    look_at_blocks(w, k, m, b, run);
    fell(w, k, m, b, m.pos[1] - from);
}

// applyNaturalSlowdown, of its class.
Vec slowed(const Body& b, CartRun& run, Vec v) {
    if (run.sort == CartSort::kHolds) {
        float keep = run.keep;
        if (b.in_water) keep *= 0.95f;
        return v.times(static_cast<double>(keep), 0.0, static_cast<double>(keep));
    }
    if (run.sort == CartSort::kFurnace) {
        const Vec push{run.push[0], run.push[1], run.push[2]};
        if (push.length2() > 1.0e-7) {
            // calculateNewPushAlong: the way it goes, as hard as before
            Vec along = push;
            if (push.horizontal2() > 1.0e-4 && v.horizontal2() > 0.001) {
                // projectedOn: "onto.lengthSqr() == 0.0 ? onto : onto.scale(this.dot(onto)).scale(1.0 / onto.lengthSqr())"
                const double dot = push.x * v.x + push.y * v.y + push.z * v.z;
                along = v.scaled(dot).scaled(1.0 / v.length2()).normal().scaled(push.length());
            }
            run.push[0] = along.x, run.push[1] = along.y, run.push[2] = along.z;
            v = v.times(0.8, 0.0, 0.8).plus(along.x, along.y, along.z);
            if (b.in_water) v = v.scaled(0.1);
        } else {
            v = v.times(0.98, 0.0, 0.98);
        }
    }
    const double kept = run.ridden ? 0.997 : 0.96;  // getSlowdownFactor
    v = v.times(kept, 0.0, kept);
    if (b.in_water) v = v.scaled(0.949999988079071);
    return v;
}

// OldMinecartBehavior.moveAlongTrack.
void move_along_track(World& w, const Kind& k, Motion& m, Body& b, CartRun& run) {
    const i32 px = run.rail[0], py = run.rail[1], pz = run.rail[2];
    const world::BlockInfo& info = world::block_info_of(run.state);
    b.fall_distance = 0;
    double x = m.pos[0], y = m.pos[1], z = m.pos[2];
    double old_pos[3];
    const bool had_pos = cart_pos(w, x, y, z, old_pos);
    y = static_cast<double>(py);
    bool power_track = false, halt_track = false;
    if (world::block_of(run.state) == world::block_of(static_cast<BlockState>(proto::gen::block::kPoweredRail))) {
        power_track = rail::powered(run.state, info);
        halt_track = !power_track;
    }
    double slide = 0.0078125;
    if (b.in_water) slide *= 0.2;
    const u32 shape = rail::shape_of(run.state, info);
    switch (shape) {
        case rail::kAscEast: set_vel(m, vel_of(m).plus(-slide, 0.0, 0.0)), y += 1.0; break;
        case rail::kAscWest: set_vel(m, vel_of(m).plus(slide, 0.0, 0.0)), y += 1.0; break;
        case rail::kAscNorth: set_vel(m, vel_of(m).plus(0.0, 0.0, slide)), y += 1.0; break;
        case rail::kAscSouth: set_vel(m, vel_of(m).plus(0.0, 0.0, -slide)), y += 1.0; break;
        default: break;
    }
    Vec v = vel_of(m);
    const Exits& exits = kExits[shape];
    double xd = static_cast<double>(exits.b[0] - exits.a[0]), zd = static_cast<double>(exits.b[2] - exits.a[2]);
    const double length = std::sqrt(xd * xd + zd * zd);
    const double flip = v.x * xd + v.z * zd;
    if (flip < 0) xd = -xd, zd = -zd;
    const double pow = std::min(2.0, v.horizontal());
    set_vel(m, {pow * xd / length, v.y, pow * zd / length});
    // Who sits in it pushes it off by the keys that are down: only while it hardly moves - and no brake holds it then.
    const Vec intent{run.intent[0], run.intent[1], run.intent[2]};
    if (intent.length2() > 0 && intent.normal().length2() > 0 && vel_of(m).horizontal2() < 0.01) {
        set_vel(m, vel_of(m).plus(intent.x * 0.001, 0.0, intent.z * 0.001));
        halt_track = false;
    }
    if (halt_track) {
        if (vel_of(m).horizontal() < 0.03)
            set_vel(m, {0.0, 0.0, 0.0});
        else
            set_vel(m, vel_of(m).times(0.5, 0.0, 0.5));
    }
    const double x0 = static_cast<double>(px) + 0.5 + static_cast<double>(exits.a[0]) * 0.5;
    const double z0 = static_cast<double>(pz) + 0.5 + static_cast<double>(exits.a[2]) * 0.5;
    const double x1 = static_cast<double>(px) + 0.5 + static_cast<double>(exits.b[0]) * 0.5;
    const double z1 = static_cast<double>(pz) + 0.5 + static_cast<double>(exits.b[2]) * 0.5;
    xd = x1 - x0, zd = z1 - z0;
    double progress;
    if (xd == 0) {
        progress = z - static_cast<double>(pz);
    } else if (zd == 0) {
        progress = x - static_cast<double>(px);
    } else {
        const double xx = x - x0, zz = z - z0;
        progress = (xx * xd + zz * zd) * 2.0;
    }
    x = x0 + xd * progress;
    z = z0 + zd * progress;
    set_pos(m, x, y, z);
    const double scale = run.ridden ? 0.75 : 1.0, most = cart_max_speed(run.sort, b.in_water);
    v = vel_of(m);
    cart_move(w, k, m, b, run, clamp(scale * v.x, -most, most), 0.0, clamp(scale * v.z, -most, most));
    // Over the end of a slope: up with it, or down.
    const auto over = [&](const i8 exit[3]) {
        return exit[1] != 0 && java_sub(floor_i(m.pos[0]), px) == exit[0] && java_sub(floor_i(m.pos[2]), pz) == exit[2];
    };
    if (over(exits.a))
        m.pos[1] = m.pos[1] + static_cast<double>(exits.a[1]);
    else if (over(exits.b))
        m.pos[1] = m.pos[1] + static_cast<double>(exits.b[1]);
    set_vel(m, slowed(b, run, vel_of(m)));
    if (double now[3]; cart_pos(w, m.pos[0], m.pos[1], m.pos[2], now) && had_pos) {
        const double speed = (old_pos[1] - now[1]) * 0.05;
        v = vel_of(m);
        const double other = v.horizontal();
        if (other > 0) set_vel(m, v.times((other + speed) / other, 1.0, (other + speed) / other));
        m.pos[1] = now[1];
    }
    // Into the next block: its way is that one's from here on.
    const i32 xn = floor_i(m.pos[0]), zn = floor_i(m.pos[2]);
    if (xn != px || zn != pz) {
        v = vel_of(m);
        const double other = v.horizontal();
        set_vel(m, {other * static_cast<double>(java_sub(xn, px)), v.y, other * static_cast<double>(java_sub(zn, pz))});
    }
    if (!power_track) return;
    v = vel_of(m);
    const double speed = v.horizontal();
    if (speed > 0.01) {
        set_vel(m, v.plus(v.x / speed * 0.06, 0.0, v.z / speed * 0.06));
        return;
    }
    // From a standstill: away from the block it stands against.
    double dx = v.x, dz = v.z;
    if (shape == rail::kEastWest) {
        if (conductor(w, px - 1, py, pz))
            dx = 0.02;
        else if (conductor(w, px + 1, py, pz))
            dx = -0.02;
    } else if (shape == rail::kNorthSouth) {
        if (conductor(w, px, py, pz - 1))
            dz = 0.02;
        else if (conductor(w, px, py, pz + 1))
            dz = -0.02;
    } else {
        return;
    }
    set_vel(m, {dx, v.y, dz});
}

// AbstractMinecart.comeOffTrack.
void come_off_track(World& w, const Kind& k, Motion& m, Body& b, CartRun& run) {
    const double most = cart_max_speed(run.sort, b.in_water);
    Vec v = vel_of(m);
    set_vel(m, {clamp(v.x, -most, most), v.y, clamp(v.z, -most, most)});
    if (b.on_ground) set_vel(m, vel_of(m).scaled(0.5));
    v = vel_of(m);
    cart_move(w, k, m, b, run, v.x, v.y, v.z);
    if (!b.on_ground) set_vel(m, vel_of(m).scaled(static_cast<double>(0.95f)));  // getAirDrag
}

float wrap(float degrees) {  // Mth.wrapDegrees
    float a = std::fmod(degrees, 360.0f);
    if (a >= 180.0f) a -= 360.0f;
    if (a < -180.0f) a += 360.0f;
    return a;
}

}  // namespace

double cart_max_speed(CartSort sort, bool in_water) {
    const double most = in_water ? 0.2 : 0.4;
    return sort == CartSort::kFurnace ? most * (in_water ? 0.75 : 0.5) : most;
}

void move_intent(u8 keys, float yaw, double out[3]) {
    const auto pair = [&](u8 plus, u8 minus) {
        const bool a = (keys & plus) != 0, b = (keys & minus) != 0;
        return a == b ? 0.0f : a ? 1.0f : -1.0f;
    };
    // Entity.getInputVector((left, 0, forward), 1.0f, yRot)
    Vec input{static_cast<double>(pair(4, 8)), 0.0, static_cast<double>(pair(1, 2))};
    out[0] = out[1] = out[2] = 0.0;
    const double length = input.length2();
    if (length < 1.0e-7) return;
    if (length > 1.0) input = input.normal();
    input = input.scaled(1.0);
    const float sin = mth_sin(static_cast<double>(yaw * 0.017453292f)), cos = mth_cos(static_cast<double>(yaw * 0.017453292f));
    out[0] = input.x * static_cast<double>(cos) - input.z * static_cast<double>(sin);
    out[1] = input.y;
    out[2] = input.z * static_cast<double>(cos) + input.x * static_cast<double>(sin);
}

Fate cart_begin(World& w, const Motion& m) {
    return m.pos[1] < static_cast<double>(w.blocks.min_y() - 64) ? Fate::kGone : Fate::kStays;
}

void cart_run(World& w, Motion& m, Body& b, CartRun& run) {
    const Kind& k = cart_kind(b);
    // (Over the end of a slope it is a block further up or down than its velocity takes it, and a rail puts it on its middle.)
    look_about(w, k, m, 2.0);
    if (!b.no_gravity) set_vel(m, vel_of(m).plus(0.0, -k.gravity, 0.0));  // applyGravity
    run.state = rail_or_block(w, m.pos[0], m.pos[1], m.pos[2], run.rail);
    run.on_rails = rail::is_rail(run.state);
    if (run.on_rails)
        move_along_track(w, kCartOnRails[b.in_water], m, b, run);
    else
        come_off_track(w, k, m, b, run);
}

void cart_settle(World& w, Motion& m, Body& b, CartRun& run, const double from[3], float yaw0, float& yaw, bool& flipped) {
    const Kind& k = cart_kind(b);
    look_about(w, k, m, 0.0);  // (an activator rail has run a command, for all this knows)
    look_at_blocks(w, k, m, b, run);
    // Entity.setYRot: "if (Float.isFinite(yRot))"
    const auto turn = [&](float to) {
        if (std::isfinite(to)) yaw = to;
    };
    const double xd = from[0] - m.pos[0], zd = from[2] - m.pos[2];
    if (xd * xd + zd * zd > 0.001) {
        turn(static_cast<float>(mth_atan2(zd, xd) * 180.0 / 3.141592653589793));
        if (flipped) turn(yaw + 180.0f);
    }
    const double turned = static_cast<double>(wrap(yaw - yaw0));
    if (turned < -170.0 || turned >= 170.0) {
        turn(yaw + 180.0f);
        flipped = !flipped;
    }
    turn(std::fmod(yaw, 360.0f));
}

void cart_end(World& w, Motion& m, Body& b) {
    const Kind& k = cart_kind(b);
    look_about(w, k, m, 0.0);
    touch_fluids(w, k, m, b);
    if (UNLIKELY(is_in_lava(b))) {
        lava_ignite(k, b);
        if (!b.fire_immune && b.lava_hurts != 0xFFFF) ++b.lava_hurts;
        b.fall_distance = b.fall_distance * 0.5;
    }
    b.first_tick = false;
}

bool cart_push(const double cart[3], const double other[3], double& xa, double& za) {
    xa = other[0] - cart[0], za = other[2] - cart[2];
    double dd = xa * xa + za * za;
    if (!(dd >= 9.999999747378752e-5)) return false;
    dd = std::sqrt(dd);
    xa = xa / dd, za = za / dd;
    double pow = 1.0 / dd;
    if (pow > 1.0) pow = 1.0;
    xa = xa * pow, za = za * pow;
    xa = xa * 0.10000000149011612, za = za * 0.10000000149011612;
    xa = xa * 0.5, za = za * 0.5;
    return true;
}

bool cart_push_cart(CartPush& cart, CartPush& other) {
    double xa, za;
    if (!cart_push(cart.pos, other.pos, xa, za)) return false;
    const Vec dir = Vec{other.pos[0] - cart.pos[0], 0.0, other.pos[2] - cart.pos[2]}.normal();
    const Vec facing = Vec{static_cast<double>(mth_cos(static_cast<double>(cart.yaw * 0.017453292f))), 0.0,
                           static_cast<double>(mth_sin(static_cast<double>(cart.yaw * 0.017453292f)))}
                           .normal();
    // Beside each other, not one behind the other: nothing.
    const double dot = std::fabs(dir.x * facing.x + dir.y * facing.y + dir.z * facing.z);
    if (dot < 0.800000011920929) return false;
    const Vec mine{cart.vel[0], cart.vel[1], cart.vel[2]}, its{other.vel[0], other.vel[1], other.vel[2]};
    // "setDeltaMovement(movement.multiply(...)); push(x, 0.0, z)": both of them take only what is a number.
    const auto put = [](double (&to)[3], const Vec& v) {
        if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) to[0] = v.x, to[1] = v.y, to[2] = v.z;
    };
    const auto push = [&](double (&to)[3], double x, double z) {
        if (std::isfinite(x) && std::isfinite(z)) put(to, Vec{to[0], to[1], to[2]}.plus(x, 0.0, z));
    };
    if (other.furnace && !cart.furnace) {
        put(cart.vel, mine.times(0.2, 1.0, 0.2));
        push(cart.vel, its.x - xa, its.z - za);
        put(other.vel, its.times(0.95, 1.0, 0.95));
    } else if (!other.furnace && cart.furnace) {
        put(other.vel, its.times(0.2, 1.0, 0.2));
        push(other.vel, mine.x + xa, mine.z + za);
        put(cart.vel, mine.times(0.95, 1.0, 0.95));
    } else {
        const double xdd = (its.x + mine.x) / 2.0, zdd = (its.z + mine.z) / 2.0;
        put(cart.vel, mine.times(0.2, 1.0, 0.2));
        push(cart.vel, xdd - xa, zdd - za);
        put(other.vel, its.times(0.2, 1.0, 0.2));
        push(other.vel, xdd + xa, zdd + za);
    }
    return true;
}

bool cart_pos(const World& w, double x, double y, double z, double out[3]) {
    i32 at[3];
    const BlockState state = rail_or_block(w, x, y, z, at);
    if (!rail::is_rail(state)) return false;
    const Exits& exits = kExits[rail::shape_of(state, world::block_info_of(state))];
    const double x0 = static_cast<double>(at[0]) + 0.5 + static_cast<double>(exits.a[0]) * 0.5;
    const double y0 = static_cast<double>(at[1]) + 0.0625 + static_cast<double>(exits.a[1]) * 0.5;
    const double z0 = static_cast<double>(at[2]) + 0.5 + static_cast<double>(exits.a[2]) * 0.5;
    const double x1 = static_cast<double>(at[0]) + 0.5 + static_cast<double>(exits.b[0]) * 0.5;
    const double y1 = static_cast<double>(at[1]) + 0.0625 + static_cast<double>(exits.b[1]) * 0.5;
    const double z1 = static_cast<double>(at[2]) + 0.5 + static_cast<double>(exits.b[2]) * 0.5;
    const double xd = x1 - x0, yd = (y1 - y0) * 2.0, zd = z1 - z0;
    double progress;
    if (xd == 0) {
        progress = z - static_cast<double>(at[2]);
    } else if (zd == 0) {
        progress = x - static_cast<double>(at[0]);
    } else {
        const double xx = x - x0, zz = z - z0;
        progress = (xx * xd + zz * zd) * 2.0;
    }
    x = x0 + xd * progress;
    y = y0 + yd * progress;
    z = z0 + zd * progress;
    if (yd < 0)
        y += 1.0;
    else if (yd > 0)
        y += 0.5;
    out[0] = x, out[1] = y, out[2] = z;
    return true;
}

}  // namespace phys
