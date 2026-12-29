// SPDX-License-Identifier: GPL-3.0-or-later
#include "phys/physics.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "phys/boat.hpp"
#include "phys/mth.hpp"
#include "world/block.hpp"
#include "world/fluid.hpp"
#include "world/rail.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STEPS_HPP

namespace phys {

namespace {

namespace gp = proto::gen::physics;
namespace gd = proto::gen::damage;
using world::Aabb;
using world::BlockState;

struct BlockXyz {
    i32 x, y, z;
};

ALWAYS_INLINE i32 floor_i(double v) {  // Mth.floor
    const i32 i = static_cast<i32>(v);
    return v < static_cast<double>(i) ? i - 1 : i;
}
ALWAYS_INLINE i32 ceil_i(double v) {  // Mth.ceil
    const i32 i = static_cast<i32>(v);
    return v > static_cast<double>(i) ? i + 1 : i;
}
ALWAYS_INLINE bool mth_equal(double a, double b) { return std::fabs(b - a) < 9.999999747378752e-6; }  // Mth.equal
ALWAYS_INLINE const gp::Material& material(BlockState s) { return gp::kMaterials[gp::kState[s] >> gp::kMaterialShift]; }
ALWAYS_INLINE BlockState block_at(const World& w, BlockXyz p) { return w.open ? world::kAir : w.blocks.block(p.x, p.y, p.z); }

// World::near and open for this tick: what do the sections around the entity hold? "Around" is
// its box, where its velocity can take it in a tick (gravity included) or a step lift it, and
// two blocks more on every side - further than any block a tick reads: the cells beside the box
// it sweeps, the block under its feet.
ALWAYS_INLINE void look_around(World& w, const Kind& k, const Motion& m) {
    const double half = static_cast<double>(k.width / 2.0f), height = static_cast<double>(k.height + k.max_up_step);
    const double rx = std::fabs(m.vel[0]) + half, ry = std::fabs(m.vel[1]) + 0.1, rz = std::fabs(m.vel[2]) + half;
    if (UNLIKELY(!(rx < 64.0 && ry < 64.0 && rz < 64.0))) {  // (or a velocity that is not a number)
        w.near = world::kAskSections;
        w.open = false;
        w.edge = true;
        w.wet = true;
        return;
    }
    // WorldBorder.isInsideCloseToBorder asks no further from the border than twice as far as the box of a move is wide, and no
    // less than two blocks: here for as far as the tick takes it, and what may push it on its way.
    w.edge = UNLIKELY(std::fabs(w.blocks.border().distance(m.pos[0], m.pos[2])) < 4.0 * std::max(rx, rz) + 6.0);
    w.near = w.blocks.holds(floor_i(m.pos[0] - rx) - 2, floor_i(m.pos[1] - ry) - 2, floor_i(m.pos[2] - rz) - 2,
                            floor_i(m.pos[0] + rx) + 2, floor_i(m.pos[1] + height + ry) + 2, floor_i(m.pos[2] + rz) + 2);
    w.open = !(w.near & world::Dimension::kBlocks) && !w.edge;
    w.wet = (w.near & world::Dimension::kFluids) != 0;
}
ALWAYS_INLINE Aabb box_of(const Kind& k, const double pos[3]) {
    return world::entity_box(pos[0], pos[1] - k.box_down, pos[2], k.width, k.height);
}

// World::walls_in: the boxes of who is a wall in `area`. (Only where there is anybody of the sort: the caller has asked.)
NOINLINE std::span<const Aabb> walls_about(World& w, const Aabb& area) {
    std::vector<Aabb>& walls = w.scratch.walls;
    walls.clear();
    w.walls_in(w.level, area, w.mover, walls);
    w.walled |= !walls.empty();
    return walls;
}
// "!getEntityCollisions(entity, box).isEmpty()": what Level.noCollision asks beside the blocks.
ALWAYS_INLINE bool wall_in(World& w, const Aabb& box) { return UNLIKELY(w.walls_in != nullptr) && !walls_about(w, box).empty(); }
// ...and "noBorderCollision(entity, box)", of an entity that asks for itself (`m`: where it is). Nobody in particular - a box
// alone - has no border.
ALWAYS_INLINE bool wall_in(World& w, const Motion& m, const Aabb& box) {
    return wall_in(w, box) || (UNLIKELY(w.edge) && world::border_meets(w.blocks.border(), m.pos[0], m.pos[2], box));
}

// Entity.getOnPos(offset): the block `offset` below the feet, in the column of the block the
// entity is known to stand on if there is one. A fence or wall it stands on is that block
// itself: they are taller than their cell.
BlockXyz on_pos(const World& w, const Motion& m, const Body& b, float offset) {
    if (b.has_support) {
        const BlockXyz support{b.support[0], b.support[1], b.support[2]};
        if (offset > 1.0e-5f) {
            const u8 flags = gp::kTagged[block_at(w, support)];
            if ((static_cast<double>(offset) <= 0.5 && (flags & gp::kFence)) || (flags & gp::kWallOrGate)) return support;
            return {support.x, floor_i(m.pos[1] - static_cast<double>(offset)), support.z};
        }
        return support;
    }
    return {floor_i(m.pos[0]), floor_i(m.pos[1] - static_cast<double>(offset)), floor_i(m.pos[2])};
}

// CollisionContext.of(entity), of what a block here asks of it: who it is to powder snow, and to lava (world::Who).
ALWAYS_INLINE world::Who who_of(const Kind& k, const Motion& m, const Body& b) {
    if (UNLIKELY(k.lava_walker))
        return {b.fall_distance > 2.5 ? world::Who::kSnowFalling
                : b.leather_boots     ? world::Who::kSnowAbove
                                      : world::Who::kSnowNone,
                m.pos[1], true, false, true};
    if (UNLIKELY(b.fall_distance > 2.5)) return {world::Who::kSnowFalling, m.pos[1], true, k.carefully};
    if (UNLIKELY(k.falling_block)) return {world::Who::kSnowFull, m.pos[1], true};
    if (UNLIKELY(walks_on_snow(k) || b.leather_boots) && !k.carefully) return {world::Who::kSnowAbove, m.pos[1], true};
    return {world::Who::kSnowNone, m.pos[1], true, k.carefully};
}

// Entity.resetFallDistance, of whatever may be a player's body: its keeper hears of it (Body::fall_over).
ALWAYS_INLINE void end_fall(Body& b) {
    b.fall_distance = 0;
    b.fall_over = true;
}

// Entity.checkSupportingBlock: the block it stands on - what a sliver under its feet touches,
// nearest first; looked for where it came from if it slid off an edge this very tick. True: there is one where it is.
bool check_supporting_block(World& w, const Kind& k, const Motion& m, Body& b, bool on_ground, const double* movement) {
    if (!on_ground) {
        b.on_ground_no_blocks = false;
        b.has_support = false;
        return false;
    }
    const Aabb box = box_of(k, m.pos);
    Aabb area{{box.min[0], box.min[1] - 1.0e-6, box.min[2]}, {box.max[0], box.min[1], box.max[2]}};
    i32 found[3];
    bool present =
        !w.open && world::supporting_block(w.blocks, area, m.pos[0], m.pos[1], m.pos[2], found, w.near, who_of(k, m, b));
    const bool stands = present;
    if (present || b.on_ground_no_blocks) {
        b.has_support = present;
    } else if (movement) {
        area = world::moved(area, -movement[0], 0.0, -movement[2]);
        present =
            !w.open && world::supporting_block(w.blocks, area, m.pos[0], m.pos[1], m.pos[2], found, w.near, who_of(k, m, b));
        b.has_support = present;
    }
    if (present) b.support[0] = found[0], b.support[1] = found[1], b.support[2] = found[2];
    b.on_ground_no_blocks = !present;
    return stands;
}

// Entity.getBlockSpeedFactor: the block it is in, or else the one it stands on (soul sand, honey) -
// but in water (the block: not water in something), and in a bubble column, that block's alone.
float block_speed_factor(const World& w, const Kind& k, const Motion& m, const Body& b) {
    const BlockState here = block_at(w, {floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])});
    if (UNLIKELY(k.on_wheels) && world::rail::is_rail(here)) return 1.0f;
    const gp::Material& in = material(here);
    if (static_cast<double>(in.speed_factor) != 1.0 || (in.flags & gp::kOwnSpeedFactor)) return in.speed_factor;
    return material(block_at(w, on_pos(w, m, b, k.below_offset))).speed_factor;
}

// Vec3.normalize: nothing, for what is shorter than 1e-5.
ALWAYS_INLINE void normalize(double v[3]) {
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (length < 9.999999747378752e-6) {
        v[0] = v[1] = v[2] = 0.0;
        return;
    }
    v[0] = v[0] / length, v[1] = v[1] / length, v[2] = v[2] / length;
}

// Entity.updateFluidInteraction, with EntityFluidInteraction.update inside it: the cells the
// entity's box is in (a thousandth less on every side) are asked for their fluid, and of each
// fluid - water, lava: a Tracker each - how high it stands over the entity's feet is kept; one that carries
// the entity adds up which way each of its cells runs (FlowingFluid.getFlow), weaker where the
// entity is less than 0.4 deep - by the depth known so far, so the order of the cells is
// vanilla's: x, then y, then z. Then the entity has come into water or not (onEnterFluid), and the
// currents push it (applyCurrentsTo), all of them at once: each by its fluid's own strength, whatever the sum
// (CurrentAccumulator.getImpulse) - but not at all for a sum of next to nothing, and what is to go on
// all but still is pushed by 0.0045 at least. True if any fluid was there.
bool update_fluids(World& w, const Kind& k, Motion& m, Body& b, u8 when = kSplashedAfter) {
    enum : u32 { kWater, kLava };
    static_assert(world::fluid::kWaterFamily == kWater && world::fluid::kLavaFamily == kLava);
    struct Current {
        double sum[3] = {0, 0, 0};
        u32 count = 0;
    } current[2];
    double height[2] = {0, 0};
    bool any = false, eyes[2] = {false, false};
    // Tracker.reset: what it was in is followed for one look more, and pushes by nothing then.
    const bool was_in = b.water_height > 0 || b.lava_height > 0;
    b.touched_water = false;
    // (What stands nowhere is in no fluid: the cells of a box that is no number, or further off than cells are counted, would be
    // all there are - the floor of a NaN is INT_MIN, and one less than its ceiling INT_MAX. Vanilla's are none.)
    const auto somewhere = [](double v) { return std::fabs(v) < 1.0E9; };
    // isPushedByFluid (a drowned's: "!isSwimming()")
    const bool carried = k.pushed_by_fluid && !(UNLIKELY(b.swimming) && k.water_travel == gp::kWaterSwims);
    if (UNLIKELY(w.wet) && LIKELY(somewhere(m.pos[0]) && somewhere(m.pos[1]) && somewhere(m.pos[2]))) {
        const Aabb whole = box_of(k, m.pos);
        Aabb box = world::inflated(whole, -0.001, -0.001, -0.001);  // Entity.getFluidInteractionBox
        box.min[1] = std::max(box.min[1], w.fluid_from);
        const i32 x0 = floor_i(box.min[0]), y0 = floor_i(box.min[1]), z0 = floor_i(box.min[2]);
        // ("boatBox.maxY < passengerBox.maxY", or the box is null, and no cell is looked at.)
        const i32 y1 = LIKELY(w.fluid_from < box.max[1]) ? ceil_i(box.max[1]) - 1 : y0 - 1;
        const i32 x1 = ceil_i(box.max[0]) - 1, z1 = ceil_i(box.max[2]) - 1;
        const double feet = whole.min[1];
        const i32 eye_x = floor_i(m.pos[0]), eye_z = floor_i(m.pos[2]);
        const double eye_y = m.pos[1] + static_cast<double>(k.eye_height);
        for (i32 x = x0; x <= x1; ++x) {
            for (i32 y = y0; y <= y1; ++y) {
                for (i32 z = z0; z <= z1; ++z) {
                    const world::FluidState f = world::fluid_of(w.blocks.block(x, y, z));
                    if (LIKELY(!f)) continue;
                    const float stands = world::fluid_height(w.blocks, f, x, y, z);
                    const double top = static_cast<double>(y) + static_cast<double>(stands);
                    if (top < box.min[1]) continue;
                    any = true;
                    const u32 fluid = world::fluid_family(f);
                    // Tracker.eyesInside: the cell its eyes are in, up to where the fluid
                    // stands for a camera (FluidState.getHeightForCamera: all of the cell, for a
                    // source under something whole).
                    if ((k.living || k.eyes) && x == eye_x && z == eye_z && !(eye_y < static_cast<double>(y))) {
                        const float camera =
                            world::fluid_source(f) && world::face_sturdy(w.blocks.block(x, y + 1, z), world::kDown) ? 1.0f
                                                                                                                    : stands;
                        if (!(eye_y > static_cast<double>(y) + static_cast<double>(camera))) eyes[fluid] = true;
                    }
                    const double deep = height[fluid] = std::max(top - feet, height[fluid]);
                    if (!carried) continue;
                    double flow[3];
                    world::fluid_flow(w.blocks, f, x, y, z, flow);
                    Current& c = current[fluid];
                    if (deep < 0.4) flow[0] = flow[0] * deep, flow[1] = flow[1] * deep, flow[2] = flow[2] * deep;
                    c.sum[0] = c.sum[0] + flow[0], c.sum[1] = c.sum[1] + flow[1], c.sum[2] = c.sum[2] + flow[2];
                    ++c.count;
                }
            }
        }
    }
    b.eyes_in_water = eyes[kWater], b.eyes_in_lava = eyes[kLava];
    b.water_height = height[kWater];
    b.lava_height = height[kLava];
    const bool in_water = b.water_height > 0;
    if (UNLIKELY(in_water) && !b.in_water && !b.first_tick) {
        // onEnterFluid: "if (fluid.is(FluidIds.WATER)) doWaterSplashEffect()" - as loud as it is fast. (What a player steers is
        // as loud as that player is: Game::tick_boat.)
        b.splashed = when;
        b.splash_volume =
            std::min(1.0f, static_cast<float>(std::sqrt(m.vel[0] * m.vel[0] * 0.20000000298023224 + m.vel[1] * m.vel[1] +
                                                        m.vel[2] * m.vel[2] * 0.20000000298023224)) *
                               0.2f);
    }
    b.in_water = in_water;
    // applyCurrentsTo: "if (fluidTrackers.isEmpty()) return".
    if (!carried || LIKELY(!any && !was_in)) return any;
    const double scale[2] = {0.014, w.lava_flow_scale};  // WaterFluid.getFlowScale, LavaFluid's
    double impulse[3] = {0.0, 0.0, 0.0};
    for (const u32 fluid : {u32{kWater}, u32{kLava}}) {
        const Current& c = current[fluid];
        if (c.count == 0) continue;
        if (c.sum[0] * c.sum[0] + c.sum[1] * c.sum[1] + c.sum[2] * c.sum[2] < 9.999999747378752e-6) continue;
        double push[3] = {c.sum[0], c.sum[1], c.sum[2]};
        if (LIKELY(!k.player)) {
            normalize(push);
        } else {  // "accumulatedCurrent.scale(1.0 / (double) currentCount)": a player's is the mean of the cells
            const double share = 1.0 / static_cast<double>(c.count);
            for (double& v : push) v = v * share;
        }
        for (u32 a = 0; a < 3; ++a) impulse[a] = impulse[a] + push[a] * scale[fluid];
    }
    const double x = m.vel[0] + impulse[0], z = m.vel[2] + impulse[2];
    const double strong = std::sqrt(impulse[0] * impulse[0] + impulse[1] * impulse[1] + impulse[2] * impulse[2]);
    if (x * x + z * z < 9.0e-6 && strong > 9.999999747378752e-6 && strong < 0.0045000000000000005) {
        normalize(impulse);
        for (double& v : impulse) v = v * 0.0045000000000000005;
    }
    // Entity.addDeltaMovement: only what is a number
    if (std::isfinite(impulse[0]) && std::isfinite(impulse[1]) && std::isfinite(impulse[2]))
        m.vel[0] = m.vel[0] + impulse[0], m.vel[1] = m.vel[1] + impulse[1], m.vel[2] = m.vel[2] + impulse[2];
    return any;
}

// Entity.isInLava()
ALWAYS_INLINE bool in_lava(const Body& b) { return b.lava_height > 0; }

// Entity.baseTick, what of it is here: the look at the fluids around (and the push of their
// currents), the fire it is on, out of the world, and the first tick over.
ALWAYS_INLINE Fate base_tick(World& w, const Kind& k, Motion& m, Body& b) {
    b.in_powder_snow = false;  // "wasInPowderSnow = isInPowderSnow; isInPowderSnow = false"
    update_fluids(w, k, m, b, kSplashedBefore);
    if (UNLIKELY(k.water_travel == gp::kWaterSwims)) {
        b.swimming = b.wants_to_swim && under_water(b);  // Drowned.updateSwimming
    } else if (UNLIKELY(k.sprints || b.swimming) && !k.player) {
        // Entity.updateSwimming, of a mob that sprints: it begins with its eyes and its feet in what one can swim in
        // (FluidTags.SWIMMABLE), and goes on while it is in any. ("&& !isPassenger()": the game's to say.)
        b.swimming = k.sprints &&
                     (b.swimming ? fluid_height_of(b, world::fluid::kSwimmable) > 0
                                 : eyes_in_fluid(b, world::fluid::kSwimmable) &&
                                       world::swimmable(w.blocks.block(floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2]))));
    }
    if (UNLIKELY(b.fire_ticks > 0)) {
        if (b.fire_immune) {
            b.fire_ticks = 0;  // clearFire
        } else {
            if (b.fire_ticks % 20 == 0 && !in_lava(b)) b.burned = true;  // hurtServer(onFire, 1)
            b.fire_ticks = b.fire_ticks - 1;
        }
    }
    b.shows_fire = b.fire_ticks > 0;  // (lit later in this tick, by lava: seen from the next)
    // checkBelowWorld: what is not alive is gone (Entity.onBelowWorld), what is, is hurt for as
    // long as it falls on (LivingEntity.onBelowWorld).
    if (UNLIKELY(m.pos[1] < static_cast<double>(w.blocks.min_y() - 64))) {
        if (!k.living) return Fate::kGone;
        b.hurts |= kHurtBelowWorld;
    }
    b.first_tick = false;
    return Fate::kStays;
}

