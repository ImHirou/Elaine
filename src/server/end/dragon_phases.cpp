// SPDX-License-Identifier: GPL-3.0-or-later
// What the dragon of the end is about: the eleven phases of 26.3 - it circles, spits at somebody, comes in to land, lands,
// breathes, looks about, roars, takes off, charges, dies, hovers -, each a class of vanilla's (Dragon...Phase) and here a few
// functions named after its methods. Every draw is in vanilla's place and form.
//
// The middle of its fight (EnderDragonFight.getPodiumLocation(getFightOrigin())) is the block (0, 0) here: every fight's origin
// is BlockPos.ZERO, and so is that of a dragon that has none.
#include "server/end/dragon_phases.hpp"

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using namespace dragon_phase;
namespace flag = entity::flag;

namespace {

constexpr float kRadians = 0.017453292f;       // (float) (Math.PI / 180.0)
constexpr double kDegrees = 57.2957763671875;  // (double) (180.0f / (float) Math.PI)
constexpr u32 kSoundDragonShoot = 1017;        // LevelEvent.SOUND_DRAGON_FIREBALL
constexpr double kNearTarget = 100.0, kFarFromTarget = 22500.0;

double square(double v) { return v * v; }

// "dir.normalize().dot(aim.normalize())" of two ways along the ground, as the angle between them: "(float) (Math.acos((double)
// dot) * 57.2957763671875)" - of a dot that is over one in its last bit no number, which is no angle to anybody who asks.
float degrees_between(const double a[2], const double b[2]) {
    const double la = std::sqrt(a[0] * a[0] + 0.0 * 0.0 + a[1] * a[1]), lb = std::sqrt(b[0] * b[0] + 0.0 * 0.0 + b[1] * b[1]);
    const double ax = la < 9.999999747378752E-6 ? 0.0 : a[0] / la, az = la < 9.999999747378752E-6 ? 0.0 : a[1] / la;
    const double bx = lb < 9.999999747378752E-6 ? 0.0 : b[0] / lb, bz = lb < 9.999999747378752E-6 ? 0.0 : b[1] / lb;
    const float dot = static_cast<float>(ax * bx + 0.0 * 0.0 + az * bz);
    return static_cast<float>(std::acos(static_cast<double>(dot)) * kDegrees);
}

// "(int) value", of a double that is above nought
u32 bound_of(double v) { return static_cast<u32>(std::max(java_int(v), 1)); }

}  // namespace

// ---------------------------------------------------------------------------- the manager

void DragonPhases::begin(Dragon& d, u8 phase) {
    Phase& p = d.phases[phase];
    p.has_target = p.has_path = false;
    p.path.clear();
    p.next = 0, p.time = 0;
    if (phase == kStrafePlayer) d.has_attack_target = false;
    if (phase == kTakeoff) d.takes_off = true;
    if (phase == kSittingFlaming) d.flame_count = java_add(d.flame_count, 1);
}

// DragonSittingFlamingPhase.end: "if (flame != null) { flame.discard(); flame = null; }"
void DragonPhases::end(Game& g, Dragon& d, u8 phase) {
    if (phase != kSittingFlaming || d.flame == 0) return;
    if (const u32 flame = g.ents_.resolve(d.flame); flame != kNoRow) g.remove_entity(g.ents_.slot[flame]);
    d.flame = 0;
}

void DragonPhases::set(Game& g, Dragon& d, u8 phase) {
    if (phase == d.phase) return;
    end(g, d, d.phase);
    d.phase = phase;
    // "getEntityData().set(EnderDragon.DATA_PHASE, ...)": Cold::state has it as its id and one (entity/tracker.cpp)
    g.ents_.set_state(row_of(g, d), static_cast<u8>(phase + 1), gen::entity_data::ender_dragon::kPhase);
    begin(d, phase);
}

float DragonPhases::fly_speed(u8 phase) {
    switch (phase) {
        case kLanding: return 1.5f;
        case kChargingPlayer:
        case kDying: return 3.0f;
        case kHovering: return 1.0f;
        default: return 0.6f;  // AbstractDragonPhaseInstance
    }
}

