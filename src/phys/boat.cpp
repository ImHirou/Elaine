// SPDX-License-Identifier: GPL-3.0-or-later
#include "phys/boat.hpp"

#include <algorithm>
#include <cmath>

#include "proto/entity_codec.hpp"
#include "world/block.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace phys {

namespace {

namespace gp = proto::gen::physics;
using world::Aabb;

i32 floor_i(double v) {  // Mth.floor
    const i32 i = static_cast<i32>(v);
    return v < static_cast<double>(i) ? i - 1 : i;
}
i32 ceil_i(double v) {  // Mth.ceil
    const i32 i = static_cast<i32>(v);
    return v > static_cast<double>(i) ? i + 1 : i;
}

Aabb box_at(const double pos[3]) { return world::entity_box(pos[0], pos[1], pos[2], kBoat.width, kBoat.height); }

// "level.getFluidState(pos)", where it is water, and nothing where it is not: "fluidState.is(FluidTags.WATER)".
world::FluidState water_at(const World& w, i32 x, i32 y, i32 z) {
    const world::FluidState f = world::fluid_of(w.blocks.block(x, y, z));
    return f && world::fluid_family(f) == world::fluid::kWaterFamily ? f : world::FluidState{};
}

// Of a place that is none - no number, or further off than cells are counted - no cell is asked for: the floor of it is not one
// that can be counted from. (Vanilla has no such boat: a command and a tag are held to the level's bounds.)
bool somewhere(const double pos[3]) {
    return std::fabs(pos[0]) < 1.0e9 && std::fabs(pos[1]) < 1.0e9 && std::fabs(pos[2]) < 1.0e9;
}

// isUnderwater: is its top in water? In water that runs, by the first such cell that is met; else in a source. kNone: in none.
BoatStatus is_underwater(const World& w, const Aabb& box) {
    const double max_y = box.max[1] + 0.001;
    const i32 x0 = floor_i(box.min[0]), x1 = ceil_i(box.max[0]);
    const i32 y0 = floor_i(box.max[1]), y1 = ceil_i(max_y);
    const i32 z0 = floor_i(box.min[2]), z1 = ceil_i(box.max[2]);
    bool under = false;
    for (i32 x = x0; x < x1; ++x) {
        for (i32 y = y0; y < y1; ++y) {
            for (i32 z = z0; z < z1; ++z) {
                const world::FluidState f = water_at(w, x, y, z);
                if (!f || !(max_y < static_cast<double>(static_cast<float>(y) + world::fluid_height(w.blocks, f, x, y, z))))
                    continue;
                if (!world::fluid_source(f)) return BoatStatus::kUnderFlowingWater;
                under = true;
            }
        }
    }
    return under ? BoatStatus::kUnderWater : BoatStatus::kNone;
}

// checkInWater: does it reach down into water - and how high that stands, whether it does or not.
bool check_in_water(const World& w, const Aabb& box, double& water_level) {
    const i32 x0 = floor_i(box.min[0]), x1 = ceil_i(box.max[0]);
    const i32 y0 = floor_i(box.min[1]), y1 = ceil_i(box.min[1] + 0.001);
    const i32 z0 = floor_i(box.min[2]), z1 = ceil_i(box.max[2]);
    bool in = false;
    water_level = -1.7976931348623157e308;
    for (i32 x = x0; x < x1; ++x) {
        for (i32 y = y0; y < y1; ++y) {
            for (i32 z = z0; z < z1; ++z) {
                const world::FluidState f = water_at(w, x, y, z);
                if (!f) continue;
                const float height = static_cast<float>(y) + world::fluid_height(w.blocks, f, x, y, z);
                water_level = std::max(static_cast<double>(height), water_level);
                in |= box.min[1] < static_cast<double>(height);
            }
        }
    }
    return in;
}

}  // namespace

