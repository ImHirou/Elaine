// SPDX-License-Identifier: GPL-3.0-or-later
// A shulker and what it shoots (docs/conventions/mob-ai.md, "A class's own code"; docs/conventions/projectiles.md).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Shulker (tick, findNewAttachment, findAttachableSurface, canStayAt, isPositionBlocked, teleportSomewhere, setPos,
//     makeBoundingBox, getProgressAabb, getProgressDeltaAabb, getPhysicalPeek, getDefaultDimensions, updatePeekAmount,
//     onPeekAmountChange, setRawPeekAmount, hurtServer, hitByShulkerBullet, getHurtSound, playAmbientSound, move,
//     add / readAdditionalSaveData), Shulker.ShulkerLookControl, ShulkerBodyRotationControl,
//   Shulker.ShulkerAttackGoal, ShulkerPeekGoal, ShulkerNearestAttackGoal, ShulkerDefenseAttackGoal;
//   ShulkerBullet (the constructor, selectNextMoveDirection, checkDespawn, tick, onHitEntity, onHitBlock, onHit,
//     hurtServer, add / readAdditionalSaveData), ProjectileUtil.rotateTowardsMovement.
//
// A shulker never moves: its getDeltaMovement is nought and its setDeltaMovement does nothing, so its tick is one of a
// mob that stays where it is put (gen::physics::EntityPhysics::never_moves: Game::tick_living), in the middle of a
// block (setPos). What it shows - the face it sits on, how far it is open, its colour - is the entity's
// (entity::Cold::attach, state, variant); how far it is open by now (currentPeekAmount) is behind its mind, and its
// box is by that (Game::box_of). While it lives that box is a wall to whatever moves (canBeCollidedWith: Game::walls_in): it is
// stood on, walked into and lain on, and its lid lifts who stands on it.
//
// What is NOT here:
//   * the blocks an open shulker's lid is in, where it does not sit on a floor: the physics asks the blocks of a box
//     that stands on its place (a fluid, a fire);
//   * the scale attribute (its box is of the size it is made with). (A spawn egg's shulker_color is put on by
//     Game::take_stack_components, server/mobs/interact.cpp.)
#include <algorithm>
#include <array>
#include <cmath>

#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "phys/mth.hpp"
#include "phys/physics.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace cold = entity::cold;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace dmg = proto::gen::damage;
namespace flag = entity::flag;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kNoFace = 6;

// Shulker.COVERED_ARMOR_MODIFIER: "new AttributeModifier(Identifier.withDefaultNamespace("covered"), 20.0, ADD_VALUE)".
constexpr std::string_view kCovered = "minecraft:covered";

// ShulkerBullet: 0.3125 wide and high, "getDefaultGravity() { return 0.04; }".
constexpr phys::Kind kBullet{0.3125f, 0.3125f, 0.0f, 0.04, 0.500001f, false};

struct AttackState {
    i32 attack_time;  // attackTime
};
struct PeekState {
    i32 peek_time;  // peekTime
};

BlockPos step_of(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// Shulker.getPhysicalPeek: "0.5f - Mth.sin((0.5f + amount) * 3.1415927f) * 0.5f".
float physical_peek(float amount) { return 0.5f - phys::mth_sin(static_cast<double>((0.5f + amount) * 3.1415927f)) * 0.5f; }

// ---- JOML 1.10.9, as far as ShulkerLookControl.getYRotD goes: Quaternionf.rotationX / rotationXYZ / transform,
// Vector3f.cross - float by float, with Math.fma where it has it (org.joml.Math.fma is java.lang.Math.fma).
float joml_sin(float a) { return static_cast<float>(std::sin(static_cast<double>(a))); }  // "(float) java.lang.Math.sin(x)"
float joml_cos_from_sin(float sin, float angle) {                                         // Math.cosFromSinInternal
    const float cos = static_cast<float>(std::sqrt(static_cast<double>(1.0f - sin * sin)));
    const float a = angle + 1.5707964f;
    float b = a - static_cast<float>(static_cast<i32>(a / 6.2831855f)) * 6.2831855f;
    if (static_cast<double>(b) < 0.0) b = 6.2831855f + b;
    return b >= 3.1415927f ? -cos : cos;
}
struct Quat {
    float x, y, z, w;
};
Quat rotation_xyz(float ax, float ay, float az) {
    const float sx = joml_sin(ax * 0.5f), cx = joml_cos_from_sin(sx, ax * 0.5f);
    const float sy = joml_sin(ay * 0.5f), cy = joml_cos_from_sin(sy, ay * 0.5f);
    const float sz = joml_sin(az * 0.5f), cz = joml_cos_from_sin(sz, az * 0.5f);
    const float cycz = cy * cz, sysz = sy * sz, sycz = sy * cz, cysz = cy * sz;
    Quat q;
    q.w = cx * cycz - sx * sysz;
    q.x = sx * cycz + cx * sysz;
    q.y = cx * sycz - sx * cysz;
    q.z = cx * cysz + sx * sycz;
    return q;
}
Quat rotation_x(float angle) {
    const float sin = joml_sin(angle * 0.5f), cos = joml_cos_from_sin(sin, angle * 0.5f);
    return {sin, 0.0f, 0.0f, cos};
}
void transform(const Quat& q, const float v[3], float out[3]) {
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, ww = q.w * q.w;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z, xw = q.x * q.w, zw = q.z * q.w, yw = q.y * q.w;
    const float k = 1.0f / (xx + yy + zz + ww);
    out[0] = std::fma((xx - yy - zz + ww) * k, v[0], std::fma(2.0f * (xy - zw) * k, v[1], (2.0f * (xz + yw) * k) * v[2]));
    out[1] = std::fma(2.0f * (xy + zw) * k, v[0], std::fma((yy - xx - zz + ww) * k, v[1], (2.0f * (yz - xw) * k) * v[2]));
    out[2] = std::fma(2.0f * (xz - yw) * k, v[0], std::fma(2.0f * (yz + xw) * k, v[1], ((zz - xx - yy + ww) * k) * v[2]));
}

// What a head turns in, of a shulker that opens towards `face` (the opposite of the one it sits on):
// "forward = face.getRotation().transform(new Vector3f(FORWARD)); right = new Vector3f(face.getUnitVec3i()).cross(forward)"
// - FORWARD is south's unit vector, and Direction.getRotation is a quaternion a face.
struct Frame {
    float forward[3], right[3];
};
const Frame& frame_of(u32 face) {
    static const std::array<Frame, 6> kFrames = [] {
        constexpr float kPi = 3.1415927f, kHalfPi = 1.5707964f;
        const Quat rotations[6] = {rotation_x(kPi),                         // DOWN
                                   Quat{0.0f, 0.0f, 0.0f, 1.0f},            // UP: "new Quaternionf()"
                                   rotation_xyz(kHalfPi, 0.0f, kPi),        // NORTH
                                   rotation_x(kHalfPi),                     // SOUTH
                                   rotation_xyz(kHalfPi, 0.0f, kHalfPi),    // WEST
                                   rotation_xyz(kHalfPi, 0.0f, -kHalfPi)};  // EAST
        std::array<Frame, 6> frames{};
        for (u32 d = 0; d < 6; ++d) {
            const float south[3] = {0.0f, 0.0f, 1.0f};
            Frame& f = frames[d];
            transform(rotations[d], south, f.forward);
            const float up[3] = {static_cast<float>(world::kStepX[d]), static_cast<float>(world::kStepY[d]),
                                 static_cast<float>(world::kStepZ[d])};
            // Vector3f.cross: "rx = Math.fma(y, v.z, -z * v.y); ry = Math.fma(z, v.x, -x * v.z); rz = Math.fma(x, v.y, -y * v.x)"
            f.right[0] = std::fma(up[1], f.forward[2], -up[2] * f.forward[1]);
            f.right[1] = std::fma(up[2], f.forward[0], -up[0] * f.forward[2]);
            f.right[2] = std::fma(up[0], f.forward[1], -up[1] * f.forward[0]);
        }
        return frames;
    }();
    return kFrames[face];
}

double clamp_d(double v, double lo, double hi) { return v < lo ? lo : std::min(v, hi); }  // Math.clamp(double, ...)
float clamp_f(float v, float lo, float hi) { return v < lo ? lo : std::min(v, hi); }      // Math.clamp(float, ...)

}  // namespace