// Entity.isInWall: a sliver at the height of its eyes, four fifths as wide as it is, lies in the
// collision shape of a block that suffocates (BlockState.isSuffocating: gp::suffocating).
bool in_wall(const World& w, const Kind& k, const Motion& m, const Body& b) {
    if (b.no_physics || w.open) return false;
    const double half = static_cast<double>(k.width * 0.8f) / 2.0;  // AABB.ofSize(eyes, width, 1.0E-6, width)
    const double eye = m.pos[1] + static_cast<double>(k.eye_height);
    const double lo[3] = {m.pos[0] - half, eye - 1.0e-6 / 2.0, m.pos[2] - half};
    const double hi[3] = {m.pos[0] + half, eye + 1.0e-6 / 2.0, m.pos[2] + half};
    for (i32 x = floor_i(lo[0]); x <= floor_i(hi[0]); ++x) {
        for (i32 y = floor_i(lo[1]); y <= floor_i(hi[1]); ++y) {
            for (i32 z = floor_i(lo[2]); z <= floor_i(hi[2]); ++z) {
                const BlockState s = w.blocks.block(x, y, z);
                if (LIKELY(s == world::kAir) || !gp::suffocating(s)) continue;
                bool dynamic = false;
                const double origin[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
                for (const world::Box& box : world::collision_boxes(s, dynamic)) {
                    bool overlap = true;  // Shapes.joinIsNotEmpty: thinner than 1.0E-7 is nothing
                    for (u32 a = 0; a < 3; ++a)
                        overlap &= std::min(hi[a], origin[a] + box.max[a]) - std::max(lo[a], origin[a] + box.min[a]) > 1.0e-7;
                    if (overlap) return true;
                }
            }
        }
    }
    return false;
}

// Level.containsAnyLiquid: is there a fluid in any cell the box reaches into? (BlockGetter.findBlocksIn)
bool contains_liquid(const World& w, const Aabb& box) {
    if (!w.wet) return false;
    for (i32 x = floor_i(box.min[0]); x <= floor_i(box.max[0]); ++x)
        for (i32 y = floor_i(box.min[1]); y <= floor_i(box.max[1]); ++y)
            for (i32 z = floor_i(box.min[2]); z <= floor_i(box.max[2]); ++z)
                if (world::fluid_of(w.blocks.block(x, y, z))) return true;
    return false;
}

// LivingEntity.getEffectiveGravity, asked while its velocity is `vy`: "isFalling = getDeltaMovement().y
// <= 0; isFalling && hasEffect(SLOW_FALLING) ? Math.min(getGravity(), 0.01) : getGravity()".
inline double effective_gravity(const Kind& k, const Body& b, double vy) {
    const double gravity = b.no_gravity ? 0.0 : k.gravity;
    return UNLIKELY(b.slow_falling) && !(vy > 0) ? std::min(gravity, 0.01) : gravity;
}

// Entity.restituteMovementAfterCollisions: what a collision does to the velocity - gone along
// the axis that hit, unless something bounces: only a block does (slime), from below, and only
// what lands harder than gravity alone would bring it down.
void restitute(World& w, const Kind& k, Motion& m, Body& b, bool x_hit, bool z_hit, const double mv[3]) {
    // "isSuppressingBounce() ? 0.0 : getEntityBounciness()": who sneaks bounces off nothing
    double restitution = UNLIKELY(k.carefully) ? 0.0 : k.bounciness;
    const double cur[3] = {m.vel[0], m.vel[1], m.vel[2]};
    double after[3] = {cur[0], cur[1], cur[2]};
    if (x_hit) after[0] = -cur[0] * restitution;
    if (z_hit) after[2] = -cur[2] * restitution;
    bool bounced = restitution > 0 && (x_hit || z_hit);
    if (b.vertical_collision) {
        const double gravity = effective_gravity(k, b, m.vel[1]);
        if (b.vertical_collision_below) {
            // (The block is only looked up when it is asked: Entity.move reads it for everything
            // that moves - getOnPosLegacy - and nothing but this uses it.)
            if (-cur[1] <= gravity || UNLIKELY(k.carefully)) {
                restitution = 0.0;
            } else if (const BlockState under = block_at(w, on_pos(w, m, b, 0.2f)); gp::kTagged[under] & gp::kSuppressesBounce) {
                restitution = 0.0;
            } else {
                // getBlockBounciness: four fifths of the block's for what is not alive
                const gp::Material& mat = material(under);
                const float block = k.living ? mat.bounce : mat.bounce * 0.8f;
                restitution = std::max(restitution, static_cast<double>(block));
            }
        }
        double gravity_back, drag;
        if (restitution > 0) {
            const double portion = mv[1] / cur[1];
            gravity_back = portion * gravity;
            // Mth.lerp(portion, 1, getAirDrag()): 0.98f, but of a boat and a cart - a living entity's by its air_drag_modifier
            drag = 1.0 +
                   portion * (static_cast<double>(modified_friction(k.air_drag, static_cast<float>(k.air_drag_modifier))) - 1.0);
            bounced = true;
            // What came out of a cobweb and into a ceiling has no velocity to bounce by: that divides by nought, and
            // Entity.setDeltaMovement takes no vector that is not finite - the old one stays.
            if (UNLIKELY(!std::isfinite((gravity_back - cur[1]) * drag))) {
                b.sync_position = true;
                return;
            }
        } else {
            gravity_back = 0;
            drag = 1;
        }
        after[1] = (gravity_back - cur[1]) * drag * restitution;
    }
    if (bounced) b.sync_position = true, b.happened |= kBounced;  // (Block.bounceOn: Game::fall_on)
    m.vel[0] = after[0], m.vel[1] = after[1], m.vel[2] = after[2];
}

// ---------------------------------------------------------------------------- blocks an entity is in

// A small set of block positions.
struct Seen {
    std::vector<u64>& v;
    static u64 key(i32 x, i32 y, i32 z) {
        return (static_cast<u64>(static_cast<u32>(x) & 0x3FFFFFFu) << 38) |
               (static_cast<u64>(static_cast<u32>(z) & 0x3FFFFFFu) << 12) | (static_cast<u32>(y) & 0xFFFu);
    }
    bool add(i32 x, i32 y, i32 z) {  // true if it was not in
        const u64 k = key(x, y, z);
        if (std::find(v.begin(), v.end(), k) != v.end()) return false;
        v.push_back(k);
        return true;
    }
};

// ...and a set of a great many of them: a bit for every block of the region a way leads through, for something so wide that
// going through a list for each would be most of the work. (With a block to spare all round, for the rounding of the way's
// corners: out of 400 000 legs drawn none had a block out of it. One that is would be new each time.)
struct SeenCells {
    std::vector<u64>& bits;
    i32 lo[3];
    u32 size[3];
    SeenCells(std::vector<u64>& room, const Aabb& start, const Aabb& end) : bits(room) {
        for (u32 a = 0; a < 3; ++a) {
            lo[a] = floor_i(std::min(start.min[a], end.min[a])) - 1;
            size[a] = static_cast<u32>(floor_i(std::max(start.max[a], end.max[a])) + 2 - lo[a]);
        }
        bits.assign((usize{size[0]} * size[1] * size[2] + 63) / 64, 0);
    }
    bool add(i32 x, i32 y, i32 z) {
        const u32 dx = static_cast<u32>(x - lo[0]), dy = static_cast<u32>(y - lo[1]), dz = static_cast<u32>(z - lo[2]);
        if (UNLIKELY(dx >= size[0] || dy >= size[1] || dz >= size[2])) return true;
        const usize i = (usize{dy} * size[2] + dz) * size[0] + dx;
        const u64 bit = 1ull << (i & 63);
        if (bits[i >> 6] & bit) return false;
        bits[i >> 6] |= bit;
        return true;
    }
};

// BlockPos.betweenClosed: every block of the box between two corners, x within y within z. The order is
// vanilla's, and counts: what one block does to an entity the next may undo (a column of bubbles that is air
// above in one cell and water in the next).
template <class F>
ALWAYS_INLINE bool each_block(i32 ax, i32 ay, i32 az, i32 bx, i32 by, i32 bz, F&& f) {
    for (i32 z = std::min(az, bz); z <= std::max(az, bz); ++z)
        for (i32 y = std::min(ay, by); y <= std::max(ay, by); ++y)
            for (i32 x = std::min(ax, bx); x <= std::max(ax, bx); ++x)
                if (!f(x, y, z)) return false;
    return true;
}

// BlockPos.betweenCornersInDirection(corners, direction): the same blocks from the corner the way comes from,
// each axis walked the way it leads - y outermost, then the one of x and z it leads along more
// (Direction.axisStepOrder), then the other.
template <class F>
ALWAYS_INLINE bool each_block_along(i32 ax, i32 ay, i32 az, i32 bx, i32 by, i32 bz, const double way[3], F&& f) {
    const i32 lo[3] = {std::min(ax, bx), std::min(ay, by), std::min(az, bz)};
    const i32 hi[3] = {std::max(ax, bx), std::max(ay, by), std::max(az, bz)};
    i32 start[3], step[3];
    for (u32 a = 0; a < 3; ++a) start[a] = way[a] < 0 ? hi[a] : lo[a], step[a] = way[a] < 0 ? -1 : 1;
    const u32 second = std::fabs(way[0]) < std::fabs(way[2]) ? 2u : 0u, third = 2u - second;
    i32 at[3];
    for (i32 i = 0; i <= hi[1] - lo[1]; ++i) {
        at[1] = start[1] + step[1] * i;
        for (i32 j = 0; j <= hi[second] - lo[second]; ++j) {
            at[second] = start[second] + step[second] * j;
            for (i32 k = 0; k <= hi[third] - lo[third]; ++k) {
                at[third] = start[third] + step[third] * k;
                if (!f(at[0], at[1], at[2])) return false;
            }
        }
    }
    return true;
}

// ...and the last of them, whichever corner they were given by: where that walk ends. (`way` null: each_block's.)
std::array<i32, 3> end_of_blocks(const std::array<i32, 3>& a, const std::array<i32, 3>& b, const double* way) {
    std::array<i32, 3> end{};
    for (u32 i = 0; i < 3; ++i) end[i] = way != nullptr && way[i] < 0 ? std::min(a[i], b[i]) : std::max(a[i], b[i]);
    return end;
}
std::array<i32, 3> cell_of(const double at[3]) { return {floor_i(at[0]), floor_i(at[1]), floor_i(at[2])}; }

// AABB.clip(minX .. maxZ, from, to): where the line first enters the box, if it does.
bool clip_box(const double lo[3], const double hi[3], const double from[3], const double to[3], double hit[3]) {
    const double d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    double scale = 1.0;
    bool any = false;
    for (u32 a = 0; a < 3; ++a) {  // getDirection: x, y, z; clipPoint
        const u32 u = (a + 1) % 3, v = (a + 2) % 3;
        double point;
        if (d[a] > 1.0e-7)
            point = lo[a];
        else if (d[a] < -1.0e-7)
            point = hi[a];
        else
            continue;
        const double s = (point - from[a]) / d[a];
        const double pu = from[u] + s * d[u], pv = from[v] + s * d[v];
        if (0 < s && s < scale && lo[u] - 1.0e-7 < pu && pu < hi[u] + 1.0e-7 && lo[v] - 1.0e-7 < pv && pv < hi[v] + 1.0e-7) {
            scale = s;
            any = true;
        }
    }
    if (!any) return false;
    hit[0] = from[0] + scale * d[0], hit[1] = from[1] + scale * d[1], hit[2] = from[2] + scale * d[2];
    return true;
}

// BlockGetter.forEachBlockIntersectedBetween: the blocks a box passes through on its way from
// `from` to `to` (`at_target`: the box where it ends) - those it starts in, those its leading
// corner crosses into on the way, those it ends in. visit(x, y, z, iteration, end) -> false stops. `seen`: a set of blocks with
// nothing in it. `end()`: the last block of those that this one is among - the walk over them has one BlockPos in vanilla, which
// is that one when it is done: who has kept it as it was asked of this block is left with the other (Scratch::walk_ends).
template <class S, class V>
bool blocks_between(const double from[3], const double to[3], const Aabb& at_target, S& seen, V&& visit) {
    const double travel[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    if (travel[0] * travel[0] + travel[1] * travel[1] + travel[2] * travel[2] <
        9.999999439624929e-11) {  // (double) Mth.square(1.0E-5f)
        return each_block(
            floor_i(at_target.min[0]), floor_i(at_target.min[1]), floor_i(at_target.min[2]), floor_i(at_target.max[0]),
            floor_i(at_target.max[1]), floor_i(at_target.max[2]), [&](i32 x, i32 y, i32 z) {
                return visit(x, y, z, 0, [&] { return end_of_blocks(cell_of(at_target.min), cell_of(at_target.max), nullptr); });
            });
    }
    const Aabb at_start = world::moved(at_target, travel[0] * -1.0, travel[1] * -1.0, travel[2] * -1.0);
    if (!each_block_along(floor_i(at_start.min[0]), floor_i(at_start.min[1]), floor_i(at_start.min[2]), floor_i(at_start.max[0]),
                          floor_i(at_start.max[1]), floor_i(at_start.max[2]), travel, [&](i32 x, i32 y, i32 z) {
                              if (!visit(x, y, z, 0,
                                         [&] { return end_of_blocks(cell_of(at_start.min), cell_of(at_start.max), travel); }))
                                  return false;
                              seen.add(x, y, z);
                              return true;
                          }))
        return false;

    // addCollisionsAlongTravel: the box's leading corner, block by block.
    const double size[3] = {at_target.max[0] - at_target.min[0], at_target.max[1] - at_target.min[1],
                            at_target.max[2] - at_target.min[2]};
    // getFurthestCorner
    const double x_dot = std::fabs(1.0 * travel[0] + 0.0 * travel[1] + 0.0 * travel[2]);
    const double y_dot = std::fabs(0.0 * travel[0] + 1.0 * travel[1] + 0.0 * travel[2]);
    const double z_dot = std::fabs(0.0 * travel[0] + 0.0 * travel[1] + 1.0 * travel[2]);
    const i32 xs = travel[0] < 0 ? -1 : 1, ys = travel[1] < 0 ? -1 : 1, zs = travel[2] < 0 ? -1 : 1;
    i32 corner[3];
    if (!(x_dot > y_dot) && !(x_dot > z_dot))
        corner[0] = -xs, corner[1] = -zs, corner[2] = ys;
    else if (!(y_dot > z_dot))
        corner[0] = zs, corner[1] = -ys, corner[2] = -xs;
    else
        corner[0] = -ys, corner[1] = xs, corner[2] = -zs;
    double to_corner[3], from_corner[3];
    for (u32 a = 0; a < 3; ++a) {
        const double centre =
            at_target.min[a] + 0.5 * (at_target.max[a] - at_target.min[a]);  // AABB.getCenter: Mth.lerp(0.5, min, max)
        to_corner[a] = centre + size[a] * 0.5 * static_cast<double>(corner[a]);
        from_corner[a] = to_corner[a] + -travel[a];  // Vec3.subtract
    }
    i32 cell[3] = {floor_i(from_corner[0]), floor_i(from_corner[1]), floor_i(from_corner[2])};
    i32 sign[3];
    double t_delta[3], t[3];
    for (u32 a = 0; a < 3; ++a) {
        sign[a] = travel[a] == 0 ? 0 : travel[a] > 0 ? 1 : -1;  // Mth.sign
        t_delta[a] = sign[a] == 0 ? 1.7976931348623157e308 : static_cast<double>(sign[a]) / travel[a];
        const double frac = from_corner[a] - std::floor(from_corner[a]);  // Mth.frac
        t[a] = t_delta[a] * (sign[a] > 0 ? 1.0 - frac : frac);
    }
    i32 iterations = 0;
    while (t[0] <= 1.0 || t[1] <= 1.0 || t[2] <= 1.0) {
        const u32 a = t[0] < t[1] ? (t[0] < t[2] ? 0u : 2u) : (t[1] < t[2] ? 1u : 2u);
        cell[a] += sign[a];
        t[a] += t_delta[a];
        const double lo[3] = {static_cast<double>(cell[0]), static_cast<double>(cell[1]), static_cast<double>(cell[2])};
        const double hi[3] = {static_cast<double>(cell[0] + 1), static_cast<double>(cell[1] + 1),
                              static_cast<double>(cell[2] + 1)};
        double hit[3];
        if (!clip_box(lo, hi, from_corner, to_corner, hit)) continue;
        ++iterations;
        i32 opposite[3];
        for (u32 k = 0; k < 3; ++k) {
            // Mth.clamp(hit, cell + 1e-5f, cell + 1 - 1e-5f)
            const double low = static_cast<double>(cell[k]) + 9.999999747378752e-6;
            const double high = static_cast<double>(cell[k]) + 1.0 - 9.999999747378752e-6;
            const double clamped = hit[k] < low ? low : std::min(hit[k], high);
            opposite[k] = floor_i(clamped - size[k] * static_cast<double>(corner[k]));
        }
        const i32 now = iterations;
        if (!each_block_along(cell[0], cell[1], cell[2], opposite[0], opposite[1], opposite[2], travel, [&](i32 x, i32 y, i32 z) {
                return !seen.add(x, y, z) || visit(x, y, z, now, [&] {
                    return end_of_blocks({cell[0], cell[1], cell[2]}, {opposite[0], opposite[1], opposite[2]}, travel);
                });
            }))
            return false;
    }
    return each_block_along(floor_i(at_target.min[0]), floor_i(at_target.min[1]), floor_i(at_target.min[2]),
                            floor_i(at_target.max[0]), floor_i(at_target.max[1]), floor_i(at_target.max[2]), travel,
                            [&](i32 x, i32 y, i32 z) {
                                return !seen.add(x, y, z) || visit(x, y, z, iterations + 1, [&] {
                                    return end_of_blocks(cell_of(at_target.min), cell_of(at_target.max), travel);
                                });
                            });
}
// ...with the bits, out of the way of everybody who is narrow.
template <class V>
[[gnu::noinline]] bool blocks_between_wide(const double from[3], const double to[3], const Aabb& at_target,
                                           std::vector<u64>& scratch, V& visit) {
    const Aabb at_start = world::moved(at_target, from[0] - to[0], from[1] - to[1], from[2] - to[2]);
    SeenCells seen{scratch, at_start, at_target};
    return blocks_between(from, to, at_target, seen, visit);
}
// ...with the set that suits who goes: a list, or, of something wide, the bits - as long as it goes no further than anything
// does in a tick, for they are of all that lies between. (The walk of three legs of a tenth of a block, each along an axis: a
// zombie 1.0 us with a list, a camel 3.2 and 1.4 with the bits, a ghast, which is in 125 blocks wherever it is, 26 and 5.)
template <class V>
bool blocks_between(const double from[3], const double to[3], const Aabb& at_target, std::vector<u64>& scratch, V&& visit) {
    constexpr double kWide = 1.5, kFar = 32.0;
    if (UNLIKELY(at_target.max[0] - at_target.min[0] > kWide) && std::fabs(to[0] - from[0]) < kFar &&
        std::fabs(to[1] - from[1]) < kFar && std::fabs(to[2] - from[2]) < kFar)
        return blocks_between_wide(from, to, at_target, scratch, visit);
    scratch.clear();
    Seen seen{scratch};
    return blocks_between(from, to, at_target, seen, visit);
}

// BubbleColumnBlock.entityInside, of an entity that is in the block (isPrecise): under air - `above` has no
// collision shape and no fluid - it is thrown out of the water or pulled under (Entity.onAboveBubbleColumn; its
// splashes are particles), under anything else carried (onInsideBubbleColumn) - and has not fallen. What flies
// is pushed as hard and no speed ends it (Projectile's own two); an arrow in the ground not at all. A boat over one is only
// told so: it rocks, and in the end is thrown or goes down (AbstractBoat.onAboveBubbleColumn, tickBubbleColumn: the game's).
ALWAYS_INLINE void bubble_column(const Kind& k, Motion& m, Body& b, bool down, BlockState above) {
    const bool open = (gp::kState[above] & gp::kShapeMask) == gp::kShapeNone && !world::fluid_of(above);
    if (UNLIKELY(k.bubbles == kBubblesBoat) && open) {
        b.over_bubbles = down ? 2 : 1;
        if (b.bubble_cells != 0xFF) ++b.bubble_cells;
    } else if (LIKELY(k.bubbles == kBubblesEntity || k.bubbles == kBubblesBoat)) {
        if (open) {
            m.vel[1] = down ? std::max(-0.9, m.vel[1] - 0.03) : std::min(1.8, m.vel[1] + 0.1);
        } else {
            m.vel[1] = down ? std::max(-0.3, m.vel[1] - 0.03) : std::min(0.7, m.vel[1] + 0.06);
            end_fall(b);
        }
    } else if (k.bubbles == kBubblesShot) {  // "setDeltaMovement(getDeltaMovement().add(0.0, yd, 0.0))"
        const double yd = open ? (down ? -0.03 : 0.1) : (down ? -0.03 : 0.06);
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + yd, m.vel[2] = m.vel[2] + 0.0;
        if (!open) b.fall_distance = 0;
    }
}

// HoneyBlock.entityInside: what falls along the side of a honey block slides down it slowly. True: it does (isSlidingDown).
bool honey_inside(const Kind& k, Motion& m, Body& b, i32 bx, i32 by, i32 bz) {
    constexpr double kDrag = 0.9800000190734863;
    const auto old_delta_y = [](double y) { return y / kDrag + 0.08; };
    const auto new_delta_y = [](double y) { return (y - 0.08) * kDrag; };
    // isSlidingDown
    if (b.on_ground) return false;
    if (m.pos[1] > static_cast<double>(by) + 0.9375 - 1.0e-7) return false;
    if (!(old_delta_y(m.vel[1]) < -0.08)) return false;
    const double dx = std::fabs(static_cast<double>(bx) + 0.5 - m.pos[0]),
                 dz = std::fabs(static_cast<double>(bz) + 0.5 - m.pos[2]);
    const double overlap = 0.4375 + static_cast<double>(k.width / 2.0f);
    if (!(dx + 1.0e-7 > overlap || dz + 1.0e-7 > overlap)) return false;
    // doSlideMovement
    if (old_delta_y(m.vel[1]) < -0.13) {
        const double factor = -0.05 / old_delta_y(m.vel[1]);
        m.vel[0] = m.vel[0] * factor;
        m.vel[2] = m.vel[2] * factor;
    }
    m.vel[1] = new_delta_y(-0.05);
    end_fall(b);
    return true;
}

// InsideBlockEffectApplier.StepBasedCollector, of what the two fluids do to what is in them:
// LavaFluid.entityInside (LAVA_IGNITE, and Entity.lavaHurt after it), WaterFluid.entityInside
// (EXTINGUISH). The blocks a leg passes are its steps; within a step lava comes before water,
// whichever cell was passed first - so an entity in both ends the tick burning or not by the
// order of the steps, and every block that is not air is one, with a fluid or without.
struct FluidEffects {
    bool counting;  // is there fluid about at all? (Else no step is counted: nothing is collected.)
    i32 ignite;     // how long lava lights it for (Entity.lavaIgnite)
    i32 last_step = -1;
    u32 lava = 0;        // cells of lava in this step
    bool water = false;  // ...and whether one of water
    // PowderSnowBlock.entityInside: FREEZE, and EXTINGUISH with something to do before it - a cell of it in this step.
    bool snow = false;
    // LayeredCauldronBlock.entityInside: EXTINGUISH, with something to do before it as well - a cauldron of water
    // or snow in this step. (Which cells of the two: Body::melt_at.) LavaCauldronBlock's is a cell of lava, and CLEAR_FREEZE.
    bool cauldron = false;
    bool thaw = false;
    u8 melted = 0;  // Body::melted as this step began: what was met since goes only if it is on fire as the step ends
    // BaseFireBlock.entityInside: CLEAR_FREEZE, FIRE_IGNITE, and a hurt behind that for every block of
    // fire in this step - how many (Body::kMaxFireHurts at most), and which of them are soul fire.
    i32 fire_ignite = 0;  // how long a fire lights it for (igniteForSeconds(8))
    u8 fire = 0;
    u16 soul = 0;
    // Whether anything is asked what breaks a fall (Entity.onInsideBlock): something has fallen, or it is a player, who is told.
    bool falls = false;
};
// Entity.isOnFire (Blaze's: "isCharged()")
ALWAYS_INLINE bool on_fire(const Body& b) { return (!b.fire_immune && b.fire_ticks > 0) || UNLIKELY(b.charged); }
// A step's effects, in the order of InsideBlockEffectType: FREEZE, CLEAR_FREEZE, FIRE_IGNITE (with
// the fire's hurts after it), LAVA_IGNITE (with the lava's after it), EXTINGUISH (with what powder
// snow and a cauldron do before it).
ALWAYS_INLINE void flush(const World& w, const Kind& k, FluidEffects& fx, Body& b) {
    if (fx.snow) {
        b.in_powder_snow = true;  // setIsInPowderSnow(true); the tick of frost is its keeper's to count
        // freezeForTicks: "if (canFreeze())", which what is on fire cannot (Entity.canFreeze: "!isOnFire()").
        if (!on_fire(b) && b.freezes != 0xFF) ++b.freezes;
    }
    if (fx.thaw) b.ignited = true;  // (clearFreeze, whatever it is immune to)
    if (UNLIKELY(fx.fire)) {
        b.ignited = true;  // Entity.clearFreeze - of what no fire lights, too
        if (!b.fire_immune) {
            // BaseFireBlock.fireIgnite: a fire that is still counting up to nought (a player's twenty ticks)
            // counts one more; one that a player burns with already is fed, a tick or two
            // ("level.getRandom().nextInt(1, 3)"); and from nought on it is lit for eight seconds.
            if (b.fire_ticks < 0)
                b.fire_ticks = b.fire_ticks + 1;
            else if (k.player)
                b.fire_ticks = b.fire_ticks + 1 + static_cast<i32>(w.random_int ? w.random_int(w.level, 2) : 0);
            if (b.fire_ticks >= 0 && b.fire_ticks < fx.fire_ignite) b.fire_ticks = fx.fire_ignite;  // igniteForTicks
        }
        // "runAfter(FIRE_IGNITE, e -> e.hurt(inFire, fireDamage))", once a block: its keeper's to deal.
        for (u32 i = 0; i < fx.fire && b.fire_hurts < Body::kMaxFireHurts; ++i) {
            b.soul_fire = static_cast<u16>(b.soul_fire | ((fx.soul >> i & 1u) << b.fire_hurts));
            ++b.fire_hurts;
        }
        fx.fire = 0, fx.soul = 0;
    }
    if (fx.lava && !b.fire_immune) {
        if (b.fire_ticks < fx.ignite) b.fire_ticks = fx.ignite;  // igniteForTicks
        b.ignited = true;                                        // ...which ends with clearFreeze()
        b.lava_hurts = static_cast<u16>(std::min<u32>(b.lava_hurts + fx.lava, 0xFFFF));
    }
    // "if (e.isOnFire() && ...) level.destroyBlock(pos, false)" of each cell of snow, a cauldron's "handleEntityOnFireInside" -
    // all of a step's, before the fire is out.
    if ((fx.snow || fx.cauldron) && !on_fire(b)) b.melted = fx.melted;
    fx.melted = b.melted;
    if (fx.water || fx.snow || fx.cauldron) b.fire_ticks = std::min(0, b.fire_ticks);  // Entity.clearFire
    fx.lava = 0, fx.water = fx.snow = fx.cauldron = fx.thaw = false;
}
// A cell of powder snow or a cauldron it is in: noted, for as long as it is not known whether it burns (flush).
void note_melt(const World& w, Body& b, i32 x, i32 y, i32 z) {
    Scratch& s = w.scratch;
    if (b.melted < Body::kMaxMelts) {
        b.melt_at[b.melted][0] = x, b.melt_at[b.melted][1] = y, b.melt_at[b.melted][2] = z;
    } else {
        if (s.melts_of != &b) s.melt_past.clear();
        s.melts_of = &b;
        s.melt_past.resize(b.melted - Body::kMaxMelts);  // (what a step without a fire noted is written over)
        s.melt_past.push_back({x, y, z});
    }
    if (b.melted != 0xFF) ++b.melted;
}
ALWAYS_INLINE void advance_step(const World& w, const Kind& k, FluidEffects& fx, Body& b, i32 step) {
    if (fx.last_step == step) return;
    fx.last_step = step;
    flush(w, k, fx, b);
}

// Entity.collidedWithFluid: does the entity's box, on its way from `from` to `to`, meet the
// fluid of the cell (x, y, z), which stands `height` high in it? AABB.collidedAlongVector: the
// way of the box's centre against the fluid's box grown by half the entity's size, less 1e-7.
// (Entity.collidedWithShapeMovingFrom, of one box of the shape.)
bool collided_with_box(const Kind& k, const double from[3], const double to[3], const double cell_lo[3],
                       const double cell_hi[3]) {
    const Aabb at_from = box_of(k, from);
    double centre[3], end[3], lo[3], hi[3];
    for (u32 a = 0; a < 3; ++a) {
        centre[a] = at_from.min[a] + 0.5 * (at_from.max[a] - at_from.min[a]);  // Mth.lerp(0.5, min, max)
        end[a] = centre[a] + (to[a] - from[a]);
        const double grow = (at_from.max[a] - at_from.min[a]) * 0.5 - 1.0e-7;
        lo[a] = cell_lo[a] - grow, hi[a] = cell_hi[a] + grow;
    }
    const auto contains = [&](const double p[3]) {
        return p[0] >= lo[0] && p[0] < hi[0] && p[1] >= lo[1] && p[1] < hi[1] && p[2] >= lo[2] && p[2] < hi[2];
    };
    if (contains(end) || contains(centre)) return true;
    double hit[3];
    return clip_box(lo, hi, centre, end, hit);
}
// ...of a box that is the cell (x, y, z) up to `top`.
bool collided_with_cell(const Kind& k, const double from[3], const double to[3], i32 x, i32 y, i32 z, double top) {
    const double cell_lo[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
    const double cell_hi[3] = {static_cast<double>(x) + 1.0, top, static_cast<double>(z) + 1.0};
    return collided_with_box(k, from, to, cell_lo, cell_hi);
}
// ...of a cauldron with something in it (LayeredCauldronBlock.FILLED_SHAPES, LavaCauldronBlock.FILLED_SHAPE:
// AbstractCauldronBlock.SHAPE or'ed with what it holds, a column twelve wide from its floor at four to `top`), in
// sixteenths: the floor and what stands on it as one slab, the four walls over that, the two boxes of each leg.
bool collided_with_cauldron(const Kind& k, const double from[3], const double to[3], i32 x, i32 y, i32 z, i32 top) {
    static constexpr u8 kBoxes[12][6] = {{0, 4, 0, 2, 16, 16},   {14, 4, 0, 16, 16, 16}, {0, 4, 0, 16, 16, 2},
                                         {0, 4, 14, 16, 16, 16}, {0, 0, 0, 4, 3, 2},     {0, 0, 0, 2, 3, 4},
                                         {12, 0, 0, 16, 3, 2},   {14, 0, 0, 16, 3, 4},   {0, 0, 14, 4, 3, 16},
                                         {0, 0, 12, 2, 3, 16},   {12, 0, 14, 16, 3, 16}, {14, 0, 12, 16, 3, 16}};
    const double cell[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
    const auto meets = [&](i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) {
        const double lo[3] = {cell[0] + x0 / 16.0, cell[1] + y0 / 16.0, cell[2] + z0 / 16.0};
        const double hi[3] = {cell[0] + x1 / 16.0, cell[1] + y1 / 16.0, cell[2] + z1 / 16.0};
        return collided_with_box(k, from, to, lo, hi);
    };
    if (meets(0, 3, 0, 16, top, 16)) return true;
    for (const auto& box : kBoxes)
        if (meets(box[0], box[1], box[2], box[3], box[4], box[5])) return true;
    return false;
}
ALWAYS_INLINE bool collided_with_fluid(const Kind& k, const double from[3], const double to[3], i32 x, i32 y, i32 z,
                                       float height) {
    // Fluid.getAABB: the top is a float sum
    return collided_with_cell(k, from, to, x, y, z, static_cast<double>(static_cast<float>(y) + height));
}

// "shape.clip(from, to, pos) != null" of a whole block: does the straight way of an entity's feet lead through it?
// (VoxelShape.clip: not of a way next to none; what begins in it is in it; else AABB.clip.)
bool leads_through(const double from[3], const double to[3], i32 x, i32 y, i32 z) {
    const double d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 1.0e-7) return false;
    const double lo[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
    const double hi[3] = {lo[0] + 1.0, lo[1] + 1.0, lo[2] + 1.0};
    bool begins = true;
    for (u32 a = 0; a < 3; ++a) {
        const double p = from[a] + d[a] * 0.001;
        begins &= p >= lo[a] && p < hi[a];
    }
    double hit[3];
    return begins || clip_box(lo, hi, from, to, hit);
}
ALWAYS_INLINE bool breaks_falls(BlockState s) { return (gp::kTagged[s] & gp::kFallResetting) != 0; }
// ServerPlayer.isFallDamageResettingPortal
bool portal_breaks_falls(const World& w, BlockState s) {
    namespace blk = proto::gen::block;
    const u32 block = world::block_of(s);
    return block == world::block_of(blk::kEndPortal) || block == world::block_of(blk::kEndGateway) ||
           (w.nether_portals_break_falls && block == world::block_of(blk::kNetherPortal));
}

// Entity.checkInsideBlocks(from, to, ...) for one straight leg: every block the box passes
// through that is not air is told (BlockState.entityInside), once a tick, and so is the fluid
// in it, if the box met that. Returns the iterations it took, plus one.
i32 check_inside_leg(World& w, const Kind& k, Motion& m, Body& b, const double from[3], const double to[3], i32 max_iterations,
                     Seen& told, FluidEffects& fx, const double old_pos[3]) {
    // (deflate(1.0E-5f); the box at the target is what decides `isPrecise` - with a leg of a block or more, which
    // is precise wherever it leads - and a column of bubbles asks for it)
    const Aabb at_target = world::inflated(box_of(k, to), -9.999999747378752e-6, -9.999999747378752e-6, -9.999999747378752e-6);
    const double leg[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const bool moved_far = leg[0] * leg[0] + leg[1] * leg[1] + leg[2] * leg[2] > 0.9999900000002526 * 0.9999900000002526;
    i32 last = 0;
    blocks_between(from, to, at_target, w.scratch.along, [&](i32 x, i32 y, i32 z, i32 iteration, auto&& end) {
        if (iteration >= max_iterations) return false;
        last = iteration;
        const BlockState s = w.blocks.block(x, y, z);  // (not block_at: a movement of last tick may lie outside this tick's air)
        if (LIKELY(s == world::kAir)) return true;
        const u8 inside = material(s).inside;
        // (Every block's getEntityInsideCollisionShape here is the full block - mcgen sees to
        // it that none which holds a fluid, or does something to what is in it, has another -
        // so the box is in every block it is asked about, and each is asked once. But for those below.)
        const bool breaks = UNLIKELY(fx.falls) && breaks_falls(s);
        if (LIKELY(inside == gp::kInsideNone && !fx.counting && !breaks) && LIKELY(!w.names_all)) return true;
        // ...but powder snow's, to what has fallen far: the nine tenths of the block that hold it up
        // (PowderSnowBlock.getEntityInsideCollisionShape: its collision shape for that entity, where it has
        // one). What lands on that is not in the snow yet.
        if (UNLIKELY(inside == gp::kInsidePowderSnow) && b.fall_distance > 2.5 &&
            !collided_with_cell(k, from, to, x, y, z, static_cast<double>(y) + 0.8999999761581421))
            return true;
        // ...and a cauldron's: itself and what it holds, as high as that stands - nine sixteenths at the first
        // level, three more a level; lava fifteen. (LayeredCauldronBlock's one property is its level.)
        const bool cauldron = inside == gp::kInsideCauldron || inside == gp::kInsideLavaCauldron;
        if (UNLIKELY(cauldron) &&
            !collided_with_cauldron(
                k, from, to, x, y, z,
                inside == gp::kInsideLavaCauldron ? 15 : 9 + 3 * static_cast<i32>(s - world::block_info_of(s).first_state)))
            return true;
        // ...and the end portal's: its shape, the slab from six sixteenths up to twelve (EndPortalBlock.SHAPE,
        // "Block.column(16.0, 6.0, 12.0)").
        if (UNLIKELY(s == gp::kEndPortal)) {
            const double lo[3] = {static_cast<double>(x), y + 0.375, static_cast<double>(z)},
                         hi[3] = {x + 1.0, y + 0.75, z + 1.0};
            if (!collided_with_box(k, from, to, lo, hi)) return true;
        }
        if (!told.add(x, y, z)) return true;
        if (w.names_entered && std::find(w.scratch.entered.begin(), w.scratch.entered.end(), s) == w.scratch.entered.end())
            w.scratch.entered.push_back(s);
        if (fx.counting) advance_step(w, k, fx, b, iteration);
        if (inside == gp::kInsideWeb) {  // WebBlock.entityInside: Entity.makeStuckInBlock - what weaves is held less
            if (UNLIKELY(k.wall_climber)) {
                // Spider.makeStuckInBlock: "if (!state.is(Blocks.COBWEB)) super.makeStuckInBlock(...)" - nothing.
            } else if (UNLIKELY(k.never_held)) {
                // (WitherBoss.makeStuckInBlock: nothing at all, here and below.)
            } else if (end_fall(b); UNLIKELY(b.weaving))
                b.stuck[0] = 0.5, b.stuck[1] = 0.25, b.stuck[2] = 0.5;
            else
                b.stuck[0] = 0.25, b.stuck[1] = 0.05000000074505806, b.stuck[2] = 0.25;
        } else if (inside == gp::kInsideHoney) {
            if (honey_inside(k, m, b, x, y, z)) w.slid = true;
        } else if (inside == gp::kInsideCactus) {  // CactusBlock.entityInside: whatever it is (what has no health takes none)
            b.hurts |= kHurtCactus;
            if (b.cacti != 0xFF) ++b.cacti;
        } else if (inside == gp::kInsidePowderSnow) {
            // PowderSnowBlock.entityInside: it holds what is not alive, and what is once its feet
            // are in it; frost and no fire are the step's effects (flush). (Entity.getInBlockState is kept from
            // the tick's first asking only while the entity stays in that block - setPosRaw forgets it with the
            // block position - so it is the block the feet are in now.)
            // (Frostbite.makeStuckInBlock: not of this block.)
            if (LIKELY(!k.never_held && !k.free_in_snow) &&
                (!k.living || material(w.blocks.block(floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2]))).inside ==
                                  gp::kInsidePowderSnow)) {
                end_fall(b);
                b.stuck[0] = 0.8999999761581421, b.stuck[1] = 1.5, b.stuck[2] = 0.8999999761581421;
            }
            fx.snow = true;
            note_melt(w, b, x, y, z);
        } else if (inside == gp::kInsideBubblesUp || inside == gp::kInsideBubblesDown) {
            // BubbleColumnBlock.entityInside, where the entity's box is in the block at the end of this leg
            // (isPrecise: AABB.intersects(BlockPos)): under air it is thrown out of the water or pulled under
            // (Entity.onAboveBubbleColumn; its splashes are particles), under anything else carried
            // (onInsideBubbleColumn) - and has not fallen.
            if (moved_far || (at_target.min[0] < x + 1.0 && at_target.max[0] > x && at_target.min[1] < y + 1.0 &&
                              at_target.max[1] > y && at_target.min[2] < z + 1.0 && at_target.max[2] > z)) {
                bubble_column(k, m, b, inside == gp::kInsideBubblesDown, w.blocks.block(x, y + 1, z));
            }
        } else if (inside == gp::kInsideCauldron) {
            // LayeredCauldronBlock.entityInside: EXTINGUISH - and what burns takes a level of it first (flush).
            fx.cauldron = true;
            note_melt(w, b, x, y, z);
        } else if (inside == gp::kInsideLavaCauldron) {
            // LavaCauldronBlock.entityInside: CLEAR_FREEZE, LAVA_IGNITE, and Entity.lavaHurt after it - a cell of lava.
            fx.thaw = true;
            ++fx.lava;
        } else if (inside == gp::kInsideFire) {
            // BaseFireBlock.entityInside: no frost, a fire, and a burn behind it - the step's effects (flush).
            // (Soul fire, which burns by two: one material with fire, told by its state.)
            if (fx.fire < Body::kMaxFireHurts) {
                fx.soul = static_cast<u16>(fx.soul | (s == gp::kSoulFire ? 1u << fx.fire : 0u));
                ++fx.fire;
            }
        } else if (inside == gp::kInsideWitherRose) {  // WitherRoseBlock.entityInside: what lives withers
            if (k.living) b.hurts |= kInWitherRose;
        } else if (inside == gp::kInsideTold) {  // a plate, a tripwire: the block does something about it (Game::entity_inside)
            w.scratch.walk_ends = end();
            if (b.told < Body::kMaxTold) {
                b.told_at[b.told][0] = x, b.told_at[b.told][1] = y, b.told_at[b.told][2] = z;
                ++b.told;
            } else {
                w.scratch.told_past.push_back({x, y, z});
            }
        } else if (inside == gp::kInsideBerryBush || inside == gp::kInsideBerries) {
            // SweetBerryBushBlock.entityInside: what lives - but a fox, and a bee - is held by it,
            // and pricked by one that has grown if it moved sideways since its tick began (the
            // server's own entities: oldPosition - position).
            if (k.living && k.pricked_by_bushes) {
                if (LIKELY(!k.never_held)) {
                    end_fall(b);
                    b.stuck[0] = 0.800000011920929, b.stuck[1] = 0.75, b.stuck[2] = 0.800000011920929;
                }
                if (inside == gp::kInsideBerries) {
                    const double xs = std::fabs(UNLIKELY(w.known) ? w.known[0] : old_pos[0] - m.pos[0]);
                    const double zs = std::fabs(UNLIKELY(w.known) ? w.known[2] : old_pos[2] - m.pos[2]);
                    if (xs * xs + zs * zs > 0 && (xs >= 0.003000000026077032 || zs >= 0.003000000026077032))
                        b.hurts |= kHurtBerries;
                }
            }
        }
        // Entity.onInsideBlock, behind that: what of #fall_damage_resetting the middle of it goes through ends its fall
        // ("centerInsideBlock"; of all such a block, whatever shape it has to who is in it) - and of a player a portal, wherever
        // that player touches it.
        if (UNLIKELY(breaks) && leads_through(from, to, x, y, z)) end_fall(b);
        if (UNLIKELY(k.player) && inside == gp::kInsideTold && portal_breaks_falls(w, s)) end_fall(b);
        if (const world::FluidState f = world::fluid_of(s);
            UNLIKELY(f) && collided_with_fluid(k, from, to, x, y, z, world::fluid_height(w.blocks, f, x, y, z))) {
            if (world::fluid_family(f) == world::fluid::kLavaFamily) {  // (Fluid.entityInside: its class's)
                ++fx.lava;
            } else {
                fx.water = true;
                b.touched_water = true;  // visitedFluidDuringMovement (which of lava says nothing: getFallDistanceMultiplier)
            }
        }
        return true;
    });
    return last + 1;
}

// Entity.checkInsideBlocks(movements, collector): each movement as the straight legs it is made of, axis by axis where it was one
// that was asked for so. leg(from, to, most) -> the iterations it took and one, of no more than `most`: sixteen a movement, and
// where they are used up, the place it ends in.
template <class Leg>
ALWAYS_INLINE void each_leg(const Movement* movements, u32 count, Leg&& leg) {
    for (u32 i = 0; i < count; ++i) {
        const Movement& mv = movements[i];
        const double delta[3] = {mv.to[0] - mv.from[0], mv.to[1] - mv.from[1], mv.to[2] - mv.from[2]};
        i32 left = 16;
        if (mv.ordered && delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2] > 0) {
            double pos[3] = {mv.from[0], mv.from[1], mv.from[2]};
            const u32 order[3] = {1, mv.z_first ? 2u : 0u, mv.z_first ? 0u : 2u};
            for (const u32 axis : order) {
                if (delta[axis] == 0) continue;
                double to[3];  // Vec3.relative(axis.getPositive(), axisMove)
                for (u32 a = 0; a < 3; ++a) to[a] = pos[a] + delta[axis] * (a == axis ? 1.0 : 0.0);
                left -= leg(pos, to, left);
                pos[0] = to[0], pos[1] = to[1], pos[2] = to[2];
            }
        } else {
            left -= leg(mv.from, mv.to, 16);
        }
        if (left <= 0) leg(mv.to, mv.to, 1);
    }
}

// Entity.applyEffectsFromBlocks(List<Movement>), what of it the blocks do: the one it stands on, the ones it passed.
// `old_pos`: Entity.oldPosition(), where it was when its tick began.
void apply_block_effects(World& w, const Kind& k, Motion& m, Body& b, const Movement* movements, u32 count,
                         const double old_pos[3]) {
    // No block in the dimension does anything to an entity in or on it, and there is no fluid
    // about, nor what would break its fall? (What is left of the method then - a fire that is out is counted as out - changes
    // nothing: nothing here counts a fire below nothing.) (World::near is of one way, the last: one that its thought moved as
    // well, and a player, whose ways its packets say, are asked by the sections, below.)
    const bool falls = UNLIKELY(b.fall_distance != 0) || UNLIKELY(k.player);
    if (LIKELY(!w.blocks.has_entity_blocks() && !w.wet) && LIKELY(!w.names_all) &&
        LIKELY(!falls || (!k.player && count == 1 && !(w.near & world::Dimension::kFallBlocks))))
        return;
    u32 found;
    {
        // ...or none where it has been this tick: the sections that its box touched on the way,
        // with a block to spare all round (the block it stands on is under its feet).
        double lo[3] = {m.pos[0], m.pos[1], m.pos[2]}, hi[3] = {m.pos[0], m.pos[1], m.pos[2]};
        for (u32 i = 0; i < count; ++i) {
            for (u32 a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], std::min(movements[i].from[a], movements[i].to[a]));
                hi[a] = std::max(hi[a], std::max(movements[i].from[a], movements[i].to[a]));
            }
        }
        const double half = static_cast<double>(k.width / 2.0f), height = static_cast<double>(k.height);
        // (Unless it came from far away - a client may say that it stands at the other end of the world: what lies between is
        // then not asked, chunk by chunk of a square; the legs below stop after sixteen blocks.)
        found = ~0u;
        if (LIKELY(hi[0] - lo[0] < 64.0 && hi[2] - lo[2] < 64.0))
            found = w.blocks.holds(floor_i(lo[0] - half) - 1, floor_i(lo[1]) - 2, floor_i(lo[2] - half) - 1,
                                   floor_i(hi[0] + half) + 1, floor_i(hi[1] + height) + 1, floor_i(hi[2] + half) + 1);
        if (!(found &
              (world::Dimension::kEntityBlocks | world::Dimension::kFluids | (falls ? world::Dimension::kFallBlocks : 0u))) &&
            LIKELY(!w.names_all))
            return;
    }
    const bool was_on_fire = !b.fire_immune && b.fire_ticks > 0;  // Entity.isOnFire
    const i32 fire_before = b.fire_ticks;
    if (b.on_ground) {  // Block.stepOn
        const BlockState s = block_at(w, on_pos(w, m, b, 0.2f));
        const u16 flags = material(s).flags;
        if (UNLIKELY(flags & gp::kHotFloor) && k.living && !k.carefully && !k.steps_lightly)
            b.hurts |= kHurtHotFloor;  // MagmaBlock.stepOn
        if (UNLIKELY(flags &
                     gp::kStepTold)) {  // RedStoneOreBlock, SculkSensorBlock.stepOn: whether it minds who sneaks is its own
            const BlockXyz under = on_pos(w, m, b, 0.2f);
            b.stepped = true, b.stepped_at[0] = under.x, b.stepped_at[1] = under.y, b.stepped_at[2] = under.z;
        }
        if (flags & gp::kStepSlime) {  // SlimeBlock.stepOn
            const double abs_y = std::fabs(m.vel[1]);
            if (abs_y < 0.1 && !k.carefully && !k.steps_lightly) {
                const double scale = 0.4 + abs_y * 0.2;
                m.vel[0] = m.vel[0] * scale, m.vel[1] = m.vel[1] * 1.0, m.vel[2] = m.vel[2] * scale;
            }
        }
    }
    // checkInsideBlocks(movements, collector)
    w.scratch.told.clear();
    w.scratch.told_past.clear();
    Seen told{w.scratch.told};
    // lavaIgnite: igniteForSeconds(15.0f), which is igniteForTicks(Mth.floor(15.0f * 20.0f)) - and
    // LivingEntity's igniteForTicks is Mth.ceil((double) ticks * BURNING_TIME) of them.
    // (Steps are counted where a fluid is about, or a block that does something: powder snow's are effects of a step.)
    FluidEffects fx{(found & (world::Dimension::kFluids | world::Dimension::kEntityBlocks)) != 0, ceil_i(300.0 * k.burning_time)};
    fx.melted = b.melted;
    fx.falls = falls;
    fx.fire_ignite = ceil_i(160.0 * k.burning_time);  // BaseFireBlock.fireIgnite: igniteForSeconds(8.0f), likewise
    each_leg(movements, count, [&](const double from[3], const double to[3], i32 most) {
        return check_inside_leg(w, k, m, b, from, to, most, told, fx, old_pos);
    });
    if (!fx.counting) return;
    flush(w, k, fx, b);  // insideEffectCollector.applyAndClear
    // A fire that went out here hisses; and one that is out, and was not lit - or counted up - in
    // this tick, is counted as out: "setRemainingFireTicks(-getFireImmuneTicks())", which is nothing
    // but for a player (Player.getFireImmuneTicks: twenty).
    const bool on_fire = !b.fire_immune && b.fire_ticks > 0;
    if (was_on_fire && !on_fire) b.extinguished = true;
    if (!on_fire && !(b.fire_ticks > fire_before)) b.fire_ticks = k.player ? -20 : 0;
}