// AbstractDragonSittingPhase.onHurt: what flies does nothing to one that sits, and is set alight. (One that hovers "sits" too,
// and is hurt by it: DragonHoverPhase is none of those.)
float DragonPhases::on_hurt(Game& g, const Dragon& d, const entity::DamageSource& source, float damage) {
    if (d.phase != kSittingFlaming && d.phase != kSittingScanning && d.phase != kSittingAttacking) return damage;
    // "if (source.is(DamageTypeTags.CANNOT_HURT_PERCHING_ENDER_DRAGON)) { if (source.getDirectEntity() != null)
    // source.getDirectEntity().igniteForSeconds(1.0f); return 0.0f; }": an arrow, a trident, a wind charge, and what is thrown
    if (!source.is(gen::damage::kTagCannotHurtPerchingEnderDragon)) return damage;
    const u32 direct = source.direct == entity::kNoEntity ? kNoRow : g.ents_.by_slot(source.direct);
    if (direct != kNoRow) g.ignite(direct, 1.0f);
    return 0.0f;
}

void DragonPhases::tick(Game& g, Dragon& d) {
    Phase& p = d.now();
    switch (d.phase) {
        case kHoldingPattern: return holding(g, d);
        case kStrafePlayer: return strafing(g, d);
        case kLandingApproach: return approaching(g, d);
        case kLanding: return landing(g, d);
        case kTakeoff: return taking_off(g, d);
        case kSittingFlaming: return flaming(g, d);
        case kSittingScanning: return scanning(g, d);
        case kSittingAttacking:  // DragonSittingAttackingPhase: "if (attackingTicks++ >= 40) ..." - it roars, and then breathes
            if (p.time++ >= 40) set(g, d, kSittingFlaming);
            return;
        case kChargingPlayer: return charging(g, d);
        case kDying: return dying(g, d);
        default:  // DragonHoverPhase: "if (targetLocation == null) targetLocation = dragon.position()"
            if (!p.has_target) {
                const u32 row = row_of(g, d);
                p.has_target = true;
                p.target[0] = g.ents_.x[row], p.target[1] = g.ents_.y[row], p.target[2] = g.ents_.z[row];
            }
    }
}

// ---------------------------------------------------------------------------- what they ask

// Level.getHeight(MOTION_BLOCKING_NO_LEAVES, or with the `leaves`: MOTION_BLOCKING): the first block over whatever is in the
// way there - and the world's lowest where the chunk is not here ("hasChunk").
i32 DragonPhases::surface(const Game& g, i32 x, i32 z, bool leaves) {
    const world::Chunk* c = g.world_.find(chunk_of(x), chunk_of(z));
    if (!c) return g.world_.min_y();
    const u32 at = static_cast<u32>(x & 15) + static_cast<u32>(z & 15) * 16;
    return static_cast<i32>(leaves ? c->motion_blocking_at(at) : c->motion_blocking_no_leaves_at(at)) + g.world_.min_y();
}

BlockPos DragonPhases::podium(const Game& g, bool leaves) { return {0, surface(g, 0, 0, leaves), 0}; }

// EnderDragon.canAttack: "target.canBeSeenAsEnemy()" - LivingEntity's (it is not invulnerable, and can be seen: it lives and
// does not watch) and Player's ("!getAbilities().invulnerable"). It does not ask whether the world is at peace.
bool DragonPhases::may_be_attacked(const Game& g, u32 player) {
    const Game::Player& p = g.players_[player];
    if ((p.abilities().flags & Abilities::kInvulnerable) || p.spectator() || (g.ents_.flags[player] & flag::kGone)) return false;
    const entity::Cold* c = g.ents_.cold(player);
    return g.alive(player) && !(c && (c->bits & entity::cold::kInvulnerable));
}