float boat_ground_friction(const World& w, const double pos[3]) {
    const Aabb bb = box_at(pos);
    const Aabb box{{bb.min[0], bb.min[1] - 0.001, bb.min[2]}, {bb.max[0], bb.min[1], bb.max[2]}};
    const i32 x0 = floor_i(box.min[0]) - 1, x1 = ceil_i(box.max[0]) + 1;
    const i32 y0 = floor_i(box.min[1]) - 1, y1 = ceil_i(box.max[1]) + 1;
    const i32 z0 = floor_i(box.min[2]) - 1, z1 = ceil_i(box.max[2]) + 1;
    float friction = 0.0f;
    i32 count = 0;
    for (i32 x = x0; x < x1; ++x) {
        for (i32 z = z0; z < z1; ++z) {
            const i32 edges = (x == x0 || x == x1 - 1 ? 1 : 0) + (z == z0 || z == z1 - 1 ? 1 : 0);
            if (edges == 2) continue;
            for (i32 y = y0; y < y1; ++y) {
                if (edges > 0 && (y == y0 || y == y1 - 1)) continue;
                const world::BlockState s = w.blocks.block(x, y, z);
                if (LIKELY(s == world::kAir)) continue;  // (its shape is empty)
                if (world::block_info_of(s).kind == proto::gen::block_kind::kLilyPad) continue;
                if (!world::block_meets(w.blocks, s, x, y, z, box)) continue;
                friction = friction + gp::kMaterials[gp::kState[s] >> gp::kMaterialShift].friction;
                ++count;
            }
        }
    }
    return friction / static_cast<float>(count);
}

float boat_water_above(const World& w, const double pos[3], double last_yd) {
    const Aabb box = box_at(pos);
    const i32 x0 = floor_i(box.min[0]), x1 = ceil_i(box.max[0]);
    // (As far up as the world has water to look for: a fall has no end to its speed here - nothing brakes a boat in the air.)
    const double up = box.max[1] - last_yd;
    const i32 y0 = floor_i(box.max[1]);
    const i32 y1 = ceil_i(std::min(up, static_cast<double>(std::max(w.blocks.max_y() + 2, y0 + 1))));
    const i32 z0 = floor_i(box.min[2]), z1 = ceil_i(box.max[2]);
    for (i32 y = y0; y < y1; ++y) {
        float height = 0.0f;
        for (i32 x = x0; x < x1 && height < 1.0f; ++x) {
            for (i32 z = z0; z < z1 && height < 1.0f; ++z)
                if (const world::FluidState f = water_at(w, x, y, z))
                    height = std::max(height, world::fluid_height(w.blocks, f, x, y, z));
        }
        if (height < 1.0f) return static_cast<float>(y) + height;
    }
    return static_cast<float>(y1 + 1);
}

BoatStatus boat_status(const World& w, const double pos[3], BoatWay& way) {
    if (UNLIKELY(!somewhere(pos))) return BoatStatus::kInAir;
    if (UNLIKELY(w.wet)) {
        const Aabb box = box_at(pos);
        if (const BoatStatus under = is_underwater(w, box); under != BoatStatus::kNone) {
            way.water_level = box.max[1];
            return under;
        }
        if (check_in_water(w, box, way.water_level)) return BoatStatus::kInWater;
    }
    if (w.open) return BoatStatus::kInAir;
    // ("if (friction > 0.0f)": of no block at all it is no number.)
    if (const float friction = boat_ground_friction(w, pos); friction > 0.0f) {
        way.land_friction = friction;
        return BoatStatus::kOnLand;
    }
    return BoatStatus::kInAir;
}