// Entity.isInRain: rain falls where its feet are, or where the top of its box is.
bool in_rain(const World& w, const Kind& k, const Motion& m) {
    const i32 x = floor_i(m.pos[0]), z = floor_i(m.pos[2]);
    return w.rains_at(w.level, x, floor_i(m.pos[1]), z) || w.rains_at(w.level, x, floor_i(box_of(k, m.pos).max[1]), z);
}

// checkFallDamage: it is on the ground after the way that was counted, or not.
void check_fall_damage(World& w, const Kind& k, const Motion& m, Body& b) {
    // "checkFallDamage() {}", of nearly all that flies: its fall is counted (updateFallDistanceAndCheckFallDamage is nobody's to
    // override), and none ends by the ground.
    if (UNLIKELY(!k.lands) || !b.on_ground) return;
    if (UNLIKELY(k.boat)) {  // AbstractBoat's: "resetFallDistance()", and hurts nobody
        b.fall_distance = 0;
        return;
    }
    // "if (fallDistance > 0) onState.getBlock().fallOn(...)": what the block makes of the fall
    // is its keeper's to work out (what lives alone is hurt by one: Entity.causeFallDamage).
    if ((k.living || UNLIKELY(b.report_landing)) && b.fall_distance > 0) {
        // (Of more than two, as of a cart that a piston sets down, the higher of those before the last: whoever is hurt by one is
        // hurt by the others for what they are more.)
        if (UNLIKELY(b.landed)) b.landed_before = std::max(b.landed_before, b.landed_distance);
        b.landed = true;
        const BlockXyz under = on_pos(w, m, b, 0.2f);
        b.landed_on = block_at(w, under);
        b.landed_at[0] = under.x, b.landed_at[1] = under.y, b.landed_at[2] = under.z;
        b.landed_distance = b.fall_distance;
    }
    if (UNLIKELY(b.fall_distance > 0)) {
        b.happened |= kHitGround;
        b.fell_on = b.has_support ? w.blocks.block(b.support[0], b.support[1], b.support[2]) : block_at(w, on_pos(w, m, b, 0.2f));
    }
    b.fall_distance = 0;
    if (LIKELY(!b.landed)) b.fall_over = true;  // (else behind what the block makes of it: whoever takes `landed` says so)
}

// Entity.updateFallDistanceAndCheckFallDamage, of a way that went `y` up or down: so much further has it fallen - times what the
// fluids it is in leave of that (EntityFluidInteraction.getFallDistanceMultiplier: nothing in water, or of a way that led through
// any; half in lava) -, and then checkFallDamage.
ALWAYS_INLINE void count_fall(World& w, const Kind& k, const Motion& m, Body& b, double y) {
    if (y < 0) b.fall_distance = b.fall_distance - y;
    if (const bool water = b.touched_water || b.water_height > 0; UNLIKELY(water || b.lava_height > 0))
        b.fall_distance = b.fall_distance * static_cast<double>(water ? 0.0f : 0.5f);
    // Strider.checkFallDamage: "if (isInLava()) { resetFallDistance(); return; }"
    if (UNLIKELY(k.lava_walker) && in_lava(b)) {
        b.fall_distance = 0;
        return;
    }
    if (LIKELY(b.on_ground)) check_fall_damage(w, k, m, b);
}

// Entity.applyEffectsFromBlocks(List<Movement>, accumulateFallDistance): what the blocks did, then the fall - by `fell`, how far
// those ways took it up or down (null: nobody counts it here) -, and then the rain - "if (isInRain())
// clearFire()", which is heard where it put a fire out that burned when the tick came here.
void apply_effects(World& w, const Kind& k, Motion& m, Body& b, const Movement* movements, u32 count, const double old_pos[3],
                   const double* fell) {
    if (UNLIKELY(b.no_physics) && !k.passes_walls) return;  // isAffectedByBlocks (Vex's: "!isRemoved()")
    const bool was_on_fire = !b.fire_immune && b.fire_ticks > 0;
    apply_block_effects(w, k, m, b, movements, count, old_pos);
    if (LIKELY(fell != nullptr)) count_fall(w, k, m, b, *fell);
    if (UNLIKELY(w.rains_at != nullptr) && b.fire_ticks > 0 && in_rain(w, k, m)) {
        b.fire_ticks = 0;
        if (was_on_fire) b.extinguished = true;
    }
}

// Entity.moveTowardsClosestSpace: an item inside a block is shot out through the nearest side
// that is not a full block (never downwards).
void move_towards_closest_space(World& w, Motion& m, double x, double y, double z, float (*random_float)(void*), void* rng) {
    const i32 px = floor_i(x), py = floor_i(y), pz = floor_i(z);
    const double delta[3] = {x - static_cast<double>(px), y - static_cast<double>(py), z - static_cast<double>(pz)};
    struct Side {
        i32 dx, dy, dz;
        u32 axis;
        bool positive;
    };
    static constexpr Side kSides[5] = {
        {0, 0, -1, 2, false}, {0, 0, 1, 2, true}, {-1, 0, 0, 0, false}, {1, 0, 0, 0, true}, {0, 1, 0, 1, true}};
    u32 axis = 1;
    bool positive = true;  // Direction.UP
    double closest = 1.7976931348623157e308;
    for (const Side& s : kSides) {
        const BlockState state = w.blocks.block(px + s.dx, py + s.dy, pz + s.dz);
        if ((gp::kState[state] & gp::kShapeMask) == gp::kShapeCube) continue;  // isCollisionShapeFullBlock
        const double d = delta[s.axis];
        const double oriented = s.positive ? 1.0 - d : d;
        if (oriented < closest) {
            closest = oriented;
            axis = s.axis;
            positive = s.positive;
        }
    }
    const float speed = random_float(rng) * 0.2f + 0.1f;
    const float step = positive ? 1.0f : -1.0f;
    for (u32 a = 0; a < 3; ++a) m.vel[a] = m.vel[a] * 0.75;
    m.vel[axis] = static_cast<double>(step * speed);
}

// Entity.isStateClimbable: #climbable, or powder snow.
ALWAYS_INLINE bool climbable(BlockState s) {
    return (gp::kTagged[s] & gp::kClimbable) || material(s).inside == gp::kInsidePowderSnow;
}

// Entity.applyMovementEmissionAndPlaySound from "if (moveDist > nextStep && !supportingState.isAir())" on: it has come
// as far as its next step. Is there anything to hear of it? In the air there is not, and the step stays due until it
// comes down. (Entity.processFlappingMovement, of what is in the air: fly(), below.)
//
// Two blocks are asked, the one it stands on and the one a fifth of a block below its feet, and only the second is
// heard: a mob on a carpet is heard on what the carpet lies on, and one on a trapdoor with nothing under it takes its
// step unheard. The other is what a game event tells of (Body::step_from). (What lies on that block is a player's to ask, as it
// is played: Game::play_player_step.)
// Its pose and its swimming are asked too (`up`: how far up or down the move went, "clippedMovement.y"): a player's, and
// "isCrouching()" of a mob that stalks (ClassHooks::goes: a cat, an ocelot; a fox's is Body::crouches) and "isSwimming()" of one
// that swims (Body::swimming: a drowned, a cat that sprints under water).
NOINLINE void step_due(const World& w, const Kind& k, const Motion& m, Body& b, double up) {
    const BlockXyz under = on_pos(w, m, b, 1.0e-5f);
    const BlockState standing = block_at(w, under);
    if (world::is_air(standing)) return;
    const BlockXyz at = on_pos(w, m, b, 0.2f);
    const BlockState on = block_at(w, at);
    // Entity.vibrationAndSoundEffectsFromBlock
    const auto walks_on = [&](BlockState s) {
        return !world::is_air(s) &&
               (b.on_ground || climbable(s) || (UNLIKELY(k.crouches || b.crouches) && up == 0) || UNLIKELY(k.on_rails)) &&
               LIKELY(!k.swims && !b.swimming);
    };
    // Entity.waterSwimSound, in floats where vanilla is: how loud, by the velocity the move left it.
    const auto stroke = [&] {
        const double x = m.vel[0], y = m.vel[1], z = m.vel[2];
        const double speed = std::sqrt(x * x * 0.20000000298023224 + y * y + z * z * 0.20000000298023224);
        b.swim_volume = std::min(1.0f, static_cast<float>(speed) * 0.35f);
    };
    b.step_from = walks_on(standing) ? standing : Body::kNoStep;  // "emission.emitsEvents()", of the block a hair below it alone
    if (walks_on(on)) {
        b.heard = kHeardStep;
        b.step_on = on;
        b.step_at[0] = at.x, b.step_at[1] = at.y, b.step_at[2] = at.z;
        // Player.playStepSound: "if (isInSwimmableLiquid()) { waterSwimSound(); playMuffledStepSound(onState); }"
        if (UNLIKELY(k.player) && fluid_height_of(b, world::fluid::kSwimmable) > 0) b.heard = kHeardWade, stroke();
    } else if (b.step_from != Body::kNoStep) {
        b.heard = kHeardNothing;
    } else {
        if (!b.in_water) return;
        b.heard = kHeardSwim;
        stroke();
    }
    // ("(float) ((int) moveDist + 1)", with room: a client that goes to and fro for long enough has a way that no int holds.)
    b.next_step = k.step_length != 0.0f ? b.move_dist + k.step_length : static_cast<float>(static_cast<i64>(b.move_dist) + 1);
}