// Mob.getSensing().hasLineOfSight(target): as it was when it first looked (Dragon::sensed).
bool DragonPhases::sees(Game& g, Dragon& d, u32 player) {
    const Game::Player& p = g.players_[player];
    const ConnId who{p.reactor, p.slot, p.gen};
    for (const Dragon::Sensed& s : d.sensed)
        if (s.who == who) return s.seen;
    const u32 row = row_of(g, d);
    const double to[3] = {g.ents_.x[player], g.eye_y(player), g.ents_.z[player]};
    const bool seen = g.dragon_has_line_of_sight(row, to);
    d.sensed.push_back({who, seen});
    return seen;
}

// ServerEntityGetter.getNearestPlayer(TargetingConditions.forCombat(), dragon, x, y, z): the nearest to `at` of those it may
// attack - within `range` of the dragon by how visible they are (below nought: any), no more than `within_y` higher or lower
// than it (DragonSittingScanningPhase's selector), and in its sight if that is asked for.
u32 DragonPhases::nearest_player(Game& g, Dragon& d, const double at[3], double range, bool line_of_sight, double within_y) {
    const u32 row = row_of(g, d);
    u32 found = kNoRow;
    double best = -1.0;
    for (u32 pi = 0, n = static_cast<u32>(g.players_.size()); pi < n; ++pi) {
        const double x = g.ents_.x[pi], y = g.ents_.y[pi], z = g.ents_.z[pi];
        if (within_y >= 0.0 && !(std::fabs(y - g.ents_.y[row]) <= within_y)) continue;
        // TargetingConditions.test, of a fight: "!targeter.canAttack(target) || targeter.isAlliedTo(target)"
        if (!may_be_attacked(g, pi) || UNLIKELY(g.allied(row, pi))) continue;
        if (range > 0.0) {
            const double reach = std::max(range * g.visibility_percent(pi, entity_type::kEnderDragon), 2.0);
            if (square(g.ents_.x[row] - x) + square(g.ents_.y[row] - y) + square(g.ents_.z[row] - z) > reach * reach) continue;
        }
        if (line_of_sight && !sees(g, d, pi)) continue;
        const double dist = square(x - at[0]) + square(y - at[1]) + square(z - at[2]);
        if (best == -1.0 || dist < best) best = dist, found = pi;
    }
    return found;
}

// "targetLocation.distanceToSqr(dragon.getX(), dragon.getY(), dragon.getZ())"
double DragonPhases::distance_sqr(const Game& g, const Dragon& d, const double to[3]) {
    const u32 row = row_of(g, d);
    return square(to[0] - g.ents_.x[row]) + square(to[1] - g.ents_.y[row]) + square(to[2] - g.ents_.z[row]);
}

// "distToTarget < 100.0 || distToTarget > 22500.0 || dragon.horizontalCollision || dragon.verticalCollision", of a target it
// has or - "targetLocation == null ? 0.0 : ..." - has not. (The two flags are never set of what moves through everything:
// Entity.move clears them.)
bool DragonPhases::target_reached(const Game& g, const Dragon& d) {
    const Phase& p = d.phases[d.phase];
    const double dist = p.has_target ? distance_sqr(g, d, p.target) : 0.0;
    return dist < kNearTarget || dist > kFarFromTarget;
}