void boat_float(World& w, Motion& m, Body& b, BoatWay& way) {
    double vspeed = b.no_gravity ? -0.0 : -kBoat.gravity;  // -getGravity()
    double buoyancy = 0.0;
    float inv_friction = 0.05f;
    if (UNLIKELY(way.before == BoatStatus::kInAir && way.status != BoatStatus::kInAir && way.status != BoatStatus::kOnLand)) {
        way.water_level = m.pos[1] + static_cast<double>(kBoat.height) * 1.0;  // getY(1.0)
        const double target_y = static_cast<double>(boat_water_above(w, m.pos, way.last_yd) - kBoat.height) + 0.101;
        // "level().noCollision(this, getBoundingBox().move(0.0, targetY - getY(), 0.0))"
        const Aabb there = world::moved(box_at(m.pos), 0.0, target_y - m.pos[1], 0.0);
        const world::Who who{b.fall_distance > 2.5 ? world::Who::kSnowFalling : world::Who::kSnowNone, m.pos[1], true};
        bool free = world::no_collision(w.blocks, there, world::kAskSections, who);
        if (free && w.walls_in) {
            w.scratch.walls.clear();
            w.walls_in(w.level, there, w.mover, w.scratch.walls);
            free = w.scratch.walls.empty();
            w.walled |= !free;
        }
        free = free && !world::border_meets(w.blocks.border(), m.pos[0], m.pos[2], there);
        if (free) {
            m.pos[1] = target_y;
            m.vel[0] = m.vel[0] * 1.0, m.vel[1] = m.vel[1] * 0.0, m.vel[2] = m.vel[2] * 1.0;
            way.last_yd = 0.0;
            // (As far up as its fall took it down: what the tick knew of the sections about it was of where it came to.)
            w.near = world::kAskSections, w.open = false, w.edge = true, w.wet = true;
        }
        way.status = BoatStatus::kInWater;
        return;
    }
    switch (way.status) {
        case BoatStatus::kInWater:
            buoyancy = (way.water_level - m.pos[1]) / static_cast<double>(kBoat.height);
            inv_friction = 0.9f;
            break;
        case BoatStatus::kUnderFlowingWater: vspeed = -7.0E-4, inv_friction = 0.9f; break;
        case BoatStatus::kUnderWater: buoyancy = 0.009999999776482582, inv_friction = 0.45f; break;
        case BoatStatus::kInAir: inv_friction = 0.9f; break;
        case BoatStatus::kOnLand:
            inv_friction = way.land_friction;
            break;  // (halved for a player that steers: its client's to do)
        case BoatStatus::kNone: break;
    }
    const double slows = static_cast<double>(inv_friction);
    m.vel[0] = m.vel[0] * slows, m.vel[1] = m.vel[1] + vspeed, m.vel[2] = m.vel[2] * slows;
    // ("deltaRotation *= invFriction": of nothing. What turns a boat is its rider's client - controlBoat.)
    if (buoyancy > 0.0) m.vel[1] = (m.vel[1] + buoyancy * (kBoat.gravity / 0.65)) * 0.75;
}

void boat_move(World& w, Motion& m, Body& b, BoatWay& way) {
    boat_float(w, m, b, way);
    // checkFallDamage's "lastYd = getDeltaMovement().y", in the middle of the move: before anything it ran into is taken off
    // that, and nothing of one that a cobweb held ("if (stuckSpeedMultiplier.lengthSqr() > 1.0E-7) ...
    // setDeltaMovement(Vec3.ZERO)").
    const double* s = b.stuck;
    way.last_yd = UNLIKELY(s[0] * s[0] + s[1] * s[1] + s[2] * s[2] > 1.0e-7) && !b.no_physics ? 0.0 : m.vel[1];
    move(w, kBoat, m, b, m.vel[0], m.vel[1], m.vel[2]);
}

void boat_fall(const World& w, const Motion& m, Body& b, double dy, bool on_ground) {
    if (on_ground) {
        b.fall_distance = 0;
    } else if (dy < 0 && !(w.wet && water_at(w, floor_i(m.pos[0]), floor_i(m.pos[1]) - 1, floor_i(m.pos[2])))) {
        b.fall_distance = b.fall_distance - static_cast<double>(static_cast<float>(dy));
    }
}

Fate boat_tick(World& w, Motion& m, Body& b, BoatWay& way) {
    look_about(w, kBoat, m, 0.0);
    way.before = way.status;
    way.status = boat_status(w, m.pos, way);
    if (UNLIKELY(shot_base_tick(w, kBoat, m, b) == Fate::kGone)) return Fate::kGone;
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    boat_move(w, m, b, way);
    apply_effects_from_blocks(w, kBoat, m, b, old_pos);
    apply_effects_from_blocks(w, kBoat, m, b, old_pos);
    return Fate::kStays;
}

float boat_clamp_rider(float rider_yaw, float body_yaw) {
    const float delta = proto::wrap_degrees(rider_yaw - body_yaw);
    const float target = std::clamp(delta, -105.0f, 105.0f);
    return (rider_yaw + target) - delta;
}

float clamp_head_to_body(float head_yaw, float body_yaw, float limit) {
    const float delta = proto::wrap_degrees(body_yaw - head_yaw);
    const float target = std::clamp(delta, -limit, limit);
    return (head_yaw + delta) - target;
}

bool paddle_is_heard(float position) {
    constexpr float kTurn = 6.2831855f;
    constexpr double kSoundTime = 0.7853981852531433;  // PADDLE_SOUND_TIME
    return static_cast<double>(std::fmod(position, kTurn)) <= kSoundTime &&
           static_cast<double>(std::fmod(position + kPaddleSpeed, kTurn)) >= kSoundTime;
}

}  // namespace phys