// ---------------------------------------------------------------------------- its box

// Shulker.getProgressDeltaAabb(size, direction, progressFrom, progressTo, position): a block that stands on `at`,
// grown towards `dir` by the larger of the two and cut, from the other side, back to the smaller and one -
// "boundsAtBottomCenter.expandTowards(dir * max * size).contract(-dir * (1 + min) * size).move(position)". With
// `from` -1 that is getProgressAabb: the whole of it, as far open as `to`.
world::Aabb Game::shulker_progress_box(u32 dir, float from, float to, const double at[3]) {
    const double size = static_cast<double>(1.0f);  // getScale()
    world::Aabb b{{-size * 0.5, 0.0, -size * 0.5}, {size * 0.5, size, size * 0.5}};
    const double most = static_cast<double>(std::max(from, to)), least = static_cast<double>(std::min(from, to));
    const double steps[3] = {static_cast<double>(world::kStepX[dir]), static_cast<double>(world::kStepY[dir]),
                             static_cast<double>(world::kStepZ[dir])};
    for (u32 a = 0; a < 3; ++a) {
        const double grow = steps[a] * most * size;  // AABB.expandTowards
        if (grow < 0.0)
            b.min[a] += grow;
        else if (grow > 0.0)
            b.max[a] += grow;
        const double cut = -steps[a] * (1.0 + least) * size;  // AABB.contract
        if (cut < 0.0)
            b.min[a] -= cut;
        else if (cut > 0.0)
            b.max[a] -= cut;
        b.min[a] += at[a], b.max[a] += at[a];
    }
    return b;
}

// Shulker.makeBoundingBox: "getProgressAabb(getScale(), getAttachFace().getOpposite(), getPhysicalPeek(currentPeekAmount),
// position)".
world::Aabb Game::shulker_box(u32 row) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    const float peek = m ? own<ShulkerOwn>(*m, mobs::kClassShulker).peek : 0.0f;
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    return shulker_progress_box(world::opposite(ents_.attach(row)), -1.0f, physical_peek(peek), at);
}

// Shulker.getDefaultDimensions: one that sits on a floor is as much higher as it is open - "dimension.scale(1.0f,
// 1.0f + currentPeekAmount)", its eyes with it.
PoseSize Game::shulker_size(u32 row) const {
    const entity_type::Info& info = entity_type::kInfo[entity_type::kShulker];
    const ai::Mind* m = mind_of(ents_.slot[row]);
    const float peek = m ? own<ShulkerOwn>(*m, mobs::kClassShulker).peek : 0.0f;
    if (ents_.attach(row) != world::kDown || !(peek > 0.0f)) return {info.width, info.height, info.eye_height};
    const float factor = 1.0f + peek;
    return {info.width * 1.0f, info.height * factor, info.eye_height * factor};
}

// Entity.playSound(sound, volume, pitch): heard where it is, unless it is silent.
void Game::shulker_sound(u32 row, u32 sound, float volume, float pitch) {
    if (const entity::Cold* c = ents_.cold(row); c && (c->bits & cold::kSilent)) return;
    play_sound(sound, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row], ents_.z[row], volume, pitch);
}