// Entity.applyMovementEmissionAndPlaySound, down to where a step is due: the way it went (`mv`, `len2` its square) counts -
// without its height, but on what is climbed. (The block is looked up for that alone: with no height the two are one.)
// Of who sneaks on the ground, nothing: Player.getMovementEmission, "!flying && (!onGround() || !isDiscrete()) ? ALL : NONE".
//
// ...and Entity.processFlappingMovement of who flaps its wings, in the air: a chicken and a parrot by the way they fly
// (isFlapping, onFlap), an allay whenever it is off the ground, a bee likewise, but in one tick of so many, a bat - but for one
// that hangs - and a phantom in one of so many wherever they are. (A vex's isFlapping says so of it too, and nobody is told:
// Entity.move is over for what goes through everything before it comes to this.)
NOINLINE void fly(const World& w, const Kind& k, const Motion& m, Body& b, double len2) {
    if (k.flaps == gp::kFlapsByWay) {
        b.fly_dist = b.fly_dist + static_cast<float>(std::sqrt(len2) * 0.6000000238418579);
        if (!(b.fly_dist > b.next_flap)) return;
    } else if ((k.flaps != gp::kFlapsAloft && (!b.flap_due || b.hangs)) || (k.flaps != gp::kFlapsByTime && b.on_ground)) {
        return;
    }
    if (!world::is_air(block_at(w, on_pos(w, m, b, 1.0e-5f)))) return;
    if (k.flaps == gp::kFlapsByWay) b.next_flap = b.fly_dist + b.flap_speed / 2.0f;
    b.happened |= kFlapped;
}
ALWAYS_INLINE void count_way(const World& w, const Kind& k, const Motion& m, Body& b, const double mv[3], double len2) {
    if (!k.steps || (UNLIKELY(k.carefully) && b.on_ground)) return;
    if (len2 > 0) {
        const bool climbs = mv[1] != 0 && !w.open && climbable(block_at(w, on_pos(w, m, b, 1.0e-5f)));
        const double way = std::sqrt(climbs ? len2 : mv[0] * mv[0] + mv[2] * mv[2]);
        b.move_dist = b.move_dist + static_cast<float>(way * 0.6000000238418579);
    }
    if (UNLIKELY(b.move_dist > b.next_step)) step_due(w, k, m, b, mv[1]);
    if (UNLIKELY(k.flaps != 0)) fly(w, k, m, b, len2);
}

// Player.canFallAtLeast: with its feet that far on there is nothing under them, so deep.
bool can_fall(World& w, const Kind& k, const Motion& m, const Body& b, double dx, double dz, double deep) {
    const Aabb at = box_of(k, m.pos);
    const Aabb under{{(at.min[0] + 1.0e-7) + dx, (at.min[1] - deep) - 1.0e-7, (at.min[2] + 1.0e-7) + dz},
                     {(at.max[0] - 1.0e-7) + dx, at.min[1], (at.max[2] - 1.0e-7) + dz}};
    const bool looked = deep <= 2.0;  // (look_around has, no deeper: how high it steps is an attribute, up to ten blocks)
    return ((looked && w.open) || world::no_collision(w.blocks, under, looked ? w.near : world::kAskSections, who_of(k, m, b))) &&
           !wall_in(w, m, under);
}

// Player.maybeBackOffFromEdge, of a move that does not go up: who stands, or is no deeper over the ground than a step, goes on
// only as far as there is something to step down to - a twentieth of a block less, again and again, along x, along z, and
// then along both. What it would have gone it keeps as its velocity: it has run into nothing.
//
// `enough`: no more of the way, squared, than this has to be taken off to know what comes of it - what a packet says is "wrongly"
// by then (player_moved). Else each twentieth of a block of a way as long as a client likes is asked for, along x, along z and
// along both.
void back_off_from_edge(World& w, const Kind& k, const Motion& m, const Body& b, double& dx, double& dz,
                        double enough = std::numeric_limits<double>::infinity()) {
    const double step = static_cast<double>(k.max_up_step);
    // isAboveGround(maxDownStep)
    if (!b.on_ground && (b.fall_distance >= step || can_fall(w, k, m, b, 0, 0, step - b.fall_distance))) return;
    const double x = std::copysign(0.05, dx), z = std::copysign(0.05, dz);  // "Math.signum(deltaX) * 0.05"
    const auto less = [](double d, double by) { return std::fabs(d) <= 0.05 ? 0.0 : d - by; };
    const double all_x = dx, all_z = dz;
    const auto goes_on = [&] { return (all_x - dx) * (all_x - dx) + (all_z - dz) * (all_z - dz) <= enough; };
    while (dx != 0 && goes_on() && can_fall(w, k, m, b, dx, 0, step)) dx = less(dx, x);
    while (dz != 0 && goes_on() && can_fall(w, k, m, b, 0, dz, step)) dz = less(dz, z);
    while (dx != 0 && dz != 0 && goes_on() && can_fall(w, k, m, b, dx, dz, step)) dx = less(dx, x), dz = less(dz, z);
}

}  // namespace

bool way_is_free(const World& w, const Kind& k, const double from[3], const double travel[3], const StraightWay& how) {
    const Aabb box = box_of(k, from), at_end = world::moved(box, travel[0], travel[1], travel[2]);
    const double to[3] = {from[0] + travel[0], from[1] + travel[1], from[2] + travel[2]};
    // blockTraversalPossible(level, start, end, pos, canPathThroughWater, canPathThroughLava); `on_way`: with a start and an end.
    const auto lets_by = [&](i32 x, i32 y, i32 z, bool on_way) {
        const BlockState s = w.blocks.block(x, y, z);
        if (LIKELY(world::is_air(s))) return true;
        world::NowBoxes own;
        const std::span<const world::Box> boxes = world::collision_boxes_now(w.blocks, s, x, y, z, own);
        bool free = boxes.empty();
        if (on_way && !free) {
            free = true;
            for (const world::Box& b : boxes) {
                const double lo[3] = {x + b.min[0], y + b.min[1], z + b.min[2]};
                const double hi[3] = {x + b.max[0], y + b.max[1], z + b.max[2]};
                if (collided_with_box(k, from, to, lo, hi)) {
                    free = false;
                    break;
                }
            }
        }
        if (!how.careful) return free;
        if (world::is(s, how.avoided)) return false;
        if (const world::FluidState f = world::fluid_of(s);
            f && (!on_way || collided_with_fluid(k, from, to, x, y, z, world::fluid_height(w.blocks, f, x, y, z))))
            if (world::is_water(f) || world::is_lava(f)) return on_way && (world::is_water(f) ? how.in_water : how.in_lava);
        return free;
    };
    if (how.careful &&  // BlockPos.betweenClosed(aabbAtDestination.inflate(1.0))
        !each_block(floor_i(at_end.min[0] - 1.0), floor_i(at_end.min[1] - 1.0), floor_i(at_end.min[2] - 1.0),
                    floor_i(at_end.max[0] + 1.0), floor_i(at_end.max[1] + 1.0), floor_i(at_end.max[2] + 1.0),
                    [&](i32 x, i32 y, i32 z) { return lets_by(x, y, z, false); }))
        return false;
    SeenCells seen{w.scratch.along, box, at_end};
    return blocks_between(from, to, at_end, seen, [&](i32 x, i32 y, i32 z, i32, auto&&) {
        // "if (aabb.intersects(blockPos)) return true"
        if (box.min[0] < x + 1.0 && box.max[0] > x && box.min[1] < y + 1.0 && box.max[1] > y && box.min[2] < z + 1.0 &&
            box.max[2] > z)
            return true;
        return lets_by(x, y, z, true);
    });
}

void move(World& w, const Kind& k, Motion& m, Body& b, double dx, double dy, double dz) {
    if (b.no_physics) {
        m.pos[0] = m.pos[0] + dx, m.pos[1] = m.pos[1] + dy, m.pos[2] = m.pos[2] + dz;
        b.horizontal_collision = b.vertical_collision = b.vertical_collision_below = false;
        return;
    }
    if (b.stuck[0] * b.stuck[0] + b.stuck[1] * b.stuck[1] + b.stuck[2] * b.stuck[2] > 1.0e-7) {
        dx = dx * b.stuck[0], dy = dy * b.stuck[1], dz = dz * b.stuck[2];
        b.stuck[0] = b.stuck[1] = b.stuck[2] = 0;
        m.vel[0] = m.vel[1] = m.vel[2] = 0;
    }
    if (UNLIKELY(k.backs_off) && !(dy > 0)) back_off_from_edge(w, k, m, b, dx, dz);
    const double delta[3] = {dx, dy, dz};
    double mv[3] = {dx, dy, dz};
    // Entity.collide: "getEntityCollisions(this, aabb.expandTowards(movement).expandTowards(0, maxUpStep(), 0))", then the
    // blocks.
    std::span<const Aabb> walls;
    if (UNLIKELY(w.walls_in != nullptr)) {
        const Aabb way = world::expand_towards(box_of(k, m.pos), dx, dy, dz);
        walls = walls_about(w, world::expand_towards(way, 0.0, static_cast<double>(k.max_up_step), 0.0));
    }
    if (!w.open || UNLIKELY(!walls.empty()))
        world::collide(w.blocks, box_of(k, m.pos), delta, k.max_up_step, b.on_ground, mv, w.scratch.collide, w.near,
                       who_of(k, m, b), walls, w.edge ? m.pos : nullptr);
    const double len2 = mv[0] * mv[0] + mv[1] * mv[1] + mv[2] * mv[2];
    if (len2 > 1.0e-7 || (dx * dx + dy * dy + dz * dz) - len2 < 1.0e-7) {
        // (Behind those before it only where its thought moved it in this tick: any other move is the tick's one. What a lid did
        // to it since its last is written over, and only how far up or down that was is remembered.)
        const u32 place = UNLIKELY(b.stroked) ? std::min<u32>(b.moves, Body::kMaxMoves - 1) : 0;
        Movement& rec = b.last[place];
        if (UNLIKELY(b.moves > place)) b.went_before = b.went_before + (rec.to[1] - rec.from[1]);
        for (u32 a = 0; a < 3; ++a) {
            rec.from[a] = m.pos[a];
            m.pos[a] = m.pos[a] + mv[a];
            rec.to[a] = m.pos[a];
        }
        rec.ordered = true;
        rec.z_first = std::fabs(dx) < std::fabs(dz);
        b.moves = static_cast<u8>(place + 1);
    }
    const bool x_hit = !mth_equal(dx, mv[0]), z_hit = !mth_equal(dz, mv[2]);
    b.horizontal_collision = x_hit || z_hit;
    const bool moved_vertically = std::fabs(dy) > 0;
    // (On the server every entity but a player's own body is "authoritative": always judged. A player's stays on the
    // ground, or off it, by a move with no height in it.)
    if (LIKELY(!k.player && !k.steered) || moved_vertically) {
        b.vertical_collision = dy != mv[1];
        b.vertical_collision_below = b.vertical_collision && dy < 0;
        b.on_ground = b.vertical_collision_below;
        check_supporting_block(w, k, m, b, b.on_ground, mv);
    }
    // ("if (canSimulateMovement() && ...)": what a player steers nothing throws back here.)
    if (((moved_vertically && b.vertical_collision) || b.horizontal_collision) && LIKELY(!k.steered))
        restitute(w, k, m, b, x_hit, z_hit, mv);
    count_way(w, k, m, b, mv, len2);
    // LivingEntity.getBlockSpeedFactor: Mth.lerp((float) MOVEMENT_EFFICIENCY, Entity's, 1) - which is
    // Entity's own for an efficiency of none, to the bit.
    const float slowed = block_speed_factor(w, k, m, b);
    const double factor = static_cast<double>(slowed + static_cast<float>(k.movement_efficiency) * (1.0f - slowed));
    m.vel[0] = m.vel[0] * factor, m.vel[1] = m.vel[1] * 1.0, m.vel[2] = m.vel[2] * factor;
}

// "if (isInLava()) { CollisionContext context = CollisionContext.of(this); if (context.isAbove(getLiquidCollisionShape(),
// blockPosition(), true) && !level().getFluidState(blockPosition().above()).is(FluidTags.LAVA)) setOnGround(true); else
// setDeltaMovement(getDeltaMovement().scale(0.5).add(0.0, 0.05, 0.0)) }".
bool float_on_lava(World& w, const Kind& k, Motion& m, Body& b) {
    if (!in_lava(b)) return false;
    const BlockXyz at{floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])};
    // (isAbove: "entityBottom > pos.getY() + shape.max(Y) - 1.0E-5F", of half a block.)
    if (m.pos[1] > static_cast<double>(at.y) + 0.5 - 9.999999747378752e-6 &&
        !world::holds_lava(w.blocks.block(at.x, at.y + 1, at.z))) {
        b.on_ground = true;  // setOnGround: "onGround = true; checkSupportingBlock(true, null)"
        check_supporting_block(w, k, m, b, true, nullptr);
        return false;
    }
    m.vel[0] = m.vel[0] * 0.5 + 0.0, m.vel[1] = m.vel[1] * 0.5 + 0.05, m.vel[2] = m.vel[2] * 0.5 + 0.0;
    return true;
}

world::Who who_is(const Kind& k, const Motion& m, const Body& b) { return who_of(k, m, b); }

bool fits(World& w, const Kind& k, const Motion& m, const Body& b, float height) {
    const Aabb box = world::inflated(world::entity_box(m.pos[0], m.pos[1], m.pos[2], k.width, height), -1.0e-7, -1.0e-7, -1.0e-7);
    return (w.open || world::no_collision(w.blocks, box, w.near, who_of(k, m, b))) && !wall_in(w, m, box);
}

// updateFallDistanceAndCheckFallDamageForClientControlledEntity: "if (touchingUnloadedChunk()) return" - of its box, a block
// wider to each side, every chunk has to be there.
void count_client_fall(World& w, const Kind& k, const Motion& m, Body& b, double y) {
    const Aabb box = box_of(k, m.pos);
    const i32 x0 = floor_i(box.min[0] - 1.0) >> 4, x1 = floor_i(std::ceil(box.max[0] + 1.0)) >> 4;
    const i32 z0 = floor_i(box.min[2] - 1.0) >> 4, z1 = floor_i(std::ceil(box.max[2] + 1.0)) >> 4;
    for (i32 cz = z0; cz <= z1; ++cz)
        for (i32 cx = x0; cx <= x1; ++cx)
            if (UNLIKELY(!w.blocks.find(cx, cz))) return;
    count_fall(w, k, m, b, y);
}

void steered_moved(World& w, const Kind& k, Motion& m, Body& b, const double went[3], bool on_ground) {
    b.on_ground = on_ground;
    check_supporting_block(w, k, m, b, on_ground, went);
    count_client_fall(w, k, m, b, went[1]);
}

void fell(World& w, const Kind& k, const Motion& m, Body& b, double movement_y) { count_fall(w, k, m, b, movement_y); }

namespace {

// World::near, open, edge and wet for what a packet's way asks (look_around's, of a way instead of a velocity): from where it was
// to where its client says it is, two blocks more on every side, and half as far again down and up - powder snow has it move so
// (Body::stuck). A way that is longer than a tick's asks each time.
ALWAYS_INLINE void look_along(World& w, const Kind& k, const double from[3], const double to[3]) {
    const double half = static_cast<double>(k.width / 2.0f), height = static_cast<double>(k.height + k.max_up_step);
    const double dx = std::fabs(to[0] - from[0]), dy = std::fabs(to[1] - from[1]), dz = std::fabs(to[2] - from[2]);
    if (UNLIKELY(!(dx < 24.0 && dy < 24.0 && dz < 24.0))) {
        w.near = world::kAskSections, w.open = false, w.edge = true, w.wet = true;
        return;
    }
    w.edge = UNLIKELY(std::fabs(w.blocks.border().distance(from[0], from[2])) < 4.0 * (std::max(dx, dz) + half) + 6.0);
    w.near =
        w.blocks.holds(floor_i(std::min(from[0], to[0]) - half) - 2, floor_i(std::min(from[1], to[1]) - 0.5 * dy - 0.1) - 2,
                       floor_i(std::min(from[2], to[2]) - half) - 2, floor_i(std::max(from[0], to[0]) + half) + 2,
                       floor_i(std::max(from[1], to[1]) + 0.5 * dy + height) + 2, floor_i(std::max(from[2], to[2]) + half) + 2);
    w.open = !(w.near & world::Dimension::kBlocks) && !w.edge;
    w.wet = (w.near & world::Dimension::kFluids) != 0;
}

// Entity.collide of a packet's way: as far as it gets of `way`, into `mv`. True: something stands about that way - whether it
// stops it or not.
ALWAYS_INLINE bool sweep(World& w, const Kind& k, const Motion& at, const Body& b, const double way[3], double mv[3]) {
    const Aabb box = box_of(k, at.pos);
    const world::Who who = who_of(k, at, b);
    std::vector<world::Collider>& met = w.scratch.collide.colliders;
    const auto along = [&](const Aabb& from, const double part[3], float step, double out[3]) {
        std::span<const Aabb> walls;
        if (UNLIKELY(w.walls_in != nullptr))
            walls = walls_about(w, world::expand_towards(world::expand_towards(from, part[0], part[1], part[2]), 0.0,
                                                         static_cast<double>(step), 0.0));
        met.clear();
        if (!w.open || UNLIKELY(!walls.empty()))
            world::collide(w.blocks, from, part, step, b.on_ground, out, w.scratch.collide, w.near, who, walls,
                           w.edge ? at.pos : nullptr);
        return !met.empty();
    };
    const double cells = (std::fabs(way[0]) + 2.0) * (std::fabs(way[1]) + 3.0) * (std::fabs(way[2]) + 2.0);
    if (LIKELY(cells <= kCellsAtOnce)) return along(box, way, k.max_up_step, mv);
    // Direction.axisStepOrder
    const bool z_first = std::fabs(way[0]) < std::fabs(way[2]);
    double got[3] = {0.0, 0.0, 0.0};
    for (const u32 a : {1u, z_first ? 2u : 0u, z_first ? 0u : 2u}) {
        double part[3] = {0.0, 0.0, 0.0};
        part[a] = way[a];
        double out[3] = {part[0], part[1], part[2]};
        along(world::moved(box, got[0], got[1], got[2]), part, 0.0f, out);
        got[a] = out[a];
    }
    for (u32 a = 0; a < 3; ++a) mv[a] = got[a];
    return true;
}

// "if (fail && level.noCollision(entity, oldAABB) || isEntityCollidingWithAnythingNew(level, entity, oldAABB, targetX, targetY,
// targetZ))": it is put back where it `was`. So who moved wrongly is, unless it was in something already - somebody shut a door
// on it, a block was set where it stands: then it gets out as it likes -, and so is whoever would be in anything there that it
// was not in before, however little it went. `now`: as the server's own move left it, which is who asks
// (CollisionContext.of(entity)).
bool went_astray(World& w, const Kind& k, const Motion& was, const Motion& now, const Body& b, const double to[3], bool wrong) {
    const Aabb old_box = box_of(k, was.pos);
    if (wrong && (w.open || world::no_collision(w.blocks, old_box, w.near, who_of(k, now, b))) && !wall_in(w, now, old_box))
        return true;
    constexpr double kLess = -9.999999747378752e-6;  // AABB.deflate(1.0E-5f), of either box
    const Aabb there = world::inflated(box_of(k, to), kLess, kLess, kLess), old = world::inflated(old_box, kLess, kLess, kLess);
    // Level.getPreMoveCollisions(entity, there, oldAABB.getBottomCenter()): who is a wall, and then the blocks - to one that is
    // where it was, "withPosition(source, oldPos.y)", which is a placement: snow and scaffolding hold nobody back here. The world
    // border is not among them.
    if (UNLIKELY(w.walls_in != nullptr))
        for (const Aabb& wall : walls_about(w, there))
            if (!world::boxes_join(wall, old)) return true;
    if (w.open) return false;
    world::Who who = who_of(k, was, b);
    who.snow = world::Who::kSnowNone, who.placing = true;
    return world::collides_anew(w.blocks, there, old, w.near, who);
}

// "xDist = targetX - getX(); yDist = targetY - getY(); if (yDist > -0.5 || yDist < 0.5) yDist = 0.0; ... if (movedDist >
// 0.0625)": every number is over the one or under the other, so how high it got is not asked.
ALWAYS_INLINE bool beside(const double at[3], const double to[3]) {
    const double x = to[0] - at[0], z = to[2] - at[2];
    return x * x + 0.0 + z * z > 0.0625;
}

}  // namespace

void steered_goes(World& w, const Kind& k, Motion& now, Body& b, const double good[3], const double to[3], Checked& check) {
    const Motion was = now;
    const double way[3] = {to[0] - good[0], to[1] - good[1], to[2] - good[2]};
    const bool held = b.stuck[0] != 0 || b.stuck[1] != 0 || b.stuck[2] != 0;
    const bool from_there = was.pos[0] == good[0] && was.pos[1] == good[1] && was.pos[2] == good[2];
    if (LIKELY(from_there)) look_along(w, k, was.pos, to);
    w.scratch.collide.colliders.clear();
    move(w, k, now, b, way[0], way[1], way[2]);
    check.wrong = !check.excused && beside(now.pos, to);
    // (Its way was looked at, and nothing stands about it: nor where that ends, unless it is no way from here to there.)
    const bool clear = !held && !check.wrong && w.scratch.collide.colliders.empty() && from_there;
    check.put_back = !clear && went_astray(w, k, was, now, b, to, check.wrong);
}

bool nothing_around(const World& w, const Kind& k, const double pos[3]) {
    const Aabb box = world::expand_towards(world::inflated(box_of(k, pos), 0.0625, 0.0625, 0.0625), 0.0, -0.55, 0.0);
    const i32 x0 = floor_i(box.min[0]), y0 = floor_i(box.min[1]), z0 = floor_i(box.min[2]);
    const i32 x1 = floor_i(box.max[0]), y1 = floor_i(box.max[1]), z1 = floor_i(box.max[2]);
    for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz)
        for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx)
            if (UNLIKELY(!w.blocks.find(cx, cz))) return false;
    if (w.open) return true;
    for (i32 y = y0; y <= y1; ++y)
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
                if (!world::is_air(w.blocks.block(x, y, z))) return false;
    return true;
}

i32 most_ticks_aloft(double gravity) {
    if (!(gravity >= 9.999999747378752e-6))
        return std::numeric_limits<i32>::max();  // "if (gravity < 1.0E-5F) return Integer.MAX_VALUE"
    return ceil_i(80.0 * std::max(0.08 / gravity, 1.0));
}

// "for (Movement movementPart : movements) y += movementPart.to.y - movementPart.from.y".
ALWAYS_INLINE double way_up(const Movement* movements, u32 count, double y) {
    for (u32 i = 0; i < count; ++i) y = y + (movements[i].to[1] - movements[i].from[1]);
    return y;
}

void apply_effects_from_blocks(World& w, const Kind& k, Motion& m, Body& b, const double old_pos[3], bool falls) {
    b.finals = b.moves;  // what move() recorded this tick is final now
    b.moves = 0;
    b.stroked = false;
    if (b.finals == 0) {
        Movement& f = b.last[0];
        for (u32 a = 0; a < 3; ++a) f.from[a] = old_pos[a], f.to[a] = m.pos[a];
        f.ordered = false;
        b.finals = 1;
    } else if (LIKELY(b.finals == 1)) {  // (of more it ends where it is: nothing takes it further between a move and this)
        const double* to = b.last[0].to;
        const double dx = to[0] - m.pos[0], dy = to[1] - m.pos[1], dz = to[2] - m.pos[2];
        if (dx * dx + dy * dy + dz * dz > 9.999999439624929e-11) {
            Movement& f = b.last[1];
            for (u32 a = 0; a < 3; ++a) f.from[a] = to[a], f.to[a] = m.pos[a];
            f.ordered = false;
            b.finals = 2;
        }
    }
    const double y = way_up(b.last, b.finals, b.went_before);
    b.went_before = 0;
    apply_effects(w, k, m, b, b.last, b.finals, old_pos, LIKELY(falls) ? &y : nullptr);
}

void apply_effects_over(World& w, const Kind& k, Motion& m, Body& b, const double from[3], bool falls) {
    Movement leg;
    for (u32 a = 0; a < 3; ++a) leg.from[a] = from[a], leg.to[a] = m.pos[a];
    leg.ordered = false, leg.z_first = false;
    const double y = way_up(&leg, 1, 0.0);
    apply_effects(w, k, m, b, &leg, 1, from, falls ? &y : nullptr);
}