// EnderDragon.findClosestNode(): of where it is - and the nodes are made, if this is the first time.
u32 DragonPhases::closest_node(Game& g, Dragon& d) {
    if (!d.has_nodes) d.nodes.make([&](i32 x, i32 z) { return surface(g, x, z, false); });
    d.has_nodes = true;
    const u32 row = row_of(g, d);
    return closest_node_to(g, d, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
}
u32 DragonPhases::closest_node_to(const Game& g, const Dragon& d, double x, double y, double z) {
    return d.nodes.closest(floor_int(x), floor_int(y), floor_int(z), g.dragon_crystals(row_of(g, d)) != 0);
}

// "currentPath = dragon.findPath(from, to, finalNode)"
void DragonPhases::find_path(Game& g, Dragon& d, u32 from, u32 to, const BlockPos* last) {
    Phase& p = d.now();
    p.has_path = d.nodes.find_path(g.path_scratch_, from, to, last, g.dragon_crystals(row_of(g, d)) != 0, p.path);
    p.next = 0;
}

// A node on the outer ring of twelve - "node % 12", and twelve more below nought - or on the middle one of eight, "((node -
// 12) & 7) + 12".
u32 DragonPhases::ring_node(const Game&, const Dragon&, i32 node, bool outer) {
    if (!outer) return static_cast<u32>(((node - 12) & 7) + 12);
    node %= 12;
    return static_cast<u32>(node < 0 ? node + 12 : node);
}

// findNewTarget of the two that circle: one node on, the way they go round - which one time in eight is turned, and half the
// ring left out for it.
u32 DragonPhases::next_on_ring(Game& g, const Dragon& d, u32 from, bool& clockwise, bool outer) {
    i32 to = static_cast<i32>(from);
    if (g.random_int(8) == 0) clockwise = !clockwise, to += 6;
    to += clockwise ? 1 : -1;
    return ring_node(g, d, to, outer);
}

// navigateToNextPathNode: over the next node of its path, by up to twenty blocks. ("do { ... } while (yTarget <
// current.getY())": a float that is added to is never less.)
void DragonPhases::to_next_node(Game& g, Dragon& d) {
    Phase& p = d.now();
    if (!p.has_path || p.path_done()) return;
    const BlockPos at = p.path[p.next++];
    p.target[0] = static_cast<double>(at.x), p.target[2] = static_cast<double>(at.z);
    p.target[1] = static_cast<double>(static_cast<float>(at.y) + g.random_float() * 20.0f);
    p.has_target = true;
}

// Entity.calculateViewVector(xRot, yRot)
void DragonPhases::look_vector(const Game&, const Dragon&, float yaw, float pitch, double out[3]) {
    const float real_x = pitch * kRadians, real_y = -yaw * kRadians;
    const float y_cos = phys::mth_cos(static_cast<double>(real_y)), y_sin = phys::mth_sin(static_cast<double>(real_y));
    const float x_cos = phys::mth_cos(static_cast<double>(real_x)), x_sin = phys::mth_sin(static_cast<double>(real_x));
    out[0] = static_cast<double>(y_sin * x_cos), out[1] = static_cast<double>(-x_sin),
    out[2] = static_cast<double>(y_cos * x_cos);
}

// ---------------------------------------------------------------------------- it circles (DragonHoldingPatternPhase)

void DragonPhases::holding(Game& g, Dragon& d) {
    if (target_reached(g, d)) holding_target(g, d);
}

void DragonPhases::holding_target(Game& g, Dragon& d) {
    Phase& p = d.now();
    if (p.has_path && p.path_done()) {
        const BlockPos egg = podium(g);
        const i32 crystals = g.dragon_crystals(row_of(g, d));
        if (g.random_int(static_cast<u32>(java_add(crystals, 3))) == 0) return set(g, d, kLandingApproach);
        const double at[3] = {static_cast<double>(egg.x), static_cast<double>(egg.y), static_cast<double>(egg.z)};
        // The nearer somebody is to the egg, and the fewer crystals are left, the sooner it spits.
        if (const u32 near = nearest_player(g, d, at, -1.0, false); near != kNoRow) {
            // "egg.distToCenterSqr(playerNearestToEgg.position()) / 512.0"
            const double dist = (square(at[0] + 0.5 - g.ents_.x[near]) + square(at[1] + 0.5 - g.ents_.y[near]) +
                                 square(at[2] + 0.5 - g.ents_.z[near])) /
                                512.0;
            if (g.random_int(bound_of(dist + 2.0)) == 0 || g.random_int(static_cast<u32>(java_add(crystals, 2))) == 0)
                return strafe(g, d, near);
        }
    }
    if (!p.has_path || p.path_done()) {
        const u32 from = closest_node(g, d);
        // "getDragonFight() != null && getDragonFight().aliveCrystals() >= 0": of any fight - where the strafing phase asks for
        // more than none.
        const u32 to = next_on_ring(g, d, from, d.holding_clockwise, g.fights_with(row_of(g, d)));
        find_path(g, d, from, to, nullptr);
        if (p.has_path) ++p.next;
    }
    to_next_node(g, d);
}

// Where whoever it is after is, and how high.
void DragonPhases::sees_target(const Game& g, Dragon& d, u32 player) {
    const PoseSize size = g.size_of(player);
    d.attack_at[0] = g.ents_.x[player], d.attack_at[1] = g.ents_.y[player], d.attack_at[2] = g.ents_.z[player];
    d.attack_height = size.height, d.attack_eyes = size.eyes;
}

// strafePlayer: "setPhase(STRAFE_PLAYER); getPhase(STRAFE_PLAYER).setTarget(player)"
void DragonPhases::strafe(Game& g, Dragon& d, u32 player) {
    set(g, d, kStrafePlayer);
    const double x = g.ents_.x[player], y = g.ents_.y[player], z = g.ents_.z[player];
    d.has_attack_target = true;
    d.attack_target = g.ents_.handle(player);
    sees_target(g, d, player);  // (who leaves before its next tick is after this where they are now)
    // DragonStrafePlayerPhase.setTarget: by the nodes to the one nearest to that player, and on to who it is.
    const u32 row = row_of(g, d);
    const u32 from = closest_node(g, d), to = closest_node_to(g, d, x, y, z);
    BlockPos last{floor_int(x), 0, floor_int(z)};
    const double xd = static_cast<double>(last.x) - g.ents_.x[row], zd = static_cast<double>(last.z) - g.ents_.z[row];
    const double sd = std::sqrt(xd * xd + zd * zd);
    last.y = floor_int(y + std::min(0.4000000059604645 + sd / 80.0 - 1.0, 10.0));
    find_path(g, d, from, to, &last);
    if (!d.now().has_path) return;
    ++d.now().next;
    to_next_node(g, d);
}

void DragonPhases::crystal_destroyed(Game& g, Dragon& d, u32 player) {
    if (d.phase == kHoldingPattern && player != kNoRow && may_be_attacked(g, player)) strafe(g, d, player);
}

// ---------------------------------------------------------------------------- it spits (DragonStrafePlayerPhase)

void DragonPhases::strafing(Game& g, Dragon& d) {
    if (!d.has_attack_target) return set(g, d, kHoldingPattern);
    // Who has died or left the server is where they were last: vanilla goes by the object, which stays as it is. (Whoever goes to
    // another dimension alive takes it along - ServerPlayer.teleport -, and vanilla's dragon flies after where they are *there*;
    // here it is as with those who left: docs/conventions/end.md.)
    if (const u32 row = g.ents_.resolve(d.attack_target); row != kNoRow && !(g.ents_.flags[row] & flag::kGone))
        sees_target(g, d, row);
    Phase& p = d.now();
    const u32 row = row_of(g, d);
    const double* const at = d.attack_at;
    if (p.has_path && p.path_done()) {
        const double x = at[0] - g.ents_.x[row], z = at[2] - g.ents_.z[row];
        const double dist = std::sqrt(x * x + z * z);
        p.target[0] = at[0], p.target[2] = at[2];
        p.target[1] = at[1] + std::min(0.4000000059604645 + dist / 80.0 - 1.0, 10.0);
        p.has_target = true;
    }
    if (target_reached(g, d)) strafing_target(g, d);
    // It is within 64 blocks and in sight: five ticks of that, and as soon as it flies that way it spits.
    if (distance_sqr(g, d, at) < 4096.0 &&
        g.dragon_has_line_of_sight(row, {at[0], at[1] + static_cast<double>(d.attack_eyes), at[2]})) {
        ++p.time;
        const double aim[2] = {at[0] - g.ents_.x[row], at[2] - g.ents_.z[row]};
        const double dir[2] = {static_cast<double>(phys::mth_sin(static_cast<double>(g.ents_.yaw[row] * kRadians))),
                               static_cast<double>(-phys::mth_cos(static_cast<double>(g.ents_.yaw[row] * kRadians)))};
        const float angle = degrees_between(dir, aim) + 0.5f;
        if (p.time >= 5 && angle >= 0.0f && angle < 10.0f) spit(g, d);
    } else if (p.time > 0) {
        --p.time;
    }
}

// "new DragonFireball(level, dragon, direction.normalize())": from a block behind the middle of its head, to the middle of whom
// it is after - and with that it circles again.
void DragonPhases::spit(Game& g, Dragon& d) {
    const u32 row = row_of(g, d);
    double view[3];
    look_vector(g, d, g.ents_.head_yaw[row], g.ents_.pitch[row], view);  // (LivingEntity.getViewYRot: its head's)
    const double* const head = d.body.part[dragon_part::kHead];
    const double height = static_cast<double>(phys::kDragonPart[dragon_part::kHead].height);
    const double from[3] = {head[0] - view[0] * 1.0, head[1] + height * 0.5 + 0.5, head[2] - view[2] * 1.0};
    double way[3] = {d.attack_at[0] - from[0], d.attack_at[1] + static_cast<double>(d.attack_height) * 0.5 - from[1],
                     d.attack_at[2] - from[2]};
    const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    for (double& w : way) w = length < 9.999999747378752E-6 ? 0.0 : w / length;
    if (!g.silent(row))
        g.level_event(kSoundDragonShoot, {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])}, 0);
    g.shoot_dragon_fireball(row, from, way);
    Phase& p = d.now();
    p.time = 0;
    p.next = static_cast<u32>(p.path.size());  // "while (!currentPath.isDone()) currentPath.advance()"
    set(g, d, kHoldingPattern);
}