// Shulker.setRawPeekAmount: shut, its shell is twenty points of armor (the modifier `covered`, taken off before it
// is put on); heard to shut or to open; then what it shows.
void Game::set_raw_peek(u32 row, i32 amount) {
    change_attribute(row, attr::kArmor, [&](entity::Attributes& a, u32 s) {
        a.remove_modifier(s, attr::kArmor, kCovered);
        if (amount == 0) a.add_modifier(s, attr::kArmor, entity::make_modifier(kCovered, 20.0, attr::kAddValue), true);
    });
    shulker_sound(row, amount == 0 ? gen::sound::kEntityShulkerClose : gen::sound::kEntityShulkerOpen, 1.0f, 1.0f);
    game_event_of(amount == 0 ? events::kContainerClose : events::kContainerOpen, row);
    ents_.set_state(row, static_cast<u8>(amount), ed::shulker::kPeek);
}

// ---------------------------------------------------------------------------- where it can be

// Shulker.canStayAt(target, face): the block it would be in is air (isPositionBlocked - or a block a piston is
// moving, if that is the one it is in already); the block behind `face` is there and has a whole face to sit on
// (Level.loadedAndEntityCanStandOnFace: its collision shape's); and nothing is in the way of it wide open
// ("level().noCollision(this, getProgressAabb(getScale(), oppositeFace, 1.0f, Vec3.atBottomCenterOf(target))
// .deflate(1.0E-6))").
bool Game::shulker_can_stay(u32 row, BlockPos target, u32 face) const {
    const BlockState in = world_.block(target.x, target.y, target.z);
    if (!world::is_air(in)) {
        const bool own_piston = world::block_of(in) == world::block_of(gen::block::kMovingPiston) &&
                                target.x == floor_int(ents_.x[row]) && target.y == floor_int(ents_.y[row]) &&
                                target.z == floor_int(ents_.z[row]);
        if (!own_piston) return false;
    }
    const u32 opposite = world::opposite(face);
    const BlockPos base = step_of(target, face);
    if (base.y < world_.min_y() || base.y > world_.max_y() || !world_.find(base.x >> 4, base.z >> 4)) return false;
    const BlockState on = world_.block(base.x, base.y, base.z);
    // BlockState.entityCanStandOnFace: "Block.isFaceFull(getCollisionShape(level, pos, CollisionContext.of(entity)), face)"
    // - of a shulker box, the shape its lid leaves it.
    const bool holds = UNLIKELY(world::block_info_of(on).kind == block_kind::kShulkerBox)
                           ? shulker_holds(base, on, opposite)
                           : world::collision_face_full(on, opposite);
    if (!holds) return false;
    const double at[3] = {static_cast<double>(target.x) + 0.5, static_cast<double>(target.y),
                          static_cast<double>(target.z) + 0.5};
    const world::Aabb open = world::inflated(shulker_progress_box(opposite, -1.0f, 1.0f, at), -1.0E-6, -1.0E-6, -1.0E-6);
    return no_collision(open, ents_.slot[row]);
}

// Shulker.findAttachableSurface: the first face, in Direction's order, it can sit on there; kNoFace: none.
u32 Game::shulker_surface(u32 row, BlockPos target) const {
    for (u32 face = 0; face < 6; ++face)
        if (shulker_can_stay(row, target, face)) return face;
    return kNoFace;
}

// Shulker.setPos: wherever one is put it is in the middle of a block's floor - "super.setPos(Mth.floor(x) + 0.5,
// Mth.floor(y + 0.5), Mth.floor(z) + 0.5)".
void Game::shulker_middle(double& x, double& y, double& z) {
    x = static_cast<double>(floor_int(x)) + 0.5, y = static_cast<double>(floor_int(y + 0.5)),
    z = static_cast<double>(floor_int(z)) + 0.5;
}

// ...and one that has had a tick and is in another block for it is shut, as far as anybody sees ("entityData
// .set(DATA_PEEK_ID, 0)": no sound, and its shell is as it was), and told anew.
void Game::shulker_set_pos(u32 row, double x, double y, double z) {
    const i32 ox = floor_int(ents_.x[row]), oy = floor_int(ents_.y[row]), oz = floor_int(ents_.z[row]);
    shulker_middle(x, y, z);
    if (x != ents_.x[row] || y != ents_.y[row] || z != ents_.z[row]) snap_mob(row, x, y, z);
    if (tick_count(row) == 0) return;
    if (floor_int(x) == ox && floor_int(y) == oy && floor_int(z) == oz) return;
    ents_.set_state(row, 0, ed::shulker::kPeek);
    ents_.flags[row] |= flag::kNeedsSync;
}