std::span<const std::array<i32, 3>> cells_passed(World& w, const Kind& k, const Body& b) {
    std::vector<std::array<i32, 3>>& out = w.scratch.passed;
    out.clear();
    w.scratch.told.clear();
    Seen told{w.scratch.told};
    each_leg(b.last, b.finals, [&](const double from[3], const double to[3], i32 most) {
        const Aabb at_target =
            world::inflated(box_of(k, to), -9.999999747378752e-6, -9.999999747378752e-6, -9.999999747378752e-6);
        i32 last = 0;
        blocks_between(from, to, at_target, w.scratch.along, [&](i32 x, i32 y, i32 z, i32 iteration, auto&&) {
            if (iteration >= most) return false;
            last = iteration;
            if (w.blocks.block(x, y, z) != world::kAir && told.add(x, y, z)) out.push_back({x, y, z});
            return true;
        });
        return last + 1;
    });
    return out;
}

void apply_effects_from_last_movements(World& w, const Kind& k, Motion& m, Body& b) {
    // (How far those took it is counted again: "applyEffectsFromBlocks(finalMovementsThisTick, true)" - so what came down in its
    // last tick, and is not moved in this one, comes down once more by as much.)
    const double y = way_up(b.last, b.finals, 0.0);
    apply_effects(w, k, m, b, b.last, b.finals, m.pos, &y);
}

Fate item_tick(World& w, Motion& m, Body& b, u32 tick_count, i32 id, float (*random_float)(void*), void* rng) {
    look_around(w, kItem, m);
    if (UNLIKELY(base_tick(w, kItem, m, b) == Fate::kGone)) return Fate::kGone;
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    const double old_vel[3] = {m.vel[0], m.vel[1], m.vel[2]};
    // In water, or in lava, more than a tenth of a block deep: it floats up - ItemEntity.setFluidMovement,
    // a little faster sideways in water than in lava. Else it falls.
    const auto deep = [&](u8 tag) { return fluid_height_of(b, tag) > 0.10000000149011612; };
    const double sideways = UNLIKELY(b.in_water) && deep(world::fluid::kInWater)  ? 0.9900000095367432
                            : UNLIKELY(in_lava(b)) && deep(world::fluid::kInLava) ? 0.949999988079071
                                                                                  : 0.0;
    if (UNLIKELY(sideways != 0.0)) {
        m.vel[0] = m.vel[0] * sideways;
        m.vel[1] = m.vel[1] + static_cast<double>(m.vel[1] < 0.05999999865889549 ? 5.0e-4f : 0.0f);
        m.vel[2] = m.vel[2] * sideways;
    } else if (!b.no_gravity) {
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -kItem.gravity, m.vel[2] = m.vel[2] + 0.0;  // applyGravity
    }
    if (UNLIKELY(w.wet)) look_around(w, kItem, m);  // (a current may have given it a velocity that reaches further)

    const Aabb box = box_of(kItem, m.pos), within = world::inflated(box, -1.0e-7, -1.0e-7, -1.0e-7);
    b.no_physics = (!w.open && !world::no_collision(w.blocks, within, w.near, who_of(kItem, m, b))) || wall_in(w, m, within);
    if (UNLIKELY(b.no_physics))
        move_towards_closest_space(w, m, m.pos[0], (box.min[1] + box.max[1]) / 2.0, m.pos[2], random_float, rng);

    if (!b.on_ground || m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2] > 9.999999747378752e-6 ||
        (static_cast<i32>(tick_count) + id) % 4 == 0) {
        move(w, kItem, m, b, m.vel[0], m.vel[1], m.vel[2]);
        apply_effects_from_blocks(w, kItem, m, b, old_pos);
        const float air_drag = 0.98f;
        float ground_friction = air_drag;
        if (b.on_ground) ground_friction *= material(block_at(w, on_pos(w, m, b, kItem.below_offset))).friction;
        m.vel[0] = m.vel[0] * static_cast<double>(ground_friction);
        m.vel[1] = m.vel[1] * static_cast<double>(air_drag);
        m.vel[2] = m.vel[2] * static_cast<double>(ground_friction);
        if (b.on_ground && m.vel[1] < 0) m.vel[0] = m.vel[0] * 1.0, m.vel[1] = m.vel[1] * -0.5, m.vel[2] = m.vel[2] * 1.0;
    } else {
        apply_effects_from_last_movements(w, kItem, m, b);
    }
    // It looks at the fluids once more, where it is now (the current pushes it a second time):
    // an item in a fluid is told to its viewers every tick.
    if (update_fluids(w, kItem, m, b)) b.needs_sync = true;
    // Its velocity changed by more than a tenth of a block a tick: viewers hear of it at once.
    const double dx = m.vel[0] + -old_vel[0], dy = m.vel[1] + -old_vel[1], dz = m.vel[2] + -old_vel[2];
    if (dx * dx + dy * dy + dz * dz > 0.01) b.needs_sync = true;
    return Fate::kStays;
}

void tnt_tick(World& w, Motion& m, Body& b) {
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (!b.no_gravity) m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -kTnt.gravity, m.vel[2] = m.vel[2] + 0.0;  // applyGravity
    look_around(w, kTnt, m);
    move(w, kTnt, m, b, m.vel[0], m.vel[1], m.vel[2]);
    apply_effects_from_blocks(w, kTnt, m, b, old_pos);
    const double drag = static_cast<double>(0.98f);  // getAirDrag
    m.vel[0] = m.vel[0] * drag, m.vel[1] = m.vel[1] * drag, m.vel[2] = m.vel[2] * drag;
    if (b.on_ground) m.vel[0] = m.vel[0] * 0.7, m.vel[1] = m.vel[1] * -0.5, m.vel[2] = m.vel[2] * 0.7;
    // PrimedTnt.tick ends - while its fuse burns - with a look at the fluids around it, and the
    // push of their currents. (It has no base tick: its first tick is never over, so it makes no
    // splash.)
    update_fluids(w, kTnt, m, b);
}

void look_about(World& w, const Kind& k, const Motion& m, double beyond) {
    Motion wide = m;
    for (double& v : wide.vel) v = std::fabs(v) + beyond;
    look_around(w, k, wide);
}

bool touch_fluids(World& w, const Kind& k, Motion& m, Body& b) { return update_fluids(w, k, m, b); }

bool is_in_lava(const Body& b) { return in_lava(b); }

// "if (!fireImmune()) igniteForSeconds(15.0f)": Entity.igniteForTicks(Mth.floor(300.0f)), which ends with clearFreeze.
void lava_ignite(const Kind& k, Body& b) {
    if (b.fire_immune) return;
    b.fire_ticks = std::max(b.fire_ticks, ceil_i(300.0 * k.burning_time));
    b.ignited = true;
}

Fate orb_tick(World& w, Motion& m, Body& b, const double* toward, i64 together, float (*random_float)(void*), void* rng) {
    look_around(w, kOrb, m);
    if (UNLIKELY(base_tick(w, kOrb, m, b) == Fate::kGone)) return Fate::kGone;
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    // (A current may have given it a velocity that reaches further; and what follows may: the pull, lava.)
    if (UNLIKELY(w.wet || toward)) {
        const double reach[3] = {m.vel[0], m.vel[1], m.vel[2]};
        // followNearbyPlayer adds a tenth of a block a tick at most, lava sets a fifth: looked around for both.
        for (double& v : m.vel) v = std::fabs(v) + 0.2;
        look_around(w, kOrb, m);
        m.vel[0] = reach[0], m.vel[1] = reach[1], m.vel[2] = reach[2];
    }
    // "colliding = !level().noCollision(getBoundingBox())": of nobody in particular (no entity is passed).
    const Aabb box = box_of(kOrb, m.pos);
    const bool colliding = (!w.open && !world::no_collision(w.blocks, box, w.near)) || wall_in(w, box);
    const double gravity = b.no_gravity ? 0.0 : kOrb.gravity;  // Entity.getGravity
    if (UNLIKELY(
            eyes_in_fluid(b, world::fluid::kInWater))) {  // setUnderwaterMovement: it rises, to six hundredths of a block a tick
        m.vel[0] = m.vel[0] * 0.9900000095367432;
        m.vel[1] = std::min(m.vel[1] + 5.000000237487257E-4, 0.05999999865889549);
        m.vel[2] = m.vel[2] * 0.9900000095367432;
    } else if (!colliding && gravity != 0) {  // applyGravity
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -gravity, m.vel[2] = m.vel[2] + 0.0;
    }
    // "if (level().getFluidState(blockPosition()).is(FluidTags.LAVA))": thrown up, and a little sideways.
    if (UNLIKELY(w.wet)) {
        const world::FluidState f = world::fluid_of(w.blocks.block(floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])));
        if (UNLIKELY(world::is_lava(f))) {
            worldgen::LegacyRandom drawn(together);  // setSynchronizedRandomSeed(synchronizedRandom)
            const float x0 = drawn.next_float(), x1 = drawn.next_float();
            const float z0 = drawn.next_float(), z1 = drawn.next_float();
            m.vel[0] = static_cast<double>((x0 - x1) * 0.2f);
            m.vel[1] = 0.20000000298023224;
            m.vel[2] = static_cast<double>((z0 - z1) * 0.2f);
            b.needs_sync = true;
        }
    }
    // followNearbyPlayer: "power = 1 - Math.sqrt(length) / 8.0; add(delta.normalize().scale(power * power * 0.1))".
    if (toward) {
        double delta[3] = {toward[0] - m.pos[0], toward[1] - m.pos[1], toward[2] - m.pos[2]};
        const double length = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2];
        const double power = 1.0 - std::sqrt(length) / 8.0;
        normalize(delta);
        const double scale = power * power * 0.1;
        for (u32 a = 0; a < 3; ++a) m.vel[a] = m.vel[a] + delta[a] * scale;
    } else if (UNLIKELY(colliding)) {
        // "if (followingPlayer == null && colliding)": where its next step would leave it in a block as
        // well, it is shot out through the nearest side.
        const Aabb next = world::moved(box, m.vel[0], m.vel[1], m.vel[2]);
        if (!world::no_collision(w.blocks, next, w.near) || wall_in(w, next)) {
            move_towards_closest_space(w, m, m.pos[0], (box.min[1] + box.max[1]) / 2.0, m.pos[2], random_float, rng);
            b.needs_sync = true;
        }
    }
    const double fall_speed = m.vel[1];
    move(w, kOrb, m, b, m.vel[0], m.vel[1], m.vel[2]);
    apply_effects_from_blocks(w, kOrb, m, b, old_pos);
    float friction = 0.98f;  // getAirDrag
    if (b.on_ground) friction = friction * material(block_at(w, on_pos(w, m, b, kOrb.below_offset))).friction;
    const double scale = static_cast<double>(friction);
    m.vel[0] = m.vel[0] * scale, m.vel[1] = m.vel[1] * scale, m.vel[2] = m.vel[2] * scale;
    // What came down harder than gravity alone brings it bounces: two fifths of its fall, upwards.
    if (b.vertical_collision_below && fall_speed < -gravity) m.vel[1] = -fall_speed * 0.4;
    return Fate::kStays;
}

void falling_move(World& w, Motion& m, Body& b) {
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (!b.no_gravity) m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -kFallingBlock.gravity, m.vel[2] = m.vel[2] + 0.0;
    look_around(w, kFallingBlock, m);
    move(w, kFallingBlock, m, b, m.vel[0], m.vel[1], m.vel[2]);
    apply_effects_from_blocks(w, kFallingBlock, m, b, old_pos);
}

// ---------------------------------------------------------------------------- what flies

float lerp_rotation(float old, float now) {
    while (now - old < -180.0f) old -= 360.0f;
    while (now - old >= 180.0f) old += 360.0f;
    return old + 0.2f * (now - old);  // Mth.lerp(0.2f, rotO, rot)
}

float clamp_pitch(float pitch) {
    const float turned = std::fmod(pitch, 360.0f);
    return turned < -90.0f ? -90.0f : turned > 90.0f ? 90.0f : turned;
}

namespace {

constexpr double kDegrees = 57.2957763671875;  // (double) (180.0f / (float) Math.PI), as the classes have it

// Where a velocity points: "(float) (Mth.atan2(x, z) * 57.2957763671875)" and, up or down, the same of y
// over Vec3.horizontalDistance().
ALWAYS_INLINE float yaw_of(const double v[3]) { return static_cast<float>(mth_atan2(v[0], v[2]) * kDegrees); }
ALWAYS_INLINE float pitch_of(const double v[3]) {
    return static_cast<float>(mth_atan2(v[1], std::sqrt(v[0] * v[0] + v[2] * v[2])) * kDegrees);
}
// Entity.setYRot / setXRot: what is no number is not taken.
ALWAYS_INLINE void set_rot(float rot[2], float yaw, float pitch) {
    if (std::isfinite(yaw)) rot[0] = yaw;
    if (std::isfinite(pitch)) rot[1] = clamp_pitch(pitch);
}

// The look along its way: BlockGetter.clip from where it is to where its velocity would take it. (CollisionContext.of(this): how
// far it has fallen by now powder snow asks.)
ALWAYS_INLINE void look_along(World& w, const Motion& m, const Body& b, const double way[3], Flight& f) {
    for (u32 a = 0; a < 3; ++a) f.from[a] = m.pos[a], f.to[a] = m.pos[a] + way[a];
    f.block = {};
    if (LIKELY(w.open)) return;  // (no block near, and no border: nothing to hit)
    f.block = world::clip_to_border(w.blocks, f.from, f.to, b.fall_distance > 2.5);
    if (f.block.hit) f.to[0] = f.block.at[0], f.to[1] = f.block.at[1], f.to[2] = f.block.at[2];
}

}  // namespace

void shoot(Motion& m, float rot[2], double x, double y, double z, float power, float uncertainty, const double drawn[6]) {
    double v[3] = {x, y, z};
    normalize(v);
    // "random.triangle(0.0, 0.0172275 * (double) uncertainty)": mean + spread * (nextDouble() - nextDouble())
    const double spread = 0.0172275 * static_cast<double>(uncertainty);
    for (u32 a = 0; a < 3; ++a)
        m.vel[a] = (v[a] + (0.0 + spread * (drawn[2 * a] - drawn[2 * a + 1]))) * static_cast<double>(power);
    set_rot(rot, yaw_of(m.vel), pitch_of(m.vel));
}

void shoot_from_rotation(Motion& m, float rot[2], float x_rot, float y_rot, float y_offset, float power, float uncertainty,
                         const double drawn[6], const double known[3], bool source_on_ground) {
    const float xd = -mth_sin(static_cast<double>(y_rot * 0.017453292f)) * mth_cos(static_cast<double>(x_rot * 0.017453292f));
    const float yd = -mth_sin(static_cast<double>((x_rot + y_offset) * 0.017453292f));
    const float zd = mth_cos(static_cast<double>(y_rot * 0.017453292f)) * mth_cos(static_cast<double>(x_rot * 0.017453292f));
    shoot(m, rot, static_cast<double>(xd), static_cast<double>(yd), static_cast<double>(zd), power, uncertainty, drawn);
    m.vel[0] = m.vel[0] + known[0];
    m.vel[1] = m.vel[1] + (source_on_ground ? 0.0 : known[1]);
    m.vel[2] = m.vel[2] + known[2];
}

namespace {

// Entity.calculateViewVector, and Vec3.toVector3f of it.
void view_of(float x_rot, float y_rot, float out[3]) {
    const double x = static_cast<double>(x_rot * 0.017453292f), y = static_cast<double>(-y_rot * 0.017453292f);
    const float y_cos = mth_cos(y), y_sin = mth_sin(y), x_cos = mth_cos(x), x_sin = mth_sin(x);
    out[0] = y_sin * x_cos, out[1] = -x_sin, out[2] = y_cos * x_cos;
}

// org.joml.Math.cosFromSin(sin, angle), of doubles and of floats: the root, and its sign by where the angle is.
template <class T>
T cos_from_sin(T sin, T angle, T half_pi, T pi, T two_pi) {
    const T root = std::sqrt(T{1} - sin * sin), a = angle + half_pi;
    T b = a - std::trunc(a / two_pi) * two_pi;
    if (b < T{0}) b = two_pi + b;
    return b >= pi ? -root : root;
}

// Vector3f.rotateAxis(angle, x, y, z), as rotateAxisInternal has it. (About an axis of the world, which is a case of its own
// there, that is the same turn but for the last bit.)
void rotate_axis(float v[3], float angle, const float axis[3]) {
    const float half = angle * 0.5f;
    const float sin = static_cast<float>(std::sin(static_cast<double>(half)));
    const float qx = axis[0] * sin, qy = axis[1] * sin, qz = axis[2] * sin;
    const float qw = cos_from_sin(sin, half, 1.5707964f, 3.1415927f, 6.2831855f);
    const float w2 = qw * qw, x2 = qx * qx, y2 = qy * qy, z2 = qz * qz, zw = qz * qw, xy = qx * qy, xz = qx * qz, yw = qy * qw,
                yz = qy * qz, xw = qx * qw;
    const float x = v[0], y = v[1], z = v[2];
    v[0] = (w2 + x2 - z2 - y2) * x + (-zw + xy - zw + xy) * y + (yw + xz + xz + yw) * z;
    v[1] = (xy + zw + zw + xy) * x + (y2 - z2 + w2 - x2) * y + (yz + yz - xw - xw) * z;
    v[2] = (xz - yw + xz - yw) * x + (yz + yz + xw + xw) * y + (z2 - y2 - x2 + w2) * z;
}

}  // namespace

void crossbow_way(float x_rot, float y_rot, float angle, float way[3]) {
    float view[3], up[3];
    view_of(x_rot, y_rot, view);
    view_of(x_rot - 90.0f, y_rot, up);  // Entity.calculateUpVector
    // "new Quaternionf().setAngleAxis((double) (angle * 0.017453292f), up.x, up.y, up.z)"
    const double half = static_cast<double>(angle * 0.017453292f) * 0.5, sin = std::sin(half);
    const double cos = cos_from_sin(sin, half, 1.5707963267948966, 3.141592653589793, 6.283185307179586);
    const float x = static_cast<float>(static_cast<double>(up[0]) * sin),
                y = static_cast<float>(static_cast<double>(up[1]) * sin),
                z = static_cast<float>(static_cast<double>(up[2]) * sin), w = static_cast<float>(cos);
    // "viewVec.toVector3f().rotate(upQuaternion)": Quaternionf.transform, whose fma is a product and a sum (joml.useMathFma:
    // off).
    const float xx = x * x, yy = y * y, zz = z * z, ww = w * w, xy = x * y, xz = x * z, yz = y * z, xw = x * w, zw = z * w,
                yw = y * w;
    const float k = 1.0f / (xx + yy + zz + ww);
    way[0] = (xx - yy - zz + ww) * k * view[0] + (2.0f * (xy - zw) * k * view[1] + 2.0f * (xz + yw) * k * view[2]);
    way[1] = 2.0f * (xy + zw) * k * view[0] + ((yy - xx - zz + ww) * k * view[1] + 2.0f * (yz - xw) * k * view[2]);
    way[2] = 2.0f * (xz - yw) * k * view[0] + (2.0f * (yz + xw) * k * view[1] + (zz - xx - yy + ww) * k * view[2]);
}

void crossbow_way_to(const double to[3], float x_rot, float y_rot, float angle, float way[3]) {
    const auto cross = [](const float a[3], const float b[3], float out[3]) {
        const float x = a[1] * b[2] + -a[2] * b[1], y = a[2] * b[0] + -a[0] * b[2], z = a[0] * b[1] + -a[1] * b[0];
        out[0] = x, out[1] = y, out[2] = z;
    };
    float v[3] = {static_cast<float>(to[0]), static_cast<float>(to[1]), static_cast<float>(to[2])};
    const float scale =
        1.0f /
        static_cast<float>(std::sqrt(static_cast<double>(v[0] * v[0] + (v[1] * v[1] + v[2] * v[2]))));  // Vector3f.normalize
    for (float& c : v) c = c * scale;
    static constexpr float kUp[3] = {0, 1, 0};
    float right[3], up[3] = {v[0], v[1], v[2]};
    cross(v, kUp, right);
    if (!(static_cast<double>(right[0] * right[0] + (right[1] * right[1] + right[2] * right[2])) > 1.0E-7)) {
        float own[3];
        view_of(x_rot - 90.0f, y_rot, own);
        cross(v, own, right);
    }
    rotate_axis(up, 1.5707964f, right);
    for (u32 a = 0; a < 3; ++a) way[a] = v[a];
    rotate_axis(way, angle * 0.017453292f, up);
}

void riptide(float x_rot, float y_rot, float strength, double push[3]) {
    float xd = -mth_sin(static_cast<double>(y_rot * 0.017453292f)) * mth_cos(static_cast<double>(x_rot * 0.017453292f));
    float yd = -mth_sin(static_cast<double>(x_rot * 0.017453292f));
    float zd = mth_cos(static_cast<double>(y_rot * 0.017453292f)) * mth_cos(static_cast<double>(x_rot * 0.017453292f));
    const float dist = std::sqrt(xd * xd + yd * yd + zd * zd);  // Mth.sqrt
    xd = xd * (strength / dist);
    yd = yd * (strength / dist);
    zd = zd * (strength / dist);
    push[0] = static_cast<double>(xd), push[1] = static_cast<double>(yd), push[2] = static_cast<double>(zd);
}

float deflect_reverse(Motion& m, float rot[2], double power, float drawn) {
    const double every[3] = {power, power, power};
    return deflect_reverse(m, rot, every, drawn);
}

float deflect_reverse(Motion& m, float rot[2], const double power[3], float drawn) {
    const float rotation = 170.0f + drawn * 20.0f;
    for (u32 a = 0; a < 3; ++a) m.vel[a] = m.vel[a] * (-power[a] * 0.5);
    if (std::isfinite(rot[0] + rotation)) rot[0] = rot[0] + rotation;
    return rotation;
}

void throwable_begin(World& w, const Kind& k, Motion& m, Body& b, Flight& f) {
    look_around(w, k, m);
    // handleFirstTickBubbleColumn: the columns of bubbles its box is in as it appears each push it once
    // (BubbleColumnBlock.entityInside, precisely) - in the order BlockScanUtils finds them: section by
    // section (x, z, y), and x within z within y in a section.
    if (UNLIKELY(b.first_tick && w.wet)) {
        const Aabb box = box_of(k, m.pos);
        const i32 lo[3] = {floor_i(box.min[0]), floor_i(box.min[1]), floor_i(box.min[2])};
        const i32 hi[3] = {floor_i(box.max[0]), floor_i(box.max[1]), floor_i(box.max[2])};
        for (i32 sx = lo[0] >> 4; sx <= hi[0] >> 4; ++sx)
            for (i32 sz = lo[2] >> 4; sz <= hi[2] >> 4; ++sz)
                for (i32 sy = lo[1] >> 4; sy <= hi[1] >> 4; ++sy)
                    for (i32 y = std::max(lo[1], sy << 4); y <= std::min(hi[1], (sy << 4) + 15); ++y)
                        for (i32 z = std::max(lo[2], sz << 4); z <= std::min(hi[2], (sz << 4) + 15); ++z)
                            for (i32 x = std::max(lo[0], sx << 4); x <= std::min(hi[0], (sx << 4) + 15); ++x) {
                                const u8 inside = material(w.blocks.block(x, y, z)).inside;
                                if (inside == gp::kInsideBubblesUp || inside == gp::kInsideBubblesDown)
                                    bubble_column(k, m, b, inside == gp::kInsideBubblesDown, w.blocks.block(x, y + 1, z));
                            }
    }
    if (!b.no_gravity) m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -k.gravity, m.vel[2] = m.vel[2] + 0.0;  // applyGravity
    // applyInertia: "isInWater() ? 0.8f : getAirDrag()" - in water as of its last base tick.
    const double inertia = static_cast<double>(b.in_water ? 0.8f : 0.99f);
    m.vel[0] = m.vel[0] * inertia, m.vel[1] = m.vel[1] * inertia, m.vel[2] = m.vel[2] * inertia;
    look_along(w, m, b, m.vel, f);
}

void throwable_move(World& w, const Kind& k, Motion& m, Body& b, const double from[3], const double at[3], float rot[2]) {
    m.pos[0] = at[0], m.pos[1] = at[1], m.pos[2] = at[2];
    turn_along(m.vel, rot);  // (from where it was turned as the tick began - xRotO, yRotO -: which is where it is turned still)
    apply_effects_from_blocks(w, k, m, b, from);
}

void turn_along(const double vel[3], float rot[2]) {
    const float pitch = lerp_rotation(rot[1], pitch_of(vel)), yaw = lerp_rotation(rot[0], yaw_of(vel));
    set_rot(rot, yaw, pitch);
}

void rocket_begin(World& w, Motion& m, Body& b, bool straight, Flight& f) {
    if (!straight) {
        // "setDeltaMovement(getDeltaMovement().multiply(horizontalAcceleration, 1.0, horizontalAcceleration).add(0.0, 0.04,
        // 0.0))"
        const double faster = b.horizontal_collision ? 1.0 : 1.15;
        m.vel[0] = m.vel[0] * faster + 0.0, m.vel[1] = m.vel[1] * 1.0 + 0.04, m.vel[2] = m.vel[2] * faster + 0.0;
    }
    rocket_look(w, m, b, f);
}