void DragonPhases::strafing_target(Game& g, Dragon& d) {
    Phase& p = d.now();
    if (!p.has_path || p.path_done()) {
        const u32 from = closest_node(g, d);
        const u32 to = next_on_ring(g, d, from, d.strafing_clockwise, g.dragon_crystals(row_of(g, d)) > 0);
        find_path(g, d, from, to, nullptr);
        if (p.has_path) ++p.next;
    }
    to_next_node(g, d);
}

// ---------------------------------------------------------------------------- it lands

// DragonLandingApproachPhase: round to the far side of the middle from who is nearest to it, and in over them.
void DragonPhases::approaching(Game& g, Dragon& d) {
    if (target_reached(g, d)) approaching_target(g, d);
}

void DragonPhases::approaching_target(Game& g, Dragon& d) {
    Phase& p = d.now();
    if (!p.has_path || p.path_done()) {
        const u32 from = closest_node(g, d);
        const BlockPos egg = podium(g);
        const double at[3] = {static_cast<double>(egg.x), static_cast<double>(egg.y), static_cast<double>(egg.z)};
        u32 to;
        if (const u32 near = nearest_player(g, d, at, -1.0, false); near != kNoRow) {
            double x = g.ents_.x[near], z = g.ents_.z[near];
            const double length = std::sqrt(x * x + z * z);
            const bool none = length < 9.999999747378752E-6;
            x = none ? 0.0 : x / length, z = none ? 0.0 : z / length;
            to = closest_node_to(g, d, -x * 40.0, 105.0, -z * 40.0);
        } else {
            to = closest_node_to(g, d, 40.0, static_cast<double>(egg.y), 0.0);
        }
        find_path(g, d, from, to, &egg);
        if (p.has_path) ++p.next;
    }
    to_next_node(g, d);
    if (p.has_path && p.path_done()) set(g, d, kLanding);
}