// Shulker.teleportSomewhere: five tries at a block within eight of its own, each way - air, over the bottom of the
// world, free of anything to collide with, with a face to sit on that is no block of #shulker_does_not_teleport_to.
// There it sits on that face, shut as far as anybody sees, after nobody, and off whatever it sat on ("unRide()"); heard where
// it was, and seen to go (level event 2016, with the way it went).
bool Game::shulker_teleport(u32 row) {
    if (no_ai(row) || !alive(row)) return false;
    const BlockPos old{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    for (u32 attempt = 0; attempt < 5; ++attempt) {
        // "oldPos.offset(Mth.randomBetweenInclusive(random, -8, 8), ...)": "random.nextInt(max - min + 1) + min"
        BlockPos target;
        target.x = old.x + static_cast<i32>(random_int(17)) - 8;
        target.y = old.y + static_cast<i32>(random_int(17)) - 8;
        target.z = old.z + static_cast<i32>(random_int(17)) - 8;
        if (target.y <= world_.min_y()) continue;
        if (!world::is_air(world_.block(target.x, target.y, target.z))) continue;  // isEmptyBlock
        if (!in_border(target)) continue;
        // "level.noCollision(this, new AABB(target).deflate(1.0E-6))"
        const world::Aabb cell{{target.x + 1.0E-6, target.y + 1.0E-6, target.z + 1.0E-6},
                               {target.x + 1.0 - 1.0E-6, target.y + 1.0 - 1.0E-6, target.z + 1.0 - 1.0E-6}};
        if (!no_collision(cell, ents_.slot[row])) continue;
        const u32 face = shulker_surface(row, target);
        if (face == kNoFace) continue;
        const BlockPos base = step_of(target, face);
        if (world::is(world_.block(base.x, base.y, base.z), mobs::kShulkerDoesNotTeleportTo)) continue;
        if (UNLIKELY(ents_.mounted(row))) {
            const u32 slot = ents_.slot[row];
            eject_passengers(row);
            if ((row = ents_.by_slot(slot)) != kNone) stop_riding(row);
            if ((row = ents_.by_slot(slot)) == kNone) return false;
        }
        ents_.set_attach(row, face);
        shulker_sound(row, gen::sound::kEntityShulkerTeleport, 1.0f, 1.0f);
        shulker_set_pos(row, static_cast<double>(target.x) + 0.5, static_cast<double>(target.y),
                        static_cast<double>(target.z) + 0.5);
        game_event(events::kTeleport, old, row);
        // "BlockUtil.packDifferenceInPosition(oldPos, blockPosition(), 8, 8, 8)"
        const auto packed = [](i32 from, i32 to) { return (to - from + 8) & 255; };
        level_event(2016, old, packed(old.x, target.x) << 16 | packed(old.y, target.y) << 8 | packed(old.z, target.z));
        ents_.set_state(row, 0, ed::shulker::kPeek);
        if (ai::Mind* m = mind_of(ents_.slot[row])) set_target(row, *m, kNone);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------- its tick

// The tail of Shulker.tick, behind LivingEntity's: where it cannot stay it finds another face to sit on, or is
// elsewhere - but for one that rides, which is where that is; then it is a twentieth further open or shut, towards what it shows
// (updatePeekAmount), and what its lid went through is pushed out of the way (onPeekAmountChange: Entity.move(MoverType.SHULKER,
// ...) of everything but a shulker, what goes through walls and whom it rides with). True: it is not as far open as it shows -
// the next tick has more to do.
bool Game::shulker_step(u32 slot, u32 row, ai::Mind& m) {
    const bool more = shulker_peeks(slot, row, m);
    // ...and, last of it, "if (getAttachFace() == Direction.DOWN) { ...; if (state.is(Blocks.BRITTLE_ICE))
    // state.getBlock().stepOn(level(), pos, state, this); }": it stands on that with every tick, though it takes no step.
    if ((row = ents_.by_slot(slot)) == kNone || ents_.attach(row) != world::kDown) return more;
    const BlockPos below{floor_int(ents_.x[row]), floor_int(ents_.y[row]) - 1, floor_int(ents_.z[row])};
    if (const world::BlockState on = world_.block(below.x, below.y, below.z);
        UNLIKELY(world::block_of(on) == world::block_of(static_cast<world::BlockState>(gen::block::kBrittleIce))))
        brittle_ice_stepped_on(row, below, on);
    return more;
}

bool Game::shulker_peeks(u32 slot, u32 row, ai::Mind& m) {
    const BlockPos at{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    if (LIKELY(!is_passenger(row)) && !shulker_can_stay(row, at, ents_.attach(row))) {
        // findNewAttachment
        if (const u32 face = shulker_surface(row, at); face != kNoFace) {
            ents_.set_attach(row, face);
            wake_at_wall(row);  // (one that is open reaches the other way now)
        } else {
            shulker_teleport(row);
        }
    }
    ShulkerOwn& o = own<ShulkerOwn>(m, mobs::kClassShulker);
    o.peek_o = o.peek;
    const float wanted = static_cast<float>(static_cast<i8>(ents_.state(row))) * 0.01f;
    if (o.peek == wanted) return false;
    o.peek = o.peek > wanted ? clamp_f(o.peek - 0.05f, wanted, 1.0f) : clamp_f(o.peek + 0.05f, 0.0f, wanted);
    const float now = physical_peek(o.peek), before = physical_peek(o.peek_o);
    const u32 dir = world::opposite(ents_.attach(row));
    const float push = (now - before) * 1.0f;  // "* getScale()"
    if (push > 0.0f) {
        const double pos[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
        const world::Aabb slice = shulker_progress_box(dir, before, now, pos);
        piston_entities_.clear();
        collect_entities(slice, piston_entities_);
        if (!piston_entities_.empty()) {
            const double d[3] = {static_cast<double>(push * static_cast<float>(world::kStepX[dir])),
                                 static_cast<double>(push * static_cast<float>(world::kStepY[dir])),
                                 static_cast<double>(push * static_cast<float>(world::kStepZ[dir]))};
            // (A copy: what a move sets off may ask for entities of its own.)
            const std::vector<entity::Handle> touched = piston_entities_;
            for (const entity::Handle h : touched) {
                const u32 other = ents_.resolve(h);
                if (other == kNone || ents_.slot[other] == slot || ents_.type[other] == entity_type::kShulker) continue;
                // "NO_SPECTATORS.and(e -> !e.isPassengerOfSameVehicle(this))": nor whoever sits where it does, or on it.
                if (const u32 self = ents_.by_slot(slot); self != kNone && same_vehicle(self, other)) continue;
                // "if (!entity.noPhysics)": an item that is in a block, or in this shulker, already finds its own way out.
                if (movers_[ents_.slot[other]].body.no_physics) continue;
                move_entity(other, d[0], d[1], d[2], false);
            }
        }
    }
    return true;
}

// Shulker.ShulkerLookControl, in the place of LookControl.tick.
void Game::shulker_look(MobTick& t) {
    const Frame& f = frame_of(world::opposite(ents_.attach(t.row)));
    ai::look_control_on_face(t.mind, t.self, f.forward, f.right);
}

// ---------------------------------------------------------------------------- hurt

// Shulker.hurtServer: shut, no arrow hurts it; hurt to under half its health it is, one time in four, elsewhere;
// and hit by a bullet - another shulker's, or its own come back - it may leave another shulker behind.
bool Game::shulker_hurt(u32 row, const DamageSource& source, float damage) {
    const u32 slot = ents_.slot[row];
    if (ents_.state(row) == 0 && source.direct != entity::kNoEntity && is_shot(source.direct) &&
        arrow_kind(shots_[source.direct].kind))
        return false;
    if (!hurt_living(row, source, damage)) return false;
    if ((row = ents_.by_slot(slot)) == kNone) return true;
    if (static_cast<double>(health(row)) < static_cast<double>(max_health(row)) * 0.5 && random_int(4) == 0) {
        shulker_teleport(row);
    } else if (source.is(dmg::kTagIsProjectile) && source.direct != entity::kNoEntity) {
        if (const u32 by = ents_.by_slot(source.direct); by != kNone && ents_.type[by] == entity_type::kShulkerBullet)
            shulker_hit_by_bullet(row);
    }
    return true;
}

// Shulker.hitByShulkerBullet: one that is open and finds somewhere else to be leaves a shulker of its colour where
// it was - less likely by a fifth for every other shulker within eight blocks of there.
void Game::shulker_hit_by_bullet(u32 row) {
    const u32 slot = ents_.slot[row];
    const double old[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    const world::Aabb old_box = shulker_box(row);
    if (ents_.state(row) == 0 || !shulker_teleport(row)) return;
    // "level().getEntities(EntityTypes.SHULKER, oldAabb.inflate(8.0), Entity::isAlive).size()"
    const world::Aabb area = world::inflated(old_box, 8.0, 8.0, 8.0);
    i32 count = 0;
    constexpr double kReach = 1.5;
    push_grid_.for_each(push_cell_of(area.min[0] - kReach), push_cell_of(area.min[2] - kReach),
                        push_cell_of(area.max[0] + kReach), push_cell_of(area.max[2] + kReach), [&](u32 other_slot) {
                            const u32 other = ents_.by_slot(other_slot);
                            if (other == kNone || ents_.type[other] != entity_type::kShulker || !alive(other)) return;
                            count += world::intersects(area, shulker_box(other));
                        });
    const float failure = static_cast<float>(count - 1) / 5.0f;
    if (random_float() < failure) return;  // "if (level().getRandom().nextFloat() >= failureChance)"
    if (ents_.full()) return;
    // "EntityTypes.SHULKER.create(level(), EntitySpawnReason.BREEDING); baby.setVariant(getVariant());
    // baby.snapTo(oldPosition); level().addFreshEntity(baby)"
    row = ents_.by_slot(slot);
    const entity::Cold* c = ents_.cold(row);
    const u8 colour = c ? c->variant : u8{0};
    const u32 made = summon(entity_type::kShulker, old[0], old[1], old[2], 0.0f);
    if (colour != 0) ents_.make_cold(ents_.by_slot(made)).variant = colour;
}

// Shulker.addAdditionalSaveData: "AttachFace" (Direction.LEGACY_ID_CODEC: a byte), "Peek", "Color". `all`: for
// who asks (/data get); else what is not as a shulker is made, for its chunk.
void Game::write_shulker_tag(u32 row, nbt::Writer& w, bool all) const {
    if (ents_.type[row] != entity_type::kShulker) return;
    const entity::Cold* c = ents_.cold(row);
    const u8 attach = c ? c->attach : u8{0}, peek = c ? c->state : u8{0}, colour = c ? c->variant : u8{0};
    if (all || attach != 0) w.put_byte("AttachFace", static_cast<i8>(attach));
    if (all || peek != 0) w.put_byte("Peek", static_cast<i8>(peek));
    if (all || colour != 0) w.put_byte("Color", static_cast<i8>(colour ? colour - 1 : 16));
}

// ---------------------------------------------------------------------------- its goals

// ---- Shulker.ShulkerAttackGoal: open wide, it shoots at whom it is after - a bullet every one to five and a half
// seconds - and is after nobody that is twenty blocks away.
bool Goals::shulker_attack_can_use(T& t, const Row&, void*) {
    const u32 target = t.g.target_of(t.row, t.mind);
    if (target == kNone || !t.g.alive(target)) return false;
    return t.g.difficulty_ != Difficulty::kPeaceful;
}

void Goals::shulker_attack_start(T& t, const Row&, void* state) {
    static_cast<AttackState*>(state)->attack_time = 20;
    t.g.set_raw_peek(t.row, 100);
}

void Goals::shulker_attack_stop(T& t, const Row&, void*) { t.g.set_raw_peek(t.row, 0); }

void Goals::shulker_attack_tick(T& t, const Row&, void* state) {
    AttackState& s = *static_cast<AttackState*>(state);
    Game& g = t.g;
    if (g.difficulty_ == Difficulty::kPeaceful) return;
    --s.attack_time;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    // "getLookControl().setLookAt(target, 180.0f, 180.0f)": at its own eyes (LookControl.setLookAt: target.getEyeY()).
    const double eye = g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes);
    ai::set_look_at(t.mind, g.ents_.x[target], eye, g.ents_.z[target], 180.0f, 180.0f);
    const double dx = g.ents_.x[target] - t.self.x, dy = g.ents_.y[target] - t.self.y, dz = g.ents_.z[target] - t.self.z;
    if (dx * dx + dy * dy + dz * dz < 400.0) {
        if (s.attack_time > 0) return;
        s.attack_time = 20 + static_cast<i32>(t.next_int(10)) * 20 / 2;
        // "new ShulkerBullet(level(), Shulker.this, target, getAttachFace().getAxis())"
        g.shoot_bullet(t.row, target, g.ents_.attach(t.row) >> 1);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        const float pitch = (t.next_float() - t.next_float()) * 0.2f + 1.0f;
        g.shulker_sound(t.row, gen::sound::kEntityShulkerShoot, 2.0f, pitch);
    } else {
        g.set_target(t.row, t.mind, kNone);
    }
}

// ---- Shulker.ShulkerPeekGoal: after nobody, it opens a little now and then, for one to three seconds.
bool Goals::shulker_peek_can_use(T& t, const Row&, void*) {
    if (t.g.target_of(t.row, t.mind) != kNone) return false;
    if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(40))) != 0) return false;
    const BlockPos at{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
    return t.g.shulker_can_stay(t.row, at, t.g.ents_.attach(t.row));
}

bool Goals::shulker_peek_can_continue(T& t, const Row&, void* state) {
    return t.g.target_of(t.row, t.mind) == kNone && static_cast<PeekState*>(state)->peek_time > 0;
}

void Goals::shulker_peek_start(T& t, const Row& row, void* state) {
    static_cast<PeekState*>(state)->peek_time =
        ai::adjusted_tick_delay(20 * (1 + static_cast<i32>(t.next_int(3))), (row.bits & mobs::kRowEveryTick) != 0);
    t.g.set_raw_peek(t.row, 30);
}

void Goals::shulker_peek_stop(T& t, const Row&, void*) {
    if (t.g.target_of(t.row, t.mind) == kNone) t.g.set_raw_peek(t.row, 0);
}

void Goals::shulker_peek_tick(T&, const Row&, void* state) { --static_cast<PeekState*>(state)->peek_time; }

// ---- Shulker.ShulkerNearestAttackGoal: a NearestAttackableTargetGoal of a player, in a game that is not peaceful.
// (Its getTargetSearchArea - four blocks along the axis of the face it sits on - is asked of no search for a player:
// EntityGetter.getNearestPlayer goes by the range.)
bool Goals::shulker_nearest_can_use(T& t, const Row& row, void* state) {
    if (t.g.difficulty_ == Difficulty::kPeaceful) return false;
    return nearest_target_can_use(t, row, state);
}

// ---- Shulker.ShulkerDefenseAttackGoal: "if (this.mob.getTeam() == null) return false; return super.canUse()" - of one that is
// of a team, whatever is an Enemy, but its own side (TargetingConditions: isAlliedTo).
bool Goals::shulker_defense_can_use(T& t, const Row& row, void* state) {
    if (LIKELY(t.g.team_of(t.row) == 0)) return false;
    return nearest_target_can_use(t, row, state);
}

const u16 Goals::kShulkerAttackState = sizeof(AttackState);
const u16 Goals::kShulkerPeekState = sizeof(PeekState);

// ---------------------------------------------------------------------------- the bullet

// "new ShulkerBullet(level, owner, target, invalidStartAxis)" and Level.addFreshEntity: at the middle of its owner's
// box, still, after `target`, going up - and then the way selectNextMoveDirection has it, on any axis but that one.
u32 Game::shoot_bullet(u32 owner, u32 target, u32 avoid_axis) {
    if (ents_.full()) return kNone;
    const world::Aabb box = box_of(owner);
    // AABB.getCenter: "Mth.lerp(0.5, minX, maxX)"
    const double x = box.min[0] + 0.5 * (box.max[0] - box.min[0]), y = box.min[1] + 0.5 * (box.max[1] - box.min[1]),
                 z = box.min[2] + 0.5 * (box.max[2] - box.min[2]);
    const entity::Ref whom = refer_to(target);
    // Mth.createInsecureUUID
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const double still[3] = {0, 0, 0};
    const u32 slot = add_shot(entity_type::kShulkerBullet, uuid, x, y, z, still, 0.0f, 0.0f, ItemStack{}, owner);
    Shot& s = shots_[slot];
    s.target = whom;
    s.dir = static_cast<u8>(world::kUp);
    bullet_selects(slot, avoid_axis, referred(s.target));
    return slot;
}

// ShulkerBullet.selectNextMoveDirection(avoidAxis, target): towards the middle of its target's block, if that is
// within two blocks; else a block further along one of the axes it is off by - not `avoid_axis` (a Direction's
// axis as its ordinal halved: 0 Y, 1 Z, 2 X; kNoBulletAxis: any), and only into air - or, with none, any way that is
// air, five draws at the most. `target`: a row, or kNone (it steers for the block under it).
void Game::bullet_selects(u32 slot, u32 avoid_axis, u32 target) {
    Shot& s = shots_[slot];
    const u32 row = ents_.by_slot(slot);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const BlockPos current{floor_int(x), floor_int(y), floor_int(z)};
    double y_offset = 0.5;
    BlockPos to;
    if (target == kNone) {
        to = {current.x, current.y - 1, current.z};
    } else {
        y_offset = static_cast<double>(size_of(target).height) * 0.5;
        to = {floor_int(ents_.x[target]), floor_int(ents_.y[target] + y_offset), floor_int(ents_.z[target])};
    }
    double goal[3] = {static_cast<double>(to.x) + 0.5, static_cast<double>(to.y) + y_offset, static_cast<double>(to.z) + 0.5};
    u32 selection = kNoBulletDir;
    // "targetPos.closerToCenterThan(position(), 2.0)"
    const double cx = static_cast<double>(to.x) + 0.5 - x, cy = static_cast<double>(to.y) + 0.5 - y,
                 cz = static_cast<double>(to.z) + 0.5 - z;
    if (!(cx * cx + cy * cy + cz * cz < 4.0)) {
        const auto empty = [&](u32 dir) {
            const BlockPos p = step_of(current, dir);
            return world::is_air(world_.block(p.x, p.y, p.z));
        };
        u32 options[3], n = 0;
        if (avoid_axis != 2) {
            if (current.x < to.x && empty(world::kEast))
                options[n++] = world::kEast;
            else if (current.x > to.x && empty(world::kWest))
                options[n++] = world::kWest;
        }
        if (avoid_axis != 0) {
            if (current.y < to.y && empty(world::kUp))
                options[n++] = world::kUp;
            else if (current.y > to.y && empty(world::kDown))
                options[n++] = world::kDown;
        }
        if (avoid_axis != 1) {
            if (current.z < to.z && empty(world::kSouth))
                options[n++] = world::kSouth;
            else if (current.z > to.z && empty(world::kNorth))
                options[n++] = world::kNorth;
        }
        selection = random_int(6);  // "Direction.getRandom(random)": drawn whether it is used or not
        if (n == 0) {
            for (i32 attempts = 5; !empty(selection) && attempts > 0; --attempts) selection = random_int(6);
        } else {
            selection = options[random_int(n)];
        }
        goal[0] = x + static_cast<double>(world::kStepX[selection]);
        goal[1] = y + static_cast<double>(world::kStepY[selection]);
        goal[2] = z + static_cast<double>(world::kStepZ[selection]);
    }
    s.dir = static_cast<u8>(selection);
    const double xa = goal[0] - x, ya = goal[1] - y, za = goal[2] - z;
    const double distance = std::sqrt(xa * xa + ya * ya + za * za);
    if (distance == 0.0) {
        s.steer[0] = s.steer[1] = s.steer[2] = 0.0;
    } else {
        s.steer[0] = xa / distance * 0.15, s.steer[1] = ya / distance * 0.15, s.steer[2] = za / distance * 0.15;
    }
    ents_.flags[row] |= flag::kNeedsSync;
    s.steps = 10 + static_cast<i32>(random_int(5)) * 10;
}

// ShulkerBullet.tick, behind its checkDespawn (ServerLevel.tick asks that first: none in a peaceful game) and
// Projectile.tick (is it clear of who shot it; Entity.baseTick): its velocity is drawn towards where it steers, a
// fifth of the way a tick - or, after nobody that lives, it falls; what is in its way is hit, and it is gone with
// that; it is put a velocity further whatever was in the way; and it steers anew when its steps are up, when a
// block is ahead, or when it is level with its target on the axis it flies along.
void Game::tick_bullet(u32 slot, u32 row) {
    if (difficulty_ == Difficulty::kPeaceful) return remove_shot(slot);
    Shot& s = shots_[slot];
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    const u32 np = static_cast<u32>(players_.size());
    const u32 owner = shot_owner(slot);
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    // Entity.computeSpeed, of its base tick: "lastKnownSpeed = position().subtract(lastKnownPosition)" - how far it has come
    // since the tick before, not how fast it is; and in its first tick, which knows no place before it, nothing.
    const double known[3] = {began[0] - s.old_pos[0], began[1] - s.old_pos[1], began[2] - s.old_pos[2]};
    for (u32 a = 0; a < 3; ++a) s.old_pos[a] = began[a];
    const float yaw_o = ents_.yaw[row], pitch_o = ents_.pitch[row];
    if (UNLIKELY(phys::shot_base_tick(w, kBullet, m, movers_[slot].body) == phys::Fate::kGone)) return remove_shot(slot);
    if (UNLIKELY(!in_portal_.empty()) && by_portal(slot, false)) return;
    // "EntityReference.getEntity(finalTarget, level)": one that it does not find once is nobody's from then on - of a bullet
    // out of a chunk too, whose target's chunk may yet come.
    const u32 target = referred(s.target);
    if (target == kNone) s.target = {};  // "if (finalTarget == null) this.finalTarget = null"
    if (target != kNone && alive(target) && !(target < np && players_[target].spectator())) {
        for (u32 a = 0; a < 3; ++a) {
            s.steer[a] = clamp_d(s.steer[a] * 1.025, -1.0, 1.0);
            m.vel[a] = m.vel[a] + (s.steer[a] - m.vel[a]) * 0.2;
        }
    } else if (!movers_[slot].body.no_gravity) {
        m.vel[1] = m.vel[1] + -kBullet.gravity;  // applyGravity
    }
    // ProjectileUtil.getHitResultOnMoveVector: the way is cut short at a block, and an entity in what is left counts.
    const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
    const double to[3] = {from[0] + m.vel[0], from[1] + m.vel[1], from[2] + m.vel[2]};
    const world::ClipHit block = world::clip_to_border(world_, from, to, movers_[slot].body.fall_distance > 2.5);
    const double end[3] = {block.hit ? block.at[0] : to[0], block.hit ? block.at[1] : to[1], block.hit ? block.at[2] : to[2]};
    double at[3];
    const u32 met = shot_meets(slot, row, from, end, m.vel, owner, at);
    const entity::Handle victim = met == kNone ? 0 : ents_.handle(met);
    // "setPos(position().add(movement)); applyEffectsFromBlocks()"
    m.pos[0] = to[0], m.pos[1] = to[1], m.pos[2] = to[2];
    phys::apply_effects_from_blocks(w, kBullet, m, movers_[slot].body, from);
    store_motion(row, m, movers_[slot].body);
    move_in_target_grid(slot, m.pos[0], m.pos[2]);
    // (What burns it - a fire, lava - hurts it, and a bullet that is hurt is gone: ShulkerBullet.hurtServer.)
    if (const Burnt burnt = took_fire(row, movers_[slot].body, began, false); UNLIKELY(burnt.any())) {
        movers_[slot].body.freezes = 0, movers_[slot].body.ignited = false;
        hurt_bullet(row);
        return;
    }
    movers_[slot].body.freezes = 0, movers_[slot].body.ignited = false, movers_[slot].body.melted = false;
    if (UNLIKELY(movers_[slot].body.told)) {
        entities_told(slot);
        if (!is_shot(slot)) return;
    }
    const bool taken = UNLIKELY(!in_portal_.empty()) && by_portal(slot, true);
    if (UNLIKELY(taken) && !is_shot(slot)) return;
    // "if (hitResult != null && isAlive() && hitResult.getType() != MISS) hitTargetOrDeflectSelf(hitResult)"
    if (UNLIKELY(taken)) {
        // (It waits for a portal of this dimension, has hit nothing on this side, and steers on.)
    } else if (victim != 0) {
        const u32 hit = ents_.resolve(victim);
        if (hit != kNone && !shot_deflected(slot, hit)) {
            shot_redirects(slot, hit, known);  // ShulkerBullet.onRedirectProjectile: MOMENTUM_DEFLECT
            // onHitEntity: "target.hurtOrSimulate(damageSources().mobProjectile(this, livingOwner), 4.0f)", and whom
            // that hurt, if it lives, floats for ten seconds.
            entity::DamageSource source;
            source.type = dmg::kMobProjectile;
            source.direct = slot;
            const u32 by = shot_owner(slot);
            const u32 giver = by == kNone ? slot : ents_.slot[by];                  // "MoreObjects.firstNonNull(owner, this)"
            source.cause = by == kNone || !living(by) ? entity::kNoEntity : giver;  // ("owner instanceof LivingEntity")
            const EventSource itself = shot_source(slot);
            const u32 part = shots_[slot].met_part;
            if (UNLIKELY(part != kNone)) {  // (a dragon's: "target instanceof LivingEntity" - it does not float)
                hurt_part(hit, part, source, 4.0f);
            } else if (hurt(hit, source, 4.0f)) {
                post_attack_effects(victim, source, nullptr);
                if (const u32 now = ents_.resolve(victim); now != kNone && living(now))
                    add_effect(now, {200, static_cast<u8>(gen::effect::kLevitation), 0}, giver);
            }
            shot_landed(slot, itself, at[0], at[1], at[2]);
            if (!is_shot(slot)) return;
            game_event_of(events::kEntityDamage, ents_.by_slot(slot));  // onHit: destroy()
            remove_shot(slot);
            return;
        }
        if (!is_shot(slot)) return;
    } else if (block.hit) {
        // Projectile.onHitBlock: the block is told; then two puffs and the sound of it.
        const BlockState state = world_.block(block.x, block.y, block.z);
        shot_hits_block(slot, block, state);
        if (!is_shot(slot)) return;
        const u32 now = ents_.by_slot(slot);
        send_particles(gen::particle::kExplosion, ents_.x[now], ents_.y[now], ents_.z[now], 2, 0.2, 0.2, 0.2, 0.0);
        shulker_sound(now, gen::sound::kEntityShulkerBulletHit, 1.0f, 1.0f);
        shot_landed_in(slot, {block.x, block.y, block.z});
        game_event_of(events::kEntityDamage, now);  // onHit: destroy()
        remove_shot(slot);
        return;
    }
    row = ents_.by_slot(slot);
    // ProjectileUtil.rotateTowardsMovement(this, 0.5f): half the way from how it was turned as the tick began.
    if (m.vel[0] * m.vel[0] + m.vel[1] * m.vel[1] + m.vel[2] * m.vel[2] != 0.0) {
        const double sd = std::sqrt(m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2]);
        const float yaw = static_cast<float>(phys::mth_atan2(m.vel[2], m.vel[0]) * 57.2957763671875) + 90.0f;
        const float pitch = phys::clamp_pitch(static_cast<float>(phys::mth_atan2(sd, m.vel[1]) * 57.2957763671875) - 90.0f);
        float yo = yaw_o, po = pitch_o;
        while (pitch - po < -180.0f) po -= 360.0f;
        while (pitch - po >= 180.0f) po += 360.0f;
        while (yaw - yo < -180.0f) yo -= 360.0f;
        while (yaw - yo >= 180.0f) yo += 360.0f;
        ents_.pitch[row] = phys::clamp_pitch(po + 0.5f * (pitch - po));  // Mth.lerp
        ents_.yaw[row] = yo + 0.5f * (yaw - yo);
    }
    if (target == kNone) return;
    if (s.steps > 0 && --s.steps == 0) bullet_selects(slot, s.dir == kNoBulletDir ? kNoBulletAxis : s.dir >> 1, target);
    if (s.dir == kNoBulletDir) return;
    const BlockPos current{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    const u32 axis = s.dir >> 1;
    // "level().loadedAndEntityCanStandOn(current.relative(currentMoveDirection), this)": a block with a whole top.
    const BlockPos ahead = step_of(current, s.dir);
    const bool blocked = ahead.y >= world_.min_y() && ahead.y <= world_.max_y() && world_.find(ahead.x >> 4, ahead.z >> 4) &&
                         world::collision_face_full(world_.block(ahead.x, ahead.y, ahead.z), world::kUp);
    if (blocked) return bullet_selects(slot, axis, target);
    const BlockPos whom{floor_int(ents_.x[target]), floor_int(ents_.y[target]), floor_int(ents_.z[target])};
    if ((axis == 2 && current.x == whom.x) || (axis == 1 && current.z == whom.z) || (axis == 0 && current.y == whom.y))
        bullet_selects(slot, axis, target);
}

// ShulkerBullet.hurtServer: heard, seen to burst, and gone - whatever hurt it, and however little.
bool Game::hurt_bullet(u32 row) {
    const u32 slot = ents_.slot[row];
    if (!is_shot(slot)) return false;
    shulker_sound(row, gen::sound::kEntityShulkerBulletHurt, 1.0f, 1.0f);
    send_particles(gen::particle::kCrit, ents_.x[row], ents_.y[row], ents_.z[row], 15, 0.2, 0.2, 0.2, 0.0);
    game_event_of(events::kEntityDamage, row);  // destroy()
    remove_shot(slot);
    return true;
}

// ShulkerBullet.addAdditionalSaveData, behind Projectile's: "Target" (a UUID), "Dir" (Direction.LEGACY_ID_CODEC,
// where it has a way), "Steps", "TXD", "TYD", "TZD".
void Game::write_bullet_tag(u32 slot, nbt::Writer& w) const {
    const Shot& s = shots_[slot];
    if (s.target.some) put_uuid(w, "Target", s.target.id);
    if (s.dir != kNoBulletDir) w.put_byte("Dir", static_cast<i8>(s.dir));
    w.put_int("Steps", s.steps);
    w.put_double("TXD", s.steer[0]);
    w.put_double("TYD", s.steer[1]);
    w.put_double("TZD", s.steer[2]);
}

}  // namespace server