void rocket_look(World& w, const Motion& m, const Body& b, Flight& f) {
    look_around(w, kRocket, m);
    look_along(w, m, b, m.vel, f);
}

void rocket_move(World& w, Motion& m, Body& b, const double old_pos[3]) {
    const double movement[3] = {m.vel[0], m.vel[1], m.vel[2]};
    move(w, kRocket, m, b, movement[0], movement[1], movement[2]);
    apply_effects_from_blocks(w, kRocket, m, b, old_pos);
    for (u32 a = 0; a < 3; ++a) m.vel[a] = movement[a];  // "setDeltaMovement(movement)"
}

Fate rocket_tick(World& w, Motion& m, Body& b, bool straight, float rot[2], Flight& f) {
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (shot_base_tick(w, kRocket, m, b) == Fate::kGone) return Fate::kGone;
    rocket_begin(w, m, b, straight, f);
    rocket_move(w, m, b, old_pos);
    turn_along(m.vel, rot);
    return Fate::kStays;
}

void hook_cast(Motion& m, float rot[2], const double from[3], float x_rot, float y_rot, const double drawn[6]) {
    const double y = static_cast<double>(-y_rot * 0.017453292f - 3.1415927f), x = static_cast<double>(-x_rot * 0.017453292f);
    const float y_cos = mth_cos(y), y_sin = mth_sin(y), x_cos = -mth_cos(x), x_sin = mth_sin(x);
    m.pos[0] = from[0] - static_cast<double>(y_sin) * 0.3;
    m.pos[1] = from[1];
    m.pos[2] = from[2] - static_cast<double>(y_cos) * 0.3;
    // "Mth.clamp(-(xSin / xCos), -5.0F, 5.0F)"
    const float up = -(x_sin / x_cos);
    const double way[3] = {static_cast<double>(-y_sin), static_cast<double>(up < -5.0f ? -5.0f : std::min(up, 5.0f)),
                           static_cast<double>(-y_cos)};
    const double dist = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    // "0.6 / dist + this.random.triangle(0.5, 0.0103365)"
    for (u32 a = 0; a < 3; ++a) m.vel[a] = way[a] * (0.6 / dist + (0.5 + 0.0103365 * (drawn[2 * a] - drawn[2 * a + 1])));
    rot[0] = y_rot, rot[1] = x_rot;
    set_rot(rot, yaw_of(m.vel), pitch_of(m.vel));
}

void hook_look(World& w, const Motion& m, const Body& b, Flight& f) {
    look_around(w, kHook, m);
    look_along(w, m, b, m.vel, f);
}

void hook_stops_short(Motion& m, const double at[3]) {
    const double x = at[0] - m.pos[0], y = at[1] - m.pos[1], z = at[2] - m.pos[2];
    const double far = x * x + y * y + z * z;
    normalize(m.vel);
    for (double& v : m.vel) v = v * far;
}

void hook_bobs(Motion& m, double over, float drawn) {
    double force = over;
    if (std::fabs(force) < 0.01) force = force + (force > 0 ? 1.0 : force < 0 ? -1.0 : force) * 0.1;  // Math.signum
    m.vel[0] = m.vel[0] * 0.9;
    m.vel[1] = m.vel[1] - force * static_cast<double>(drawn) * 0.2;
    m.vel[2] = m.vel[2] * 0.9;
}

void hook_move(World& w, Motion& m, Body& b, bool falls, bool flies, const double old_pos[3], float rot[2]) {
    if (falls && !b.on_ground) m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -kHook.gravity, m.vel[2] = m.vel[2] + 0.0;
    look_around(w, kHook, m);
    move(w, kHook, m, b, m.vel[0], m.vel[1], m.vel[2]);
    apply_effects_from_blocks(w, kHook, m, b, old_pos);
    turn_along(m.vel, rot);
    if (flies && (b.on_ground || b.horizontal_collision)) m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
    for (double& v : m.vel) v = v * 0.92;
}

Fate shot_base_tick(World& w, const Kind& k, Motion& m, Body& b) { return base_tick(w, k, m, b); }

Fate still_tick(World& w, const Kind& k, Motion& m, Body& b) {
    look_around(w, k, Motion{{m.pos[0], m.pos[1], m.pos[2]}, {0, 0, 0}});  // (its velocity takes it nowhere)
    return base_tick(w, k, m, b);
}

Fate throwable_tick(World& w, const Kind& k, Motion& m, Body& b, float rot[2], Flight& f) {
    throwable_begin(w, k, m, b, f);
    const double from[3] = {f.from[0], f.from[1], f.from[2]};
    throwable_move(w, k, m, b, from, f.to, rot);
    return shot_base_tick(w, k, m, b);
}

void hurting_begin(World& w, const Kind& k, Motion& m, Body& b, double power, Flight& f) {
    // applyInertia, in water as of its last base tick: faster along the way it goes by its power, then the drag.
    double way[3] = {m.vel[0], m.vel[1], m.vel[2]};
    normalize(way);  // Vec3.normalize
    const double inertia = static_cast<double>(b.in_water ? k.liquid_inertia : k.inertia);
    for (u32 a = 0; a < 3; ++a) m.vel[a] = (m.vel[a] + way[a] * power) * inertia;
    look_around(w, k, m);  // (for the velocity it moves by: the power has added to it)
    look_along(w, m, b, m.vel, f);
}

void hurting_move(World& w, const Kind& k, Motion& m, Body& b, const double from[3], const double at[3], float rot[2]) {
    // rotateTowardsMovement, of a velocity that is anything at all: turned the way it goes - "(float) (Mth.atan2(z, x) *
    // 57.2957763671875) + 90.0f" and "(float) (Mth.atan2(horizontalDistance, y) * 57.2957763671875) - 90.0f" - then a
    // fifth of the way there from where it was turned as the tick began (xRotO, yRotO: where it is turned still).
    if (m.vel[0] * m.vel[0] + m.vel[1] * m.vel[1] + m.vel[2] * m.vel[2] != 0.0) {
        const double sd = std::sqrt(m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2]);
        float to[2] = {rot[0], rot[1]};
        set_rot(to, static_cast<float>(mth_atan2(m.vel[2], m.vel[0]) * kDegrees) + 90.0f,
                static_cast<float>(mth_atan2(sd, m.vel[1]) * kDegrees) - 90.0f);
        set_rot(rot, lerp_rotation(rot[0], to[0]), lerp_rotation(rot[1], to[1]));
    }
    m.pos[0] = at[0], m.pos[1] = at[1], m.pos[2] = at[2];
    apply_effects_from_blocks(w, k, m, b, from);
}

namespace {

// AbstractArrow.shouldFall, of one that is in the ground: "level().noCollision(new AABB(position(), position()).inflate(0.06))".
bool arrow_should_fall(World& w, const Motion& m) {
    const Aabb about{{m.pos[0] - 0.06, m.pos[1] - 0.06, m.pos[2] - 0.06}, {m.pos[0] + 0.06, m.pos[1] + 0.06, m.pos[2] + 0.06}};
    return (w.open || world::no_collision(w.blocks, about, w.near)) && !wall_in(w, about);
}

// AbstractArrow.startFalling: three draws, each a fifth at the most of what it has of a velocity.
void arrow_start_falling(Motion& m, Arrow& a, float (*random_float)(void*), void* rng) {
    a.in_ground = false;
    const float x = random_float(rng), y = random_float(rng), z = random_float(rng);
    m.vel[0] = m.vel[0] * static_cast<double>(x * 0.2f);
    m.vel[1] = m.vel[1] * static_cast<double>(y * 0.2f);
    m.vel[2] = m.vel[2] * static_cast<double>(z * 0.2f);
    a.life = 0;
}

}  // namespace

bool arrow_pushed(World& w, Motion& m, Arrow& a, float (*random_float)(void*), void* rng) {
    if (!a.in_ground || !arrow_should_fall(w, m)) return false;
    arrow_start_falling(m, a, random_float, rng);
    return true;
}

ArrowTick arrow_begin(World& w, Motion& m, Body& b, Arrow& a, float rot[2], Flight& f, float (*random_float)(void*), void* rng) {
    const double movement[3] = {m.vel[0], m.vel[1], m.vel[2]};
    const bool physics = LIKELY(!b.no_physics);  // "boolean physicsEnabled = !isNoPhysics()"
    // (One without looks at no block on its way: its base tick alone reads any, where that ends.)
    look_around(w, kArrow,
                physics ? m : Motion{{m.pos[0] + movement[0], m.pos[1] + movement[1], m.pos[2] + movement[2]}, {0, 0, 0}});
    // "if (!blockState.isAir() && physicsEnabled)": inside the collision shape of the block it is in
    // (VoxelShape.toAabbs, each AABB.contains: its lower faces count, its upper do not), it is in the ground.
    const i32 bx = floor_i(m.pos[0]), by = floor_i(m.pos[1]), bz = floor_i(m.pos[2]);
    const BlockState in = block_at(w, {bx, by, bz});
    if (UNLIKELY(!world::is_air(in)) && physics) {
        world::NowBoxes own;
        const double origin[3] = {static_cast<double>(bx), static_cast<double>(by), static_cast<double>(bz)};
        for (const world::Box& box : world::collision_boxes_now(w.blocks, in, bx, by, bz, own)) {
            // "aabb.move(blockPos).contains(position)"
            bool contains = true;
            for (u32 axis = 0; axis < 3; ++axis)
                contains &= m.pos[axis] >= box.min[axis] + origin[axis] && m.pos[axis] < box.max[axis] + origin[axis];
            if (!contains) continue;
            m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
            a.in_ground = true;
            break;
        }
    }
    if (a.shake > 0) --a.shake;
    // "if (isInWaterOrRain()) clearFire()": ahead of what the blocks and the rain do to it at the end of its way (apply_effects),
    // which find nothing left that burns - so the rain puts one out unheard.
    if (b.in_water || (UNLIKELY(b.fire_ticks > 0) && w.rains_at != nullptr && in_rain(w, kArrow, m)))
        b.fire_ticks = std::min(0, b.fire_ticks);
    if (a.in_ground && physics) {
        ArrowTick tick = ArrowTick::kInGround;
        // "if (lastState != blockState && shouldFall()) startFalling(); else tickDespawn();" - the block it is
        // in against the one it hit, which it stands a twentieth of a block out of: nearly always another.
        if (!(a.has_last_state && a.last_state == in) && arrow_should_fall(w, m)) {
            arrow_start_falling(m, a, random_float, rng);
        } else if (LIKELY(!a.stays) && ++a.life >= w.arrow_life) {  // tickDespawn
            tick = ArrowTick::kGone;
        }
        ++a.in_ground_time;
        if (tick != ArrowTick::kGone) apply_effects_from_blocks(w, a.in_ground ? kArrowInGround : kArrow, m, b, m.pos);
        b.shows_fire = b.fire_ticks > 0;  // setSharedFlagOnFire
        return tick;
    }
    a.in_ground_time = 0;
    // In water: "applyInertia(getWaterInertia())" - of its velocity; this tick's way is the one it had.
    if (UNLIKELY(b.in_water)) {
        const double inertia = static_cast<double>(a.water_inertia);
        m.vel[0] = m.vel[0] * inertia, m.vel[1] = m.vel[1] * inertia, m.vel[2] = m.vel[2] * inertia;
    }
    // "setXRot(lerpRotation(getXRot(), xRot)); setYRot(lerpRotation(getYRot(), yRot))" - without physics "Mth.atan2(-movement.x,
    // -movement.z)"
    const double came[3] = {-movement[0], movement[1], -movement[2]};
    const float pitch = lerp_rotation(rot[1], pitch_of(movement)), yaw = lerp_rotation(rot[0], yaw_of(physics ? movement : came));
    set_rot(rot, yaw, pitch);
    if (UNLIKELY(!physics)) {  // "setPos(originalPosition.add(movement)); applyEffectsFromBlocks()": none, of such a one
        for (u32 axis = 0; axis < 3; ++axis) f.from[axis] = m.pos[axis], f.to[axis] = m.pos[axis] + movement[axis];
        f.block = {};
        return ArrowTick::kFlies;
    }
    look_along(w, m, b, movement, f);
    return ArrowTick::kFlies;
}

void arrow_move(World& w, Motion& m, Body& b, const double from[3], const double at[3]) {
    m.pos[0] = at[0], m.pos[1] = at[1], m.pos[2] = at[2];
    // "applyEffectsFromBlocks(initialPosition, nextLocation)": that one leg, whatever else it did this tick.
    Movement leg;
    for (u32 a = 0; a < 3; ++a) leg.from[a] = from[a], leg.to[a] = at[a];
    leg.ordered = false, leg.z_first = false;
    const double y = way_up(&leg, 1, 0.0);
    apply_effects(w, kArrow, m, b, &leg, 1, from, &y);
}

void arrow_stick(Motion& m, Arrow& a, BlockState hit) {
    a.last_state = hit, a.has_last_state = true;
    // "setPos(position().subtract(new Vec3(signum(x), signum(y), signum(z)).scale(0.05000000074505806)))"
    for (u32 axis = 0; axis < 3; ++axis) {
        const double v = m.vel[axis];
        const double sign = v > 0 ? 1.0 : v < 0 ? -1.0 : v;  // Math.signum: a zero (and what is no number) is itself
        m.pos[axis] = m.pos[axis] - sign * 0.05000000074505806;
    }
    m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
    a.in_ground = true;
    a.shake = 7;
}

Fate arrow_end(World& w, Motion& m, Body& b, const Arrow& a) {
    if (!b.in_water) {  // "applyInertia(getAirDrag())"
        const double inertia = static_cast<double>(0.99f);
        m.vel[0] = m.vel[0] * inertia, m.vel[1] = m.vel[1] * inertia, m.vel[2] = m.vel[2] * inertia;
    }
    if (!a.in_ground && !b.no_gravity && LIKELY(!b.no_physics))  // applyGravity
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -kArrow.gravity, m.vel[2] = m.vel[2] + 0.0;
    return base_tick(w, a.in_ground ? kArrowInGround : kArrow, m, b);
}

void trident_drawn(Motion& m, const double eye[3], i32 loyalty) {
    const double by = static_cast<double>(loyalty);
    double way[3];  // "currentOwner.getEyePosition().subtract(position())"
    for (u32 a = 0; a < 3; ++a) way[a] = eye[a] + -m.pos[a];
    m.pos[1] = m.pos[1] + way[1] * 0.015 * by;
    const double accel = 0.05 * by;
    normalize(way);
    for (u32 a = 0; a < 3; ++a) m.vel[a] = m.vel[a] * 0.95 + way[a] * accel;
}

Fate arrow_tick(World& w, Motion& m, Body& b, Arrow& a, float rot[2], float (*random_float)(void*), void* rng) {
    Flight f;
    const ArrowTick tick = arrow_begin(w, m, b, a, rot, f, random_float, rng);
    if (tick != ArrowTick::kFlies) return tick == ArrowTick::kGone ? Fate::kGone : Fate::kStays;
    arrow_move(w, m, b, f.from, f.to);
    if (f.block.hit) {
        const BlockState hit = w.blocks.block(f.block.x, f.block.y, f.block.z);
        if (!world::is_air(hit)) arrow_stick(m, a, hit);
    }
    return arrow_end(w, m, b, a);
}

namespace {

// LivingEntity.getFluidFallingAdjustedMovement: in a fluid it sinks by a sixteenth of gravity a
// tick - and, once it nearly lies still, by 0.003 flat.
ALWAYS_INLINE double fluid_falling_adjusted(const Kind& k, double gravity, bool falling, double y) {
    if (gravity == 0 || UNLIKELY(k.sprints)) return y;
    if (falling && std::fabs(y - 0.005) >= 0.003 && std::fabs(y - gravity / 16.0) < 0.003) return -0.003;
    return y - gravity / 16.0;
}

// LivingEntity.jumpOutOfFluid: against a wall, with room above it, it is lifted out - what jumps, swims, or is driven.
ALWAYS_INLINE void jump_out_of_fluid(World& w, const Kind& k, Motion& m, const Body& b, const Steer* s, double old_y) {
    if (!b.horizontal_collision) return;
    // "if (isJumping() || isSwimming() || hasControllingPassenger())"
    if (!((s && s->jumping) || b.swimming || k.swims || k.driven)) return;
    // Entity.isFree: no block and no wall that lives in the way of its box moved there, and no fluid in it
    const Aabb box = world::moved(box_of(k, m.pos), m.vel[0], ((m.vel[1] + 0.6000000238418579) - m.pos[1]) + old_y, m.vel[2]);
    if (world::no_collision(w.blocks, box, world::kAskSections, who_of(k, m, b)) && !wall_in(w, m, box) &&
        !contains_liquid(w, box))
        m.vel[1] = 0.30000001192092896;
}

// Entity.moveRelative(speed, input): the input, at `speed` blocks a tick, turned the way the entity looks,
// is added to its velocity - Vec3.ZERO for an input too short to move (getInputVector).
ALWAYS_INLINE void move_relative(Motion& m, const Steer* s, float speed, float yaw) {
    if (LIKELY(!s || !s->moves())) {
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + 0.0, m.vel[2] = m.vel[2] + 0.0;
        return;
    }
    double in[3] = {static_cast<double>(s->xxa), static_cast<double>(s->yya), static_cast<double>(s->zza)};
    // "(length > 1 ? input.normalize() : input).scale(speed)"
    if (in[0] * in[0] + in[1] * in[1] + in[2] * in[2] > 1.0) normalize(in);
    const double scale = static_cast<double>(speed);
    in[0] = in[0] * scale, in[1] = in[1] * scale, in[2] = in[2] * scale;
    const double sin = static_cast<double>(mth_sin(static_cast<double>(yaw * 0.017453292f)));
    const double cos = static_cast<double>(mth_cos(static_cast<double>(yaw * 0.017453292f)));
    m.vel[0] = m.vel[0] + (in[0] * cos - in[2] * sin);
    m.vel[1] = m.vel[1] + in[1];
    m.vel[2] = m.vel[2] + (in[2] * cos + in[0] * sin);
}

// Vec3i.closerToCenterThan(position(), 20.0), of the block a turtle goes home to.
bool near_berth(const Motion& m, const Body& b) {
    const double dx = static_cast<double>(b.berth[0]) + 0.5 - m.pos[0], dy = static_cast<double>(b.berth[1]) + 0.5 - m.pos[1],
                 dz = static_cast<double>(b.berth[2]) + 0.5 - m.pos[2];
    return dx * dx + dy * dy + dz * dz < 20.0 * 20.0;
}

// LivingEntity.onClimbable, asked again where its move has ended: travelInAir and travelInWater ask it behind their move, and
// isPushable once the tick is over. (Of what grips alone: a spider's is a flag, and a player's feet are where its client has
// them.)
ALWAYS_INLINE void find_hold(const World& w, const Kind& k, const Motion& m, Body& b) {
    if (LIKELY(!k.grips) || !w.climbs_at) return;
    b.climbs = !w.open && w.climbs_at(w.level, floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2]));
}

// LivingEntity.travelInFluid: travelInWater - or what its class has in its place - and travelInLava.
void travel_in_fluid(World& w, const Kind& k, Motion& m, Body& b, const Steer* s, float yaw) {
    const bool falling = !(m.vel[1] > 0);
    const double old_y = m.pos[1];
    const double gravity = effective_gravity(k, b, m.vel[1]);  // "baseGravity = getEffectiveGravity()": before it moves
    // travelInWater: "waterWalker = (float) WATER_MOVEMENT_EFFICIENCY; if (!onGround()) waterWalker *=
    // 0.5f" - on the ground or not as it is before it moves.
    float water_walker = static_cast<float>(k.water_efficiency);
    if (!b.on_ground) water_walker *= 0.5f;
    if (b.in_water) {
        // "if (waterWalker > 0) { slowDown += (0.54600006f - slowDown) * waterWalker; speed += (getSpeed() -
        // speed) * waterWalker; }"
        float slow_down = UNLIKELY(k.sprints) ? 0.9f : k.water_slow_down;  // "isSprinting() ? 0.9f : getWaterSlowDown()"
        float speed = 0.02f;
        if (water_walker > 0.0f) {
            slow_down += (0.54600006f - slow_down) * water_walker;
            speed += ((s ? s->speed : 0.0f) - speed) * water_walker;
        }
        if (UNLIKELY(b.dolphins_grace)) slow_down = 0.96f;  // "if (hasEffect(MobEffects.DOLPHINS_GRACE)) slowDown = 0.96f"
        if (k.water_travel == gp::kWaterGlide ||
            (UNLIKELY(k.water_travel == gp::kWaterSwims) && under_water(b) && b.wants_to_swim)) {
            // What swims (gen_physics.WATER_TRAVEL): "moveRelative(getSpeed(), input); move(...)" - of some a number in the place
            // of its speed -, nine tenths of it is left, and one that is after nobody sinks: "add(0.0, -0.005, 0.0)".
            move_relative(m, s, k.water_push != 0.0f ? k.water_push : s ? s->speed : 0.0f, yaw);
            move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
            m.vel[0] = m.vel[0] * 0.9, m.vel[1] = m.vel[1] * 0.9, m.vel[2] = m.vel[2] * 0.9;
            if (k.water_sink != 0.0 && !b.keeps_up && !(UNLIKELY(b.has_berth) && near_berth(m, b)))
                m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -k.water_sink, m.vel[2] = m.vel[2] + 0.0;
            return;
        }
        move_relative(m, s, speed, yaw);
        move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
        find_hold(w, k, m, b);
        // "if (horizontalCollision && onClimbable()) movement = new Vec3(movement.x, 0.2, movement.z)"
        if (UNLIKELY(b.climbs) && (k.wall_climber || k.player || k.grips) && b.horizontal_collision) m.vel[1] = 0.2;
        const double slow = static_cast<double>(slow_down);
        const double y = m.vel[1] * 0.800000011920929;
        m.vel[0] = m.vel[0] * slow, m.vel[2] = m.vel[2] * slow;
        m.vel[1] = fluid_falling_adjusted(k, gravity, falling, y);
    } else {
        move_relative(m, s, 0.02f, yaw);  // travelInLava
        move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
        find_hold(w, k, m, b);
        if (!(fluid_height_of(b, world::fluid::kInLava) > k.jump_threshold)) {  // isFluidDeepEnoughToSwim(FluidTags.LAVA)
            const double y = m.vel[1] * 0.800000011920929;
            m.vel[0] = m.vel[0] * 0.5, m.vel[2] = m.vel[2] * 0.5;
            m.vel[1] = fluid_falling_adjusted(k, gravity, falling, y);
        } else {
            m.vel[0] = m.vel[0] * 0.5, m.vel[1] = m.vel[1] * 0.5, m.vel[2] = m.vel[2] * 0.5;
        }
        if (gravity != 0) m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + -gravity / 4.0, m.vel[2] = m.vel[2] + 0.0;
    }
    jump_out_of_fluid(w, k, m, b, s, old_y);
}

// LivingEntity.travelInFluid, all of it: what travelInWater or travelInLava did, then floatInLiquidWhileRidden
// - "if (isVehicle() && is(EntityTypeTags.CAN_FLOAT_WHILE_RIDDEN) && isFluidDeepEnoughToSwim(FluidTags.ENTITY_FLOATABLE))
// addDeltaMovement(0.0, 0.03999999910593033, 0.0)".
void travel_in_a_fluid(World& w, const Kind& k, Motion& m, Body& b, const Steer* s, float yaw) {
    travel_in_fluid(w, k, m, b, s, yaw);
    if (UNLIKELY(k.floats_ridden) && fluid_height_of(b, world::fluid::kFloatable) > k.jump_threshold)
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + 0.03999999910593033, m.vel[2] = m.vel[2] + 0.0;
    // SulfurCube.travelInFluid, behind it: "immersion = (getFluidHeight(isInWater() ? FluidTags.WATER : FluidTags.LAVA) -
    // getFluidJumpThreshold()) + (double) vibeAmount; if (immersion > 0.0) setDeltaMovement(getDeltaMovement().add(0.0,
    // Math.min(1.0, immersion) * 0.03999999910593033, 0.0))".
    if (UNLIKELY(k.buoyant)) {
        const double height = fluid_height_of(b, b.in_water ? world::fluid::kInWater : world::fluid::kInLava);
        const double immersion = (height - k.jump_threshold) + static_cast<double>(k.bobs);
        if (immersion > 0.0)
            m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + std::min(1.0, immersion) * 0.03999999910593033,
            m.vel[2] = m.vel[2] + 0.0;
    }
}

// LivingEntity.getJumpPower: "(float) JUMP_STRENGTH * getBlockJumpFactor() + getJumpBoostPower()" - the factor of the
// block it is in, or else of the one it stands on (honey). `multiplier`: getJumpPower(multiplier)'s.
ALWAYS_INLINE float jump_power(const World& w, const Kind& k, const Motion& m, const Body& b, float multiplier = 1.0f) {
    const float here = material(block_at(w, {floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])})).jump_factor;
    const float factor =
        static_cast<double>(here) == 1.0 ? material(block_at(w, on_pos(w, m, b, k.below_offset))).jump_factor : here;
    return k.jump_strength * multiplier * factor + (b.jump_boost ? 0.1f * static_cast<float>(b.jump_boost) : 0.0f);
}

}  // namespace