// DragonLandingPhase: down to the middle, and there it sits.
void DragonPhases::landing(Game& g, Dragon& d) {
    Phase& p = d.now();
    if (!p.has_target) {  // "Vec3.atBottomCenterOf(...)"
        const BlockPos egg = podium(g);
        p.target[0] = static_cast<double>(egg.x) + 0.5, p.target[1] = static_cast<double>(egg.y);
        p.target[2] = static_cast<double>(egg.z) + 0.5;
        p.has_target = true;
    }
    if (distance_sqr(g, d, p.target) < 1.0) {
        d.flame_count = 0;  // resetFlameCount
        set(g, d, kSittingScanning);
    }
}

// DragonTakeoffPhase: off, the way it looks, and once it is ten blocks from the middle it circles.
void DragonPhases::taking_off(Game& g, Dragon& d) {
    Phase& p = d.now();
    const u32 row = row_of(g, d);
    const BlockPos egg = podium(g);
    const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
    const double from_egg = square(static_cast<double>(egg.x) + 0.5 - x) + square(static_cast<double>(egg.y) + 0.5 - y) +
                            square(static_cast<double>(egg.z) + 0.5 - z);  // distToCenterSqr
    if (!d.takes_off && p.has_path) {
        if (!(from_egg < 100.0)) set(g, d, kHoldingPattern);
        return;
    }
    d.takes_off = false;
    // findNewTarget
    const u32 from = closest_node(g, d);
    // EnderDragon.getHeadLookVector, of one that takes off: the way its head looks, the lower the nearer it is to the egg
    const float dist = std::max(static_cast<float>(std::sqrt(from_egg)) / 4.0f, 1.0f);
    double look[3];
    look_vector(g, d, g.ents_.head_yaw[row], std::clamp(std::fmod(-(6.0f / dist) * 1.5f * 5.0f, 360.0f), -90.0f, 90.0f), look);
    const u32 near = closest_node_to(g, d, -look[0] * 40.0, 105.0, -look[2] * 40.0);
    find_path(g, d, from, ring_node(g, d, static_cast<i32>(near), g.dragon_crystals(row) > 0), nullptr);
    // navigateToNextPathNode, whose own first line passes the node it is at
    if (!p.has_path) return;
    ++p.next;
    to_next_node(g, d);
}