// LivingEntity.jumpFromGround: "if (!((jumpPower = getJumpPower()) <= 1.0E-5f)) setDeltaMovement(movement.x, Math.max(jumpPower,
// movement.y), movement.z); if (isSprinting()) addDeltaMovement(new Vec3(-Mth.sin(angle) * 0.2, 0.0, Mth.cos(angle) * 0.2));
// needsSync = true".
void jump_from_ground(const World& w, const Kind& k, Motion& m, Body& b, float yaw, float multiplier) {
    const float power = jump_power(w, k, m, b, multiplier);
    if (UNLIKELY(k.hops)) {
        // AbstractCubeMob.jumpFromGround: "setDeltaMovement(movement.x, (double) getJumpPower(), movement.z); needsSync = true"
        m.vel[1] = static_cast<double>(power + k.hop_more);
        b.needs_sync = true;
        return;
    }
    if (!(power > 1.0e-5f)) return;
    m.vel[1] = std::max(static_cast<double>(power), m.vel[1]);
    if (UNLIKELY(k.sprints)) {
        const double angle = static_cast<double>(yaw * 0.017453292f);
        m.vel[0] = m.vel[0] + static_cast<double>(-mth_sin(angle)) * 0.2;
        m.vel[1] = m.vel[1] + 0.0;
        m.vel[2] = m.vel[2] + static_cast<double>(mth_cos(angle)) * 0.2;
    }
    b.needs_sync = true;
}

namespace {

// LivingEntity.aiStep's "jump", of a Mob: in any fluid that is deep enough - off the ground in whatever there is of one:
// EntityFluidInteraction.getFluidsToJumpIn - it rises (Mob.jumpInLiquid: by
// 0.04 a tick if its navigation floats, else by 0.3; a bee's: by 0.01), else on the ground it jumps, and not again for ten ticks.
void jump(const World& w, const Kind& k, Motion& m, Body& b, Steer& s, float yaw) {
    if (!s.jumping) {
        s.no_jump_delay = 0;
        return;
    }
    const double deep = b.on_ground ? k.jump_threshold : 0.0;
    const bool water = b.water_height > deep, lava = b.lava_height > deep;
    if (UNLIKELY(water || lava)) {
        if (UNLIKELY(k.lava_leap != 0.0) && lava && !water) {
            // MagmaCube.jumpInLiquid: "if (fluidTypes.size() == 1 && fluidTypes.getFirst().is(FluidIds.LAVA)) {
            // setDeltaMovement(movement.x, (double) (0.22f + (float) getSize() * 0.05f), movement.z); needsSync = true; }"
            m.vel[1] = k.lava_leap;
            b.needs_sync = true;
            return;
        }
        const double lift = k.liquid_jump != 0 ? k.liquid_jump : s.floats ? 0.03999999910593033 : 0.3;
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + lift, m.vel[2] = m.vel[2] + 0.0;
    } else if (b.on_ground && s.no_jump_delay == 0) {
        jump_from_ground(w, k, m, b, yaw,
                         UNLIKELY(s.jump_tenths != 0) ? static_cast<float>(s.jump_tenths) / 10.0f / 0.42f : 1.0f);
        // Sniffer.jumpFromGround, behind its own classes' (which may have been too weak to do anything): "if
        // (moveControl.getSpeedModifier() > 0.0 && getDeltaMovement().horizontalDistanceSqr() < 0.01) moveRelative(0.1f, new
        // Vec3(0.0, 0.0, 1.0))" - and Rabbit's, up as well (Steer::pushes_up).
        if (UNLIKELY(s.pushes_off) && m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2] < 0.01) {
            Steer ahead;
            ahead.zza = 1.0f, ahead.yya = static_cast<float>(s.pushes_up) * 0.5f;
            move_relative(m, &ahead, 0.1f, yaw);
        }
        s.no_jump_delay = 10;
    }
}

// LivingEntity.travelFlying(input, fluidSpeed, airSpeed), which the travel of most of what flies is, in the place of
// all that LivingEntity's does: it goes where it is steered and drifts on, a little less every tick. Nothing pulls it down, no
// effect lifts it, and it climbs nothing.
void travel_flying(World& w, const Kind& k, Motion& m, Body& b, const Steer* s, float yaw) {
    const bool lava = in_lava(b), liquid = lava || b.in_water;
    // travelFlying(input, airSpeed): "travelFlying(input, 0.02f, airSpeed)"; a happy ghast's: as fast in both.
    const float speed = k.air_travel == gp::kAirByAttribute  ? k.air_speed
                        : liquid                             ? 0.02f
                        : k.air_travel == gp::kAirAtItsSpeed ? (s ? s->speed : 0.0f)
                                                             : k.air_speed;
    move_relative(m, s, speed, yaw);
    move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
    find_hold(w, k, m, b);
    // EntityFluidInteraction.getDrag, as it was before the move: that of the fluid that leaves it least.
    const double left = lava ? 0.5 : liquid ? 0.800000011920929 : 0.9100000262260437;
    m.vel[0] = m.vel[0] * left, m.vel[1] = m.vel[1] * left, m.vel[2] = m.vel[2] * left;
}

// LivingEntity.aiStep's "travel": travel(input). `s`: null for what nobody steers.
void travel_alone(World& w, const Kind& k, Motion& m, Body& b, const Steer* s, float yaw) {
    // Camel.travel, before LivingEntity's: "if (refuseToMove() && onGround()) { setDeltaMovement(getDeltaMovement()
    // .multiply(0.0, 1.0, 0.0)); input = input.multiply(0.0, 1.0, 0.0); }" - whatever pushed it, and wherever it wants to.
    Steer held;
    if (UNLIKELY(b.holds_still) && b.on_ground) {
        m.vel[0] = m.vel[0] * 0.0, m.vel[1] = m.vel[1] * 1.0, m.vel[2] = m.vel[2] * 0.0;
        if (s) held = *s, held.xxa = 0.0f, held.zza = 0.0f, s = &held;
    }
    // "if (hasEffect(MobEffects.SLOW_FALLING) || hasEffect(MobEffects.LEVITATION)) resetFallDistance()", before it travels.
    if (UNLIKELY(b.slow_falling || b.levitation)) b.fall_distance = 0;
    // Squid.travel: whatever holds it, it goes by its velocity, and that stays as it was.
    if (UNLIKELY(k.drifts)) return move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
    if (UNLIKELY(k.air_travel != gp::kAirLiving)) return travel_flying(w, k, m, b, s, yaw);

    // travel: in a fluid - LivingEntity.shouldTravelInFluid: "isInLiquid() && isAffectedByFluids() && !canStandOnFluid(
    // level().getFluidState(blockPosition()))": it is in water or lava, and does not stand on what is where its feet are (a
    // strider, on lava) - travelInFluid; else travelInAir.
    if (UNLIKELY(b.in_water || in_lava(b)) &&
        !(UNLIKELY(k.lava_walker) && world::holds_lava(block_at(w, {floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])})))) {
        travel_in_a_fluid(w, k, m, b, s, yaw);
        return;
    }
    const float block_friction = b.on_ground ? modified_friction(material(block_at(w, on_pos(w, m, b, k.below_offset))).friction,
                                                                 static_cast<float>(k.friction_modifier))
                                             : 1.0f;
    // handleRelativeFrictionAndCalculateMovement: moveRelative(getFrictionInfluencedSpeed(friction), input) -
    // on the ground its speed, more of it the less the block gives way ("getSpeed() * (0.21600002f /
    // (friction * friction * friction))", of a friction over 0.6); in the air LivingEntity.getFlyingSpeed.
    float speed = 0.02f;
    if (s && b.on_ground)
        speed = static_cast<double>(block_friction) > 0.6
                    ? s->speed * (0.21600002f / (block_friction * block_friction * block_friction))
                    : s->speed;
    const bool jumping = s && s->jumping;
    move_relative(m, s, speed, yaw);
    // handleOnClimbable, of what climbs (a spider at what it ran into, a player and what flies in what it can climb:
    // Body::climbs - LivingEntity.onClimbable by the block it is in is not ported of a mob that goes on foot): its fall is none,
    // it moves no faster than 0.15 a tick sideways and slides no faster down - and a player that sneaks not at all, but in
    // scaffolding.
    const bool climber = k.wall_climber || k.player || k.grips;
    if (UNLIKELY(b.climbs) && climber) {
        b.fall_distance = 0;
        m.vel[0] = std::clamp(m.vel[0], -0.15000000596046448, 0.15000000596046448);
        m.vel[2] = std::clamp(m.vel[2], -0.15000000596046448, 0.15000000596046448);
        m.vel[1] = std::max(m.vel[1], -0.15000000596046448);
        if (UNLIKELY(k.carefully) && m.vel[1] < 0.0 &&
            !(material(block_at(w, {floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])})).flags & gp::kAskedShape))
            m.vel[1] = 0.0;
    }
    move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
    find_hold(w, k, m, b);
    const bool climbs = UNLIKELY(b.climbs) && climber;
    // "if ((horizontalCollision || jumping) && (onClimbable() || wasInPowderSnow &&
    // PowderSnowBlock.canEntityWalkOnPowderSnow(this))) movement = new Vec3(movement.x, 0.2, movement.z)".
    if (UNLIKELY(climbs || b.was_in_powder_snow) && (b.horizontal_collision || jumping) &&
        (climbs || (b.was_in_powder_snow && (walks_on_snow(k) || b.leather_boots))))
        m.vel[1] = 0.2;
    double y = m.vel[1];
    // travelInAir: what levitates rises towards a twentieth of a block a tick a level, a fifth of
    // the way a tick - in the place of falling: "movementY += (0.05 * (amplifier + 1) - movement.y) * 0.2".
    if (UNLIKELY(b.levitation))
        y += (0.05 * static_cast<double>(b.levitation) - m.vel[1]) * 0.2;
    else
        y -= effective_gravity(k, b, m.vel[1]);
    // "if (shouldDiscardFriction()) setDeltaMovement(movement.x, movementY, movement.z)": nothing slows it, on the ground
    // neither (what is in the middle of a long jump).
    if (UNLIKELY(b.discard_friction)) {
        m.vel[1] = y;
        return;
    }
    const float drag_modifier = static_cast<float>(k.air_drag_modifier);
    const float air_drag = modified_friction(0.91f, drag_modifier);
    const float friction = block_friction * air_drag;
    const float vertical = UNLIKELY(k.all_ways) ? air_drag : modified_friction(0.98f, drag_modifier);
    m.vel[0] = m.vel[0] * static_cast<double>(friction);
    m.vel[1] = y * static_cast<double>(vertical);
    m.vel[2] = m.vel[2] * static_cast<double>(friction);
}

// ...and what follows it: applyEffectsFromBlocks.
void travel(World& w, const Kind& k, Motion& m, Body& b, const Steer* s, float yaw) {
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    travel_alone(w, k, m, b, s, yaw);
    apply_effects_from_blocks(w, k, m, b, old_pos);
}

}  // namespace

namespace {

// What a class does to its body behind LivingEntity's aiStep, or behind all of its tick.
//
// Bat.tick: "if (isResting()) { setDeltaMovement(Vec3.ZERO); setPosRaw(getX(), Mth.floor(getY()) + 1.0 - getBbHeight(), getZ());
// } else setDeltaMovement(getDeltaMovement().multiply(1.0, 0.6, 1.0))".
NOINLINE void hang(const Kind& k, Motion& m, const Body& b) {
    if (b.hangs) {
        m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
        m.pos[1] = static_cast<double>(floor_i(m.pos[1])) + 1.0 - static_cast<double>(k.height);
    } else {
        m.vel[0] = m.vel[0] * 1.0, m.vel[1] = m.vel[1] * k.tick_keeps, m.vel[2] = m.vel[2] * 1.0;
    }
}
// Chicken.aiStep, behind LivingEntity's: "if (!onGround() && movement.y < 0.0) setDeltaMovement(movement.multiply(1.0,
// 0.6, 1.0))" - what is left of the tick's fall is cut, every tick it is in the air. (Parrot.calculateFlapping: the same.)
ALWAYS_INLINE void flutter(const Kind& k, Motion& m, Body& b) {
    if (UNLIKELY(k.passes_walls)) b.no_physics = false;  // Vex.tick: "noPhysics = true; super.tick(); noPhysics = false"
    if (UNLIKELY(k.tick_keeps != 1.0)) return hang(k, m, b);
    if (LIKELY(k.fall_kept == 1.0)) return;
    // "flapSpeed += (onGround() ? -1.0f : 4.0f) * 0.3f; flapSpeed = Mth.clamp(flapSpeed, 0.0f, 1.0f)" - a parrot's: "(!onGround()
    // && !isPassenger() ? 4 : -1)" (one that rides takes no steps: Game::tick_living).
    const bool folded = b.on_ground || (UNLIKELY(k.all_ways) && !k.steps);
    b.flap_speed = std::clamp(b.flap_speed + (folded ? -1.0f : 4.0f) * 0.3f, 0.0f, 1.0f);
    if (b.on_ground || !(m.vel[1] < 0.0)) return;
    m.vel[0] = m.vel[0] * 1.0, m.vel[1] = m.vel[1] * k.fall_kept, m.vel[2] = m.vel[2] * 1.0;
}

// LivingEntity.baseTick, as far as it is a body's.
ALWAYS_INLINE Fate base_of_living(World& w, const Kind& k, Motion& m, Body& b) {
    if (UNLIKELY(k.passes_walls)) b.no_physics = true;  // (until the end of its tick: flutter)
    look_around(w, k, m);
    b.was_in_powder_snow = b.in_powder_snow;
    if (UNLIKELY(base_tick(w, k, m, b) == Fate::kGone)) return Fate::kGone;
    // LivingEntity.baseTick, behind Entity's: is its head in a wall - and its eyes in water, as
    // the look at the fluids just now found them (what follows looks again, where it has moved to).
    if (UNLIKELY(!w.open) && in_wall(w, k, m, b)) b.hurts |= kHurtInWall;
    if (UNLIKELY(eyes_in_fluid(b, world::fluid::kInWater))) b.hurts |= kEyesInWater;
    // handleAirSupply, of what breathes water: "isAlive() && !isInWater()" - an axolotl's: "!isInWaterOrRain()".
    if (UNLIKELY(k.gills != gd::kGillsNone && k.gills != gd::kLungsAtOnce) && !b.in_water &&
        !(k.gills == gd::kGillsRain && w.rains_at != nullptr && in_rain(w, k, m)))
        b.hurts |= kDry;
    return Fate::kStays;
}

// LivingEntity.aiStep down to "ai": what is left of the velocity.
ALWAYS_INLINE void settle(const Kind& k, Motion& m, const Body& b) {
    // Blaze.aiStep, before LivingEntity's: "if (!onGround() && getDeltaMovement().y < 0.0)
    // setDeltaMovement(getDeltaMovement().multiply(1.0, 0.6, 1.0))" - of the fall its last tick and this base tick left.
    if (UNLIKELY(k.fall_kept_first != 1.0) && !b.on_ground && m.vel[1] < 0.0)
        m.vel[0] = m.vel[0] * 1.0, m.vel[1] = m.vel[1] * k.fall_kept_first, m.vel[2] = m.vel[2] * 1.0;
    // LivingEntity.aiStep: what is left of a velocity under 0.003 a tick is dropped.
    if (std::fabs(m.vel[0]) < 0.003) m.vel[0] = 0;
    if (std::fabs(m.vel[2]) < 0.003) m.vel[2] = 0;
    if (std::fabs(m.vel[1]) < 0.003) m.vel[1] = 0;
}

}  // namespace

// (Of who is on a lead alone; who is not has both in one: living_begin.)
Fate living_base(World& w, const Kind& k, Motion& m, Body& b) { return base_of_living(w, k, m, b); }

void living_settle(World& w, const Kind& k, Motion& m, const Body& b) {
    settle(k, m, b);
    look_around(w, k, m);  // (a pull reaches further than what living_base looked about for)
}

Fate living_begin(World& w, const Kind& k, Motion& m, Body& b) {
    if (UNLIKELY(base_of_living(w, k, m, b) == Fate::kGone)) return Fate::kGone;
    settle(k, m, b);
    return Fate::kStays;
}

float angular_friction(const World& w, const Motion& m, const Body& b) {
    if (b.on_ground) return material(block_at(w, on_pos(w, m, b, 0.500001f))).friction * 0.91f;
    return b.in_water || in_lava(b) ? 0.8f : 0.91f;  // isInLiquid
}

void living_move(World& w, const Kind& k, Motion& m, Body& b, Steer& s, float yaw) {
    // (LivingEntity.aiStep begins with it; nothing between there and here reads it.)
    if (s.no_jump_delay > 0) --s.no_jump_delay;
    jump(w, k, m, b, s, yaw);
    // What it reads was looked at for the velocity it had: a jump and an input reach further.
    Motion reach = m;
    const double more = static_cast<double>(std::fabs(s.speed) + k.water_push) + 0.02;
    reach.vel[0] = std::fabs(reach.vel[0]) + more, reach.vel[1] = std::fabs(reach.vel[1]) + more;
    reach.vel[2] = std::fabs(reach.vel[2]) + more;
    look_around(w, k, reach);
    travel(w, k, m, b, &s, yaw);
    flutter(k, m, b);
}

void stroke(World& w, const Kind& k, Motion& m, Body& b, const Steer& s, float speed, float yaw) {
    move_relative(m, &s, speed, yaw);
    look_around(w, k, m);
    move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
    b.stroked = true;
}

void living_stay(World& w, const Kind& k, Motion& m, Body& b, bool falls) {
    const double old_pos[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (UNLIKELY(b.slow_falling || b.levitation)) b.fall_distance = 0;
    apply_effects_from_blocks(w, k, m, b, old_pos, falls);
    flutter(k, m, b);
}

Fate living_tick(World& w, const Kind& k, Motion& m, Body& b) {
    if (UNLIKELY(living_begin(w, k, m, b) == Fate::kGone)) return Fate::kGone;
    living_drift(w, k, m, b);
    return Fate::kStays;
}

void living_drift(World& w, const Kind& k, Motion& m, Body& b) {
    // Mob.serverAiStep, what of it is no mind: MoveControl.tick, which lets a frog float up in
    // water and a drowned sink - every tick, whatever the mob is after.
    if (UNLIKELY(k.control_in_water != 0) && b.in_water)
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + k.control_in_water, m.vel[2] = m.vel[2] + 0.0;
    if (UNLIKELY(k.control_off_ground != 0) && !b.on_ground)
        m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + k.control_off_ground, m.vel[2] = m.vel[2] + 0.0;
    if (UNLIKELY(w.wet)) look_around(w, k, m);  // (a current may have given it a velocity that reaches further)
    travel(w, k, m, b, nullptr, 0.0f);
    flutter(k, m, b);
}

// ---------------------------------------------------------------------------- a player's body

namespace {

// ServerPlayer.fallDamageResettingHack(position().subtract(movement)), of a way down: what of #fall_damage_resetting that way
// leads through, a portal its box comes by, end the fall it had until then; and water it comes by leaves nothing of it
// (visitedFluidDuringMovement). Every block between, with no end to them: "return true". (Nobody asks of a way that is longer
// than any: kFarthestSquared.)
void broken_on_the_way(World& w, const Kind& k, const Motion& at, Body& b, const double way[3]) {
    constexpr u32 kAny = world::Dimension::kFallBlocks | world::Dimension::kFluids | world::Dimension::kEntityBlocks;
    if (LIKELY(!(w.near & kAny))) return;
    const double* const to = at.pos;
    const double from[3] = {to[0] - way[0], to[1] - way[1], to[2] - way[2]};
    const Aabb box = box_of(k, to), began = box_of(k, from);
    if (w.near == world::kAskSections) {
        const Aabb all{{std::min(box.min[0], began.min[0]), box.min[1], std::min(box.min[2], began.min[2])},
                       {std::max(box.max[0], began.max[0]), began.max[1], std::max(box.max[2], began.max[2])}};
        if (!(w.blocks.holds(floor_i(all.min[0]) - 1, floor_i(all.min[1]) - 1, floor_i(all.min[2]) - 1, floor_i(all.max[0]) + 1,
                             floor_i(all.max[1]) + 1, floor_i(all.max[2]) + 1) &
              kAny))
            return;
    }
    blocks_between(from, to, box, w.scratch.along, [&](i32 x, i32 y, i32 z, i32, auto&&) {
        const BlockState s = w.blocks.block(x, y, z);
        if (LIKELY(s == world::kAir)) return true;
        if (UNLIKELY(portal_breaks_falls(w, s) || (breaks_falls(s) && leads_through(from, to, x, y, z)))) end_fall(b);
        if (const world::FluidState f = world::fluid_of(s);
            UNLIKELY(f) && !b.touched_water && world::fluid_family(f) == world::fluid::kWaterFamily &&
            collided_with_fluid(k, from, to, x, y, z, world::fluid_height(w.blocks, f, x, y, z)))
            b.touched_water = true;
        return true;
    });
}

}  // namespace

bool glides_through(BlockState state) { return gp::kTagged[state] & gp::kGlideThrough; }

bool player_moved(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, const double from[3], bool on_ground, float yaw,
                  Movement& leg, Checked& check) {
    check.wrong = check.put_back = false;
    const double d[3] = {m.pos[0] - from[0], m.pos[1] - from[1], m.pos[2] - from[2]};
    for (u32 a = 0; a < 3; ++a) leg.from[a] = from[a], leg.to[a] = m.pos[a];
    leg.ordered = true;
    leg.z_first = std::fabs(d[0]) < std::fabs(d[2]);
    if (b.no_physics) {  // (a spectator: Entity.move sets its position, and no more)
        own = {};
        for (u32 a = 0; a < 3; ++a) own.at[a] = m.pos[a];  // (it does not travel by itself: its way ends where it is)
        b.vertical_collision_below = false;
        m.vel[0] = m.vel[1] = m.vel[2] = 0;
        return false;
    }
    look_along(w, k, from, m.pos);
    Motion at;  // Entity as it is moved: from where it was, with the velocity the server has of it
    for (u32 a = 0; a < 3; ++a) at.pos[a] = from[a], at.vel[a] = m.vel[a];
    // "if (player.onGround() && !isOnGround && movedUpwards) player.jumpFromGround()", turned as it was before this packet
    const bool jumped = own.on_ground && !on_ground && d[1] > 0;
    if (UNLIKELY(jumped)) {
        if (const float power = jump_power(w, k, at, b); power > 1.0e-5f) {
            b.needs_sync = true;
            at.vel[1] = std::max(static_cast<double>(power), at.vel[1]);
            if (k.sprints && LIKELY(own.pushes < kJumpPushes)) {
                ++own.pushes;
                const double angle = static_cast<double>(yaw * 0.017453292f);
                at.vel[0] = at.vel[0] + static_cast<double>(-mth_sin(angle)) * 0.2;
                at.vel[2] = at.vel[2] + static_cast<double>(mth_cos(angle)) * 0.2;
            }
        }
    }
    // Entity.move(MoverType.PLAYER, new Vec3(xDist, yDist, zDist)): to where the client says it got, which its own world stopped
    // already. What held it (a cobweb) holds the way once more; who sneaks goes over no edge; and what is in the way here is.
    double way[3] = {d[0], d[1], d[2]};
    bool as_said = true;
    if (UNLIKELY(b.stuck[0] * b.stuck[0] + b.stuck[1] * b.stuck[1] + b.stuck[2] * b.stuck[2] > 1.0e-7)) {
        for (u32 a = 0; a < 3; ++a) way[a] = way[a] * b.stuck[a], b.stuck[a] = 0, at.vel[a] = 0;
        as_said = false;
    }
    b.on_ground = own.on_ground;
    const double far = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (UNLIKELY(k.carefully) && !k.flies && !(way[1] > 0) && (way[0] != 0 || way[2] != 0)) {
        const double x = way[0], z = way[2];
        back_off_from_edge(w, k, at, b, way[0], way[2], kEnoughBeside);
        as_said &= way[0] == x && way[2] == z;
    }
    double mv[3] = {way[0], way[1], way[2]};
    bool met = false;
    // (A way that is longer than any - nobody asked how long: a game rule says so, or the game stands still - is not looked at,
    // and so is not wrong. Vanilla looks at every block of the box that lies between, and is not heard of again.)
    if (LIKELY(far <= kFarthestSquared)) {
        if (way[0] != 0 || way[1] != 0 || way[2] != 0) met = sweep(w, k, at, b, way, mv);
    } else {
        met = true;
    }
    const double len2 = mv[0] * mv[0] + mv[1] * mv[1] + mv[2] * mv[2];
    if (LIKELY(len2 > 1.0e-7 || (way[0] * way[0] + way[1] * way[1] + way[2] * way[2]) - len2 < 1.0e-7)) {
        for (u32 a = 0; a < 3; ++a) at.pos[a] = at.pos[a] + mv[a];
    }
    for (u32 a = 0; a < 3; ++a) leg.to[a] = at.pos[a];
    leg.z_first = std::fabs(way[0]) < std::fabs(way[2]);
    // "if (movedVertically || isLocalInstanceAuthoritative()) setOnGroundWithMovement(verticalCollisionBelow, ...)": by a way
    // with no height it stays on the ground, and on the block that held it up where it came from - which is the one that is
    // heard; by any other it is off it, for its client stopped where the ground is and there is no collision left to find -
    // unless it says that it is in the ground.
    if (way[1] != 0) {
        b.vertical_collision = way[1] != mv[1];
        b.vertical_collision_below = b.vertical_collision && way[1] < 0;
        b.on_ground = b.vertical_collision_below;
    }
    if (way[1] != 0 || !b.on_ground) check_supporting_block(w, k, at, b, b.on_ground, mv);
    const bool x_hit = !mth_equal(way[0], mv[0]), z_hit = !mth_equal(way[2], mv[2]);
    b.horizontal_collision = x_hit || z_hit;
    if (UNLIKELY((way[1] != 0 && b.vertical_collision) || b.horizontal_collision)) restitute(w, k, at, b, x_hit, z_hit, mv);
    if (LIKELY(far <= kFarthestSquared)) count_way(w, k, at, b, mv, len2);
    if (UNLIKELY(b.heard)) own.heard_at[0] = at.pos[0], own.heard_at[1] = at.pos[1], own.heard_at[2] = at.pos[2];
    if (UNLIKELY(at.vel[0] != 0 || at.vel[2] != 0) && !k.flies && !own.glides) {  // Player.getBlockSpeedFactor
        const float slowed = block_speed_factor(w, k, at, b);
        const double factor = static_cast<double>(slowed + static_cast<float>(k.movement_efficiency) * (1.0f - slowed));
        at.vel[0] = at.vel[0] * factor, at.vel[2] = at.vel[2] * factor;
    }
    check.wrong = !check.excused && beside(at.pos, m.pos);
    // Nothing stands about the way that was looked at, and that is all the way: nor does it where that ends.
    if (UNLIKELY(met || !as_said || check.wrong)) {
        const Motion was{{from[0], from[1], from[2]}, {at.vel[0], at.vel[1], at.vel[2]}};
        check.put_back = went_astray(w, k, was, at, b, m.pos, check.wrong);
    }
    if (UNLIKELY(check.put_back)) {
        // "teleport(start.x, start.y, start.z, targetYRot, targetXRot);
        // updateFallDistanceAndCheckFallDamageForClientControlledEntity(position().subtract(start), isOnGround)": with no
        // velocity, by no way at all - and down, if its client says so.
        const bool stands = b.on_ground;
        const double none[3] = {0.0, 0.0, 0.0};
        for (u32 a = 0; a < 3; ++a) at.pos[a] = from[a], at.vel[a] = 0;
        b.on_ground = on_ground;
        check_supporting_block(w, k, at, b, on_ground, none);
        count_client_fall(w, k, at, b, 0.0);
        b.on_ground = own.on_ground = stands;
        own.stands = false;
        for (u32 a = 0; a < 3; ++a) m.vel[a] = at.vel[a];
        return jumped;
    }
    for (u32 a = 0; a < 3; ++a) at.pos[a] = m.pos[a];  // absSnapTo(target)
    // setOnGroundWithMovement(isOnGround, horizontalCollision, clientDeltaMovement)
    b.on_ground = own.on_ground = on_ground;
    own.stands = check_supporting_block(w, k, at, b, on_ground, d);
    // updateFallDistanceAndCheckFallDamageForClientControlledEntity(clientDeltaMovement, isOnGround)
    if (d[1] < 0 && LIKELY(far <= kFarthestSquared)) broken_on_the_way(w, k, at, b, d);
    count_client_fall(w, k, at, b, d[1]);
    if (d[1] > 0 && !b.landed) end_fall(b);  // "if (movedUpwards) player.resetFallDistance()"
    for (u32 a = 0; a < 3; ++a) m.vel[a] = at.vel[a];
    return jumped;
}

namespace {

// LivingEntity.travelFallFlying, of one that looks that way: what it falls by takes it ahead, the more so the flatter it lies,
// and up where it looks up (updateFallFlyingMovement); no ground slows it. (Math.cos is the C library's here: its last bit.)
// Returns what a wall in its way hurts by (handleFallFlyingCollisions): nought or less for nothing.
float travel_fall_flying(World& w, const Kind& k, Motion& m, Body& b, float yaw, float pitch) {
    const float lean = pitch * 0.017453292f, turn = -yaw * 0.017453292f;  // getLookAngle: Entity.calculateViewVector
    const float y_cos = mth_cos(static_cast<double>(turn)), y_sin = mth_sin(static_cast<double>(turn));
    const float x_cos = mth_cos(static_cast<double>(lean));
    const double look_x = static_cast<double>(y_sin * x_cos), look_z = static_cast<double>(y_cos * x_cos);
    const double look = std::sqrt(look_x * look_x + look_z * look_z);          // lookHorLength
    const double goes = std::sqrt(m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2]);  // moveHorLength
    const double cos = std::cos(static_cast<double>(lean)), lift = cos * cos;  // liftForce
    double x = m.vel[0], y = m.vel[1] + effective_gravity(k, b, m.vel[1]) * (-1.0 + lift * 0.75), z = m.vel[2];
    if (y < 0 && look > 0) {
        const double convert = y * -0.1 * lift;
        x = x + look_x * convert / look, y = y + convert, z = z + look_z * convert / look;
    }
    if (lean < 0 && look > 0) {
        const double convert = goes * static_cast<double>(-mth_sin(static_cast<double>(lean))) * 0.04;
        x = x + -look_x * convert / look, y = y + convert * 3.2, z = z + -look_z * convert / look;
    }
    if (look > 0) x = x + (look_x / look * goes - x) * 0.1, z = z + (look_z / look * goes - z) * 0.1;
    m.vel[0] = x * 0.9900000095367432, m.vel[1] = y * 0.9800000190734863, m.vel[2] = z * 0.9900000095367432;
    look_around(w, k, m);  // (it may go faster than it came)
    move(w, k, m, b, m.vel[0], m.vel[1], m.vel[2]);
    if (LIKELY(!b.horizontal_collision)) return 0.0f;
    return static_cast<float>((goes - std::sqrt(m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2])) * 10.0 - 3.0);
}