// ---------------------------------------------------------------------------- it sits

// DragonSittingFlamingPhase: ten seconds of its breath before it, four times at the most.
void DragonPhases::flaming(Game& g, Dragon& d) {
    Phase& p = d.now();
    p.time = java_add(p.time, 1);
    if (p.time >= 200) return set(g, d, d.flame_count >= 4 ? kTakeoff : kSittingScanning);
    if (p.time != 10) return;
    const u32 row = row_of(g, d);
    const double* const head = d.body.part[dragon_part::kHead];
    double look[2] = {head[0] - g.ents_.x[row], head[2] - g.ents_.z[row]};
    const double length = std::sqrt(look[0] * look[0] + look[1] * look[1]);
    for (double& l : look) l = length < 9.999999747378752E-6 ? 0.0 : l / length;
    const double x = head[0] + look[0] * 5.0 / 2.0, z = head[2] + look[1] * 5.0 / 2.0;
    const double middle = head[1] + static_cast<double>(phys::kDragonPart[dragon_part::kHead].height) * 0.5;
    // Down to the first block that is not air: on that it lies. ("isEmptyBlock"; and where there is none down to nought, at
    // the height of its head. What is over the world is air: a dragon that a tag has breathing a million blocks up looks from
    // the top of it.)
    double y = middle;
    if (const double top = static_cast<double>(g.world_.max_y() + 1); y > top + 1.0) y -= std::floor(y - top);
    while (world::is_air(g.world_.block(floor_int(x), floor_int(y), floor_int(z)))) {
        y -= 1.0;
        if (y < 0.0) {
            y = middle;
            break;
        }
    }
    Game::CloudSpec breath;
    breath.x = x, breath.y = static_cast<double>(floor_int(y) + 1), breath.z = z;
    breath.owner = g.ents_.handle(row);
    breath.radius = 5.0f, breath.duration = 200, breath.duration_scale = 0.25f;
    breath.particle = gen::particle::kDragonBreath, breath.particle_power = 1.0f;
    breath.effects.push_back({0, static_cast<u8>(gen::effect::kInstantDamage), 0});  // "new MobEffectInstance(INSTANT_DAMAGE)"
    const u32 cloud = g.spawn_cloud(breath);
    d.flame = cloud == kNoRow ? 0 : g.ents_.handle(cloud);
}

// DragonSittingScanningPhase: it looks for who is near, turns to them, and after a second and a quarter of that roars; with
// nobody there for five seconds it is off, at whom it sees from here.
void DragonPhases::scanning(Game& g, Dragon& d) {
    Phase& p = d.now();
    p.time = java_add(p.time, 1);
    const u32 row = row_of(g, d);
    const double at[3] = {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]};
    if (const u32 near = nearest_player(g, d, at, 20.0, true, 10.0); near != kNoRow) {
        if (p.time > 25) return set(g, d, kSittingAttacking);
        const double aim[2] = {g.ents_.x[near] - at[0], g.ents_.z[near] - at[2]};
        const double dir[2] = {static_cast<double>(phys::mth_sin(static_cast<double>(g.ents_.yaw[row] * kRadians))),
                               static_cast<double>(-phys::mth_cos(static_cast<double>(g.ents_.yaw[row] * kRadians)))};
        const float angle = degrees_between(dir, aim) + 0.5f;
        if (!(angle < 0.0f) && !(angle > 10.0f)) return;
        const double* const head = d.body.part[dragon_part::kHead];
        const double x = g.ents_.x[near] - head[0], z = g.ents_.z[near] - head[2];
        // "Math.clamp(Mth.wrapDegrees(180.0 - Mth.atan2(x, z) * 57.2957763671875 - (double) getYRot()), -100.0, 100.0)"
        double turned = std::fmod(180.0 - phys::mth_atan2(x, z) * kDegrees - static_cast<double>(g.ents_.yaw[row]), 360.0);
        if (turned >= 180.0) turned -= 360.0;
        if (turned < -180.0) turned += 360.0;
        turned = turned < -100.0 ? -100.0 : std::min(turned, 100.0);
        d.body.yaw_speed = d.body.yaw_speed * 0.8f;
        const float far = static_cast<float>(std::sqrt(x * x + z * z)) + 1.0f, capped = far > 40.0f ? 40.0f : far;
        d.body.yaw_speed = d.body.yaw_speed + static_cast<float>(turned) * (0.7f / capped / far);
        g.ents_.yaw[row] = g.ents_.yaw[row] + d.body.yaw_speed;
        return;
    }
    if (p.time < 100) return;
    const u32 seen = nearest_player(g, d, at, 150.0, true);
    set(g, d, kTakeoff);
    if (seen == kNoRow) return;
    set(g, d, kChargingPlayer);
    Phase& charge = d.now();
    charge.target[0] = g.ents_.x[seen], charge.target[1] = g.ents_.y[seen], charge.target[2] = g.ents_.z[seen];
    charge.has_target = true;
}

// ---------------------------------------------------------------------------- it charges, it dies

// DragonChargePlayerPhase: at where somebody was, and ten ticks on. (Ten: "if (timeSinceCharge > 0 && timeSinceCharge++ >=
// 10)" compares what it was.)
void DragonPhases::charging(Game& g, Dragon& d) {
    Phase& p = d.now();
    if (!p.has_target) return set(g, d, kHoldingPattern);  // (one a tag has charge at nobody)
    if (p.time > 0 && p.time++ >= 10) return set(g, d, kHoldingPattern);
    if (target_reached(g, d)) ++p.time;
}

// DragonDeathPhase: to the middle with the last of its health, and there that goes too. (It is MOTION_BLOCKING here, leaves
// and all, that says how high the middle is.)
void DragonPhases::dying(Game& g, Dragon& d) {
    Phase& p = d.now();
    p.time = java_add(p.time, 1);
    if (!p.has_target) {
        const BlockPos egg = podium(g, true);
        p.target[0] = static_cast<double>(egg.x) + 0.5, p.target[1] = static_cast<double>(egg.y);
        p.target[2] = static_cast<double>(egg.z) + 0.5;
        p.has_target = true;
    }
    g.set_health(row_of(g, d), target_reached(g, d) ? 0.0f : 1.0f);
}

}  // namespace server