// LivingEntity.aiStep of a ServerPlayer, from the velocity it cuts off down to travel(Vec3.ZERO) - Player.travel - and
// what ServerGamePacketListenerImpl.tickPlayer leaves of it: the player is put back where its client had it, and the
// velocity, the ground and the way that counts stay as the travel made them.
void travel_by_itself(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, float yaw, float pitch) {
    for (u32 a = 0; a < 3; ++a) own.at[a] = m.pos[a];
    own.wall = 0.0f, own.beside = false;
    // "if (is(EntityTypes.PLAYER)) { if (movement.horizontalDistanceSqr() < 9.0E-6) { dx = 0.0; dz = 0.0; } }"
    if (m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2] < 9.0e-6) m.vel[0] = m.vel[2] = 0;
    if (std::fabs(m.vel[1]) < 0.003) m.vel[1] = 0;
    const bool fluid = b.in_water || in_lava(b);
    const bool stuck = b.stuck[0] != 0 || b.stuck[1] != 0 || b.stuck[2] != 0;
    // Nearly everybody, nearly always: it stands, or walks on the flat, and all its velocity is a tick of gravity. That ends
    // on the block under it, and the next begins from nought. (Where there is no block, whatever its client says of the ground
    // or a teleport has, it travels as anybody: down onto who is a wall himself - a shulker, a boat: World::walls_in -, or
    // faster every tick, until its client answers, or is told what is there: Game::send_support_blocks.)
    if (LIKELY(own.stands && b.on_ground && m.vel[0] == 0 && m.vel[2] == 0 && m.vel[1] <= 0 && m.vel[1] >= -k.gravity &&
               !(fluid | stuck | b.climbs | b.slow_falling | k.flies | own.glides) && !b.levitation)) {
        if (m.vel[1] < 0)
            b.vertical_collision = b.vertical_collision_below = true;  // (Entity.move: of a way with a height in it)
        own.on_ground = true;
        if (UNLIKELY(b.move_dist > b.next_step) && k.steps && !k.carefully) {
            step_due(w, k, m, b, 0);
            for (u32 a = 0; a < 3; ++a) own.heard_at[a] = m.pos[a];
        }
        m.vel[1] = (0.0 - k.gravity) * static_cast<double>(modified_friction(0.98f, static_cast<float>(k.air_drag_modifier)));
        return;
    }
    if (UNLIKELY(own.glides)) {
        // updateFallFlying: checkFallDistanceAccumulation - who comes down no faster than that has not fallen far - and
        // "if (!canGlide()) setSharedFlag(7, false)"
        if (m.vel[1] > -0.5 && b.fall_distance > 1) b.fall_distance = 1;
        if (own.on_ground || k.flies || b.levitation || !own.wings) own.glides = false;
        // onClimbable: "if (isFallFlying() && state.is(BlockTags.CAN_GLIDE_THROUGH)) return false"
        if (own.glides && b.climbs && glides_through(block_at(w, {floor_i(m.pos[0]), floor_i(m.pos[1]), floor_i(m.pos[2])})))
            b.climbs = false;
    }
    if (UNLIKELY(k.flies) && m.vel[0] == 0 && m.vel[1] == 0 && m.vel[2] == 0) return;  // (as nearly always: it stays)
    if (UNLIKELY(k.swims)) {
        // "lookAngleY = getLookAngle().y; multiplier = lookAngleY < -0.2 ? 0.085 : 0.06; if (lookAngleY <= 0.0 || jumping ||
        // !level().getFluidState(BlockPos.containing(getX(), getY() + 1.0 - 0.1, getZ())).isEmpty()) ..."
        const double look = static_cast<double>(-mth_sin(static_cast<double>(pitch * 0.017453292f)));
        const BlockXyz above{floor_i(m.pos[0]), floor_i(m.pos[1] + 1.0 - 0.1), floor_i(m.pos[2])};
        if (look <= 0.0 || world::fluid_of(w.blocks.block(above.x, above.y, above.z)))
            m.vel[1] = m.vel[1] + (look - m.vel[1]) * (look < -0.2 ? 0.085 : 0.06);
    }
    // LivingEntity.travel, of a body that is thrown away behind it but for what follows.
    Body t = b;
    t.on_ground = own.on_ground;
    Motion moved = m;
    if (LIKELY(!(k.flies | own.glides | k.carefully))) {
        look_around(w, k, moved);  // (by the velocity as it is now)
        travel_alone(w, k, moved, t, nullptr, 0.0f);
    } else {
        Kind how = k;
        how.backs_off = k.carefully && !k.flies;
        if (k.flies | own.glides)
            how.movement_efficiency = 1.0;                   // Player.getBlockSpeedFactor: no block slows who flies or glides
        if (k.flies) t.in_water = false, t.lava_height = 0;  // isAffectedByFluids: "!abilities.flying"
        if (own.glides && !fluid && !b.climbs) {
            own.wall = travel_fall_flying(w, how, moved, t, yaw, pitch);
        } else {
            look_around(w, how, moved);
            travel_alone(w, how, moved, t, nullptr, 0.0f);
            if (!fluid) own.glides = false;  // travelFallFlying: "if (onClimbable()) { travelInAir(input); stopFallFlying(); }"
        }
        // Player.travel: "setDeltaMovement(getDeltaMovement().with(Direction.Axis.Y, originalMovementY * 0.6))"
        if (k.flies) moved.vel[1] = m.vel[1] * 0.6;
    }
    for (u32 a = 0; a < 3; ++a) m.vel[a] = moved.vel[a], b.stuck[a] = t.stuck[a], own.at[a] = moved.pos[a];
    own.on_ground = t.on_ground, own.beside = t.horizontal_collision;
    b.vertical_collision = t.vertical_collision, b.vertical_collision_below = t.vertical_collision_below;
    b.move_dist = t.move_dist, b.next_step = t.next_step;
    // It came down right where it is, of which its client has not said a word yet (it was put there): that block it stands on.
    if (!own.stands && t.on_ground && t.has_support && moved.pos[0] == m.pos[0] && moved.pos[2] == m.pos[2] &&
        mth_equal(moved.pos[1], m.pos[1])) {
        own.stands = b.has_support = true;
        for (u32 a = 0; a < 3; ++a) b.support[a] = t.support[a];
    }
    if (UNLIKELY(t.heard)) {
        b.heard = t.heard, b.step_on = t.step_on, b.swim_volume = t.swim_volume, b.step_from = t.step_from;
        for (u32 a = 0; a < 3; ++a) b.step_at[a] = t.step_at[a], own.heard_at[a] = moved.pos[a];
    }
    b.happened |= t.happened & kBounced;  // (at own.at)
}

}  // namespace

void player_base_tick(World& w, const Kind& k, Motion& m, Body& b) {
    if (UNLIKELY(!(std::fabs(m.vel[0]) + std::fabs(m.vel[1]) + std::fabs(m.vel[2]) <= kFastest)))
        for (double& v : m.vel) v = std::isfinite(v) ? std::clamp(v, -kFastest, kFastest) : 0.0;
    look_around(w, k, m);
    b.was_in_powder_snow = b.in_powder_snow;
    base_tick(w, k, m, b);
    if (UNLIKELY(!w.open) && in_wall(w, k, m, b)) b.hurts |= kHurtInWall;
    if (UNLIKELY(eyes_in_fluid(b, world::fluid::kInWater))) b.hurts |= kEyesInWater;
}

void player_travel(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, const Movement* legs, u32 count,
                   const double known[3], float yaw, float pitch) {
    own.pushes = 0;
    if (!b.no_physics) {
        travel_by_itself(w, k, m, b, own, yaw, pitch);
        // Entity.applyEffectsFromBlocks: the legs, one more to where it is if the last did not end
        // there (it was taken somewhere), or - none - the place it is in.
        Movement all[kPlayerLegs + 1];
        u32 n = 0;
        for (; n < count && n < kPlayerLegs; ++n) all[n] = legs[n];
        if (n != 0) {
            const double* to = all[n - 1].to;
            const double dx = to[0] - m.pos[0], dy = to[1] - m.pos[1], dz = to[2] - m.pos[2];
            if (dx * dx + dy * dy + dz * dz > 9.999999439624929e-11) {
                Movement& f = all[n++];
                for (u32 a = 0; a < 3; ++a) f.from[a] = to[a], f.to[a] = m.pos[a];
                f.ordered = false;
            }
        } else {
            Movement& f = all[n++];
            for (u32 a = 0; a < 3; ++a) f.from[a] = f.to[a] = m.pos[a];
            f.ordered = false;
        }
        // SweetBerryBushBlock.entityInside asks a player's known movement, not where it was.
        const double was[3] = {m.pos[0] + known[0], m.pos[1] + known[1], m.pos[2] + known[2]};
        const i32 fire_before = b.fire_ticks;
        // Block.stepOn is for who stands: whom a hit has just taken off the ground does not here, whatever its client, who has
        // not heard of it, last said - and slime would slow it.
        const bool said = b.on_ground;
        b.on_ground = said && own.on_ground;
        apply_effects(w, k, m, b, all, n, was, nullptr);  // (its fall is its packets': player_moved)
        b.on_ground = said;
        // "if (!isOnFire() && !wasIgnitedThisTick) setRemainingFireTicks(-getFireImmuneTicks())": a
        // player's are twenty (Player.getFireImmuneTicks) - which a fire it stands in counts up, one a tick.
        // (Here too, for the ticks in which no block is asked anything.)
        if (b.fire_ticks <= 0 && !(b.fire_ticks > fire_before)) b.fire_ticks = -20;
        // Player.makeStuckInBlock: "if (!abilities.flying)". (What holds it slows its next move here, as its client's.)
        if (UNLIKELY(k.flies)) b.stuck[0] = b.stuck[1] = b.stuck[2] = 0;
    } else {
        own = {};
        for (u32 a = 0; a < 3; ++a) own.at[a] = m.pos[a];  // (it does not travel by itself: its way ends where it is)
        b.vertical_collision_below = false;
        for (u32 a = 0; a < 3; ++a) m.vel[a] = b.stuck[a] = 0;
    }
}

void player_tick(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, const Movement* legs, u32 count, const double known[3],
                 float yaw, float pitch) {
    player_base_tick(w, k, m, b);
    player_travel(w, k, m, b, own, legs, count, known, yaw, pitch);
}

// ---------------------------------------------------------------------------- at rest

namespace {

ALWAYS_INLINE bool same_bits(double a, double b) { return std::bit_cast<u64>(a) == std::bit_cast<u64>(b); }

bool same_movement(const Movement& a, const Movement& b) {
    for (u32 i = 0; i < 3; ++i)
        if (!same_bits(a.from[i], b.from[i]) || !same_bits(a.to[i], b.to[i])) return false;
    return a.ordered == b.ordered && (!a.ordered || a.z_first == b.z_first);
}

float drew(void* flag) {  // an item at rest draws no random number: only one stuck in a block does
    *static_cast<bool*>(flag) = true;
    return 0.5f;
}

}  // namespace

AttributeValues default_attributes(u32 type) {
    namespace attr = proto::gen::attribute;
    const u8 supplier = attr::kSupplierOf[type];
    if (supplier == attr::kNoSupplier) return {0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0};  // (not alive: has none)
    const double* base = attr::kBase[supplier];
    return {base[attr::kGravity],
            base[attr::kStepHeight],
            base[attr::kFrictionModifier],
            base[attr::kAirDragModifier],
            base[attr::kBounciness],
            base[attr::kWaterMovementEfficiency],
            base[attr::kMovementEfficiency],
            base[attr::kBurningTime],
            base[attr::kJumpStrength],
            base[attr::kFlyingSpeed]};
}

Kind living_kind(u32 type, const AttributeValues& v) {
    const proto::gen::entity_type::Info& info = proto::gen::entity_type::kInfo[type];
    const gp::EntityPhysics& how = gp::kEntity[type];
    // maxUpStep: "(float) getAttributeValue(STEP_HEIGHT)"
    Kind k = living_kind(info.width, info.height, static_cast<float>(v.step_height), v.gravity);
    k.pushed_by_fluid = how.pushed_by_fluid;
    k.water_travel = how.water_travel;
    k.water_slow_down = how.water_slow_down;
    k.jump_threshold = how.jump_threshold;
    k.shallow_to_eyes = how.shallow_to_eyes;
    k.control_in_water = how.control_in_water;
    k.control_off_ground = how.control_off_ground;
    k.fall_kept = how.fall_kept;
    k.fall_kept_first = how.fall_kept_first;
    k.wall_climber = how.wall_climber;
    k.free_in_snow = how.free_in_snow;
    k.never_moves = how.never_moves;
    k.lava_walker = how.lava_walker;
    k.water_push = how.water_push;
    k.water_sink = how.water_sink;
    k.drifts = how.drifts;
    k.gills = gd::kEntity[type].gills;
    k.friction_modifier = v.friction_modifier;
    k.air_drag_modifier = v.air_drag_modifier;
    k.bounciness = v.bounciness;
    k.water_efficiency = v.water_movement_efficiency;
    k.movement_efficiency = v.movement_efficiency;
    k.burning_time = v.burning_time;
    k.jump_strength = static_cast<float>(v.jump_strength);
    k.eye_height = info.eye_height;
    k.pricked_by_bushes = type != proto::gen::entity_type::kFox && type != proto::gen::entity_type::kBee;
    k.type = static_cast<u16>(type);
    k.steps = proto::gen::steps::kRows[type].told;
    k.lands = proto::gen::steps::kRows[type].lands;
    const gp::Flight& air = gp::kFlight[type];
    k.flaps = air.flaps;
    k.air_travel = air.travel;
    // HappyGhast.travel: "speed = (float) getAttributeValue(Attributes.FLYING_SPEED) * 5.0f / 3.0f"
    k.air_speed = air.travel == gp::kAirByAttribute ? static_cast<float>(v.flying_speed) * 5.0f / 3.0f : air.speed;
    k.all_ways = air.all_ways, k.grips = air.grips, k.never_held = air.never_held, k.passes_walls = air.passes_walls;
    k.liquid_jump = air.liquid_jump, k.tick_keeps = air.tick_keeps;
    k.step_length = proto::gen::steps::kRows[type].next;
    return k;
}

const Kind& living_kind(u32 type) {
    struct Made {
        Kind of[proto::gen::entity_type::kCount];
        Made() {
            for (u32 t = 0; t < proto::gen::entity_type::kCount; ++t) of[t] = living_kind(t, default_attributes(t));
        }
    };
    static const Made made;
    return made.of[type];
}

bool same_state(const Motion& a, const Body& x, const Motion& b, const Body& y) {
    for (u32 i = 0; i < 3; ++i) {
        if (!same_bits(a.pos[i], b.pos[i])) return false;
        if (!same_bits(a.vel[i], b.vel[i]) && !(a.vel[i] == 0 && b.vel[i] == 0)) return false;
        if (!same_bits(x.stuck[i], y.stuck[i])) return false;
    }
    if (!same_bits(x.fall_distance, y.fall_distance)) return false;
    if (x.has_support != y.has_support || x.on_ground_no_blocks != y.on_ground_no_blocks || x.on_ground != y.on_ground ||
        x.horizontal_collision != y.horizontal_collision || x.vertical_collision != y.vertical_collision ||
        x.vertical_collision_below != y.vertical_collision_below || x.no_physics != y.no_physics ||
        x.no_gravity != y.no_gravity || x.needs_sync != y.needs_sync || x.sync_position != y.sync_position ||
        x.moves != y.moves || x.finals != y.finals)
        return false;
    if (x.in_water != y.in_water || x.touched_water != y.touched_water || x.first_tick != y.first_tick ||
        x.splashed != y.splashed || x.splash_volume != y.splash_volume || !same_bits(x.water_height, y.water_height) ||
        !same_bits(x.lava_height, y.lava_height) || x.fire_ticks != y.fire_ticks || x.fire_immune != y.fire_immune ||
        x.shows_fire != y.shows_fire || x.burned != y.burned || x.extinguished != y.extinguished ||
        x.lava_hurts != y.lava_hurts || x.fire_hurts != y.fire_hurts || x.soul_fire != y.soul_fire || x.happened != y.happened ||
        x.flap_speed != y.flap_speed)
        return false;
    // (Its eyes in water are a state it may rest in, and to be dry another - whether it holds its breath there, or gasps, is its
    // keeper's to say.)
    if (((x.hurts ^ y.hurts) & ~(kEyesInWater | kDry)) != 0 || x.landed != y.landed || x.eyes_in_water != y.eyes_in_water ||
        x.eyes_in_lava != y.eyes_in_lava || !same_bits(x.went_before, y.went_before) || x.in_powder_snow != y.in_powder_snow)
        return false;
    if (x.has_support && (x.support[0] != y.support[0] || x.support[1] != y.support[1] || x.support[2] != y.support[2]))
        return false;
    for (u32 i = 0; i < x.finals; ++i)
        if (!same_movement(x.last[i], y.last[i])) return false;
    return true;
}

bool item_rests(World& w, const Motion& m, const Body& b, u32 tick_count, i32 id, ItemRest& rest) {
    if (!b.on_ground || b.no_physics || b.no_gravity || b.sync_position) return false;
    if (!(std::fabs(m.vel[0]) < 1.0e-7 && std::fabs(m.vel[2]) < 1.0e-7)) return false;  // it still moves, if by a hair
    // What item_tick() multiplies by when the item is stopped by the ground it lies on.
    w.near = world::kAskSections, w.open = false, w.edge = true;
    rest.factor = static_cast<double>(block_speed_factor(w, kItem, m, b));
    rest.friction = static_cast<double>(0.98f * material(block_at(w, on_pos(w, m, b, kItem.below_offset))).friction);
    Motion real = m, guess = m;
    Body ticked = b, kept = b;
    bool random = false;
    for (u32 t = 1; t <= 4; ++t) {
        ticked.needs_sync = kept.needs_sync = false;
        if (item_tick(w, real, ticked, tick_count + t, id, drew, &random) == Fate::kGone || random) return false;
        if (UNLIKELY(ticked.stepped)) return false;  // (what it lies on is told of it in every tick: Block.stepOn)
        kept.needs_sync = item_rest_tick(guess.vel[0], guess.vel[1], guess.vel[2],
                                         static_cast<u32>(static_cast<i32>(tick_count + t) + id) & 3, rest);
        if (!same_state(real, ticked, guess, kept)) return false;
    }
    return !w.walled;
}

bool block_in_reach(const Motion& m, float width, float height, i32 x, i32 y, i32 z) {
    // BlockCollisions looks one cell beyond the box it is asked about, grown by 1e-7; a tick at
    // rest asks about the entity's box and about its fall of a tick, never more than 0.16 down.
    // Everything else such a tick reads - the block under it, the one it stands in - is inside.
    // One cell more for the neighbours of the block that was set.
    const Aabb box = world::entity_box(m.pos[0], m.pos[1], m.pos[2], width, height);
    const i32 at[3] = {x, y, z};
    for (u32 a = 0; a < 3; ++a) {
        const double low = box.min[a] - (a == 1 ? 0.25 : 1.0e-6), high = box.max[a] + 1.0e-6;
        if (at[a] < floor_i(low) - 2 || at[a] > floor_i(high) + 2) return false;
    }
    return true;
}

world::BlockState block_that_affects(const World& w, const Motion& m, const Body& b) {
    return block_at(w, on_pos(w, m, b, 0.500001f));
}

void set_on_ground(World& w, float width, float height, const Motion& m, Body& b, bool on_ground) {
    const Kind size{width, height, 0.0f, 0.0, 0.0f, false};  // only the box is asked for
    w.near = world::kAskSections, w.open = false, w.edge = true;
    b.on_ground = on_ground;
    check_supporting_block(w, size, m, b, on_ground, nullptr);
}

bool push_impulse(const double a_pos[3], const double b_pos[3], double& xa, double& za) {
    xa = b_pos[0] - a_pos[0];
    za = b_pos[2] - a_pos[2];
    double dd = std::max(std::fabs(xa), std::fabs(za));  // Mth.absMax
    if (!(dd >= 0.009999999776482582)) return false;
    dd = std::sqrt(dd);
    xa = xa / dd;
    za = za / dd;
    double pow = 1.0 / dd;
    if (pow > 1) pow = 1;
    xa = xa * pow;
    za = za * pow;
    xa = xa * 0.05000000074505806;
    za = za * 0.05000000074505806;
    return true;
}

}  // namespace phys
