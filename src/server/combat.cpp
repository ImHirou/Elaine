// SPDX-License-Identifier: GPL-3.0-or-later
// A player hits something: the port of the path a left click on an entity runs down in vanilla
// (26.3), each function named after the method it follows.
//
//   ServerGamePacketListenerImpl.handleAttack, handleInteract   ->  on_attack(), on_interact()
//   AttackRange.isInRange, Player.cannotAttackWithItem           ->  within_attack_range(), cannot_attack_with()
//   Player.attack                                                ->  attack()
//   Player.causeExtraKnockback, doSweepAttack, attackVisualEffects,
//   itemAttackInteraction, damageStatsAndHearts                  ->  extra_knockback(), sweep_attack(), ...
//   EnchantmentHelper.doPostAttackEffectsWithItemSource          ->  post_attack_effects()
//   MaceItem (canSmashAttack, getAttackDamageBonus, hurtEnemy)   ->  can_smash(), mace_bonus(), mace_hurt_enemy()
//
// What a hit takes of its victim, and who is told of that, is Game::hurt's (server/damage.cpp);
// the arithmetic is server/combat.hpp's, what the stacks say item/combat.hpp's.
//
// How hard an arm hits is how long it has rested (Player.attackStrengthTicker): a count of the
// player's own ticks since its last punch, its last hit, or the tick another item came into its
// hand - kept as the tick it was last nought in (Player::attack_reset).
//
// What is NOT here, each left out where vanilla has it:
//   * a player's own velocity: this server moves no player, so one that is thrown back is thrown
//     from rest (Game::rest_velocity), and an attacker has nothing to lose "0.6 of" (see
//     docs/architecture.md, "Combat");
//   * Player.deflectProjectile (a fireball or a wind charge that is hit back): nothing flies here;
//   * teams (isAlliedTo), statistics, advancements, and a mob that minds who hit it;
//   * what a hit gives of mob effects (bane of arthropods' slowness): there are none.
#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "item/combat.hpp"
#include "phys/mth.hpp"
#include "server/combat.hpp"
#include "server/game.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
using text::Text;
namespace combat = proto::gen::combat;
namespace dmg = proto::gen::damage;
namespace gp = proto::gen::physics;
namespace flag = entity::flag;
namespace attr = entity::attr;
namespace equip = item::equip;

namespace {

constexpr float kPlayerWidth = 0.6f, kStandingHeight = 1.8f, kCrouchingHeight = 1.5f, kLowHeight = 0.6f;
constexpr float kEyeStanding = 1.62f, kEyeCrouching = 1.27f, kEyeLow = 0.4f;
constexpr double kDefaultKnockback = 0.4000000059604645;  // (double) 0.4f

// "yRot * ((float) Math.PI / 180.0f)", as every knockback of a player's has it.
ALWAYS_INLINE double radians(float degrees) { return static_cast<double>(degrees * 0.017453292f); }

}  // namespace

// Entity.getBoundingBox: a player's is its pose's, anything else's its type's.
world::Aabb Game::box_of(u32 row) const {
    if (row < players_.size()) {
        const u8 pose_now = ents_.pose[row];
        const float height = pose_now == pose::kStanding    ? kStandingHeight
                             : pose_now == pose::kCrouching ? kCrouchingHeight
                                                            : kLowHeight;
        return world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], kPlayerWidth, height);
    }
    const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
    return world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], info.width, info.height);
}

// Entity.getEyeY of a player: where its pose has its eyes.
double Game::eye_y(u32 pi) const {
    const u8 pose_now = ents_.pose[pi];
    return ents_.y[pi] + static_cast<double>(pose_now == pose::kStanding    ? kEyeStanding
                                             : pose_now == pose::kCrouching ? kEyeCrouching
                                                                            : kEyeLow);
}

// ServerLevel.sendParticles(particle, x, y, z, count, xDist, yDist, zDist, speed): to every player
// whose block is within 32 blocks of the place (BlockPos.closerToCenterThan). One serialization.
void Game::send_particles(u32 particle, double x, double y, double z, i32 count, double dx, double dy, double dz, double speed) {
    scratch_.clear();
    const float s = static_cast<float>(speed);
    write_packet(scratch_, s_.compression_threshold,
                 cb::LevelParticles{particle, false, false, x, y, z, static_cast<float>(dx), static_cast<float>(dy),
                                    static_cast<float>(dz), s, s, s, count, 0});
    for (u32 pi = 0, n = static_cast<u32>(players_.size()); pi < n; ++pi) {
        const double cx = static_cast<double>(floor_int(ents_.x[pi])) + 0.5 - x;
        const double cy = static_cast<double>(floor_int(ents_.y[pi])) + 0.5 - y;
        const double cz = static_cast<double>(floor_int(ents_.z[pi])) + 0.5 - z;
        if (cx * cx + cy * cy + cz * cz < 32.0 * 32.0) out(pi).append(scratch_.data, scratch_.len);
    }
}

// ServerPlayer.crit / magicCrit: "sendToTrackingPlayersAndSelf(this, new ClientboundAnimatePacket(entity, action))" -
// whoever sees the attacker, and the attacker, are shown the stars on what it hit.
void Game::animate(u32 pi, i32 target_id, u8 action) {
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::Animate{target_id, action});
    tracker_.broadcast(pi, {scratch_.data, scratch_.len}, out_.data());
    out(pi).append(scratch_.data, scratch_.len);
}

// ---------------------------------------------------------------------------- how hard

// Player.getAttackStrengthScale
float Game::attack_strength(u32 pi, float a) const {
    const Player& p = players_[pi];
    return hit::strength_scale(p.ticks - p.attack_reset, a,
                               hit::strength_delay(ents_.attrs.value(ents_.slot[pi], attr::kAttackSpeed)));
}

// Player.cannotAttackWithItem: a stack that asks for a charge (a spear: all of it) and an arm that
// has not rested so long, give or take `tolerance` ticks.
bool Game::cannot_attack_with(u32 pi, const ItemStack& stack, i32 tolerance) const {
    const Player& p = players_[pi];
    return hit::charge_short(item::minimum_attack_charge(stack), p.ticks - p.attack_reset, tolerance,
                             hit::strength_delay(ents_.attrs.value(ents_.slot[pi], attr::kAttackSpeed)));
}

// Player.isWithinAttackRange(weapon, box, buffer) -> AttackRange.isInRange: from the eyes to the
// box, no nearer than the weapon's least reach and no further than its most - a creative
// player's own two - each wider by the weapon's margin and by `buffer`. Without an ATTACK_RANGE
// (AttackRange.defaultFor): from nothing to the entity interaction range.
bool Game::within_attack_range(u32 pi, const ItemStack& weapon, const world::Aabb& box, double buffer) const {
    const double eye[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
    double d2 = 0;  // AABB.distanceToSqr(Vec3)
    for (u32 a = 0; a < 3; ++a) {
        const double d = std::max(std::max(box.min[a] - eye[a], eye[a] - box.max[a]), 0.0);
        d2 += d * d;
    }
    const double distance = std::sqrt(d2);
    float least, most, margin;
    if (const combat::Range* r = item::attack_range_of(weapon)) {
        const bool creative = players_[pi].mode == GameType::kCreative;  // Player.isCreative
        least = creative ? r->min_creative_reach : r->min_reach;
        most = creative ? r->max_creative_reach : r->max_reach;
        margin = r->hitbox_margin;
    } else {
        least = 0.0f, most = static_cast<float>(entity_reach(pi)), margin = 0.0f;
    }
    const double min_reach = static_cast<double>(least - margin) - buffer;
    const double max_reach = static_cast<double>(most + margin) + buffer;
    return distance >= min_reach && distance <= max_reach;
}

// ---------------------------------------------------------------------------- the packets

// handleAttack. (May kick: nothing of the player after it.)
void Game::on_attack(u32 pi, const sb::Attack& a) {
    Player& p = players_[pi];
    if (!client_loaded(p) || p.spectator()) return;
    const u32 row = ents_.by_net_id(a.id);  // Level.getEntityOrPart
    if (row == kNone) return;
    const ItemStack held = p.menu.inv.selected_item();
    if (!within_attack_range(pi, held, box_of(row), 3.0)) return;
    // A weapon that stabs has its own packet (player_action STAB): a hit with it is none.
    if (item::piercing_of(held)) return;
    if (row == pi || (combat::kAttackable[ents_.type[row]] & combat::kKicks)) {
        LOG_WARN("Player %s tried to attack an invalid entity", p.name.c_str());
        kick(pi, Text::translatable("multiplayer.disconnect.invalid_entity_attacked"));
        return;
    }
    if (cannot_attack_with(pi, held, 5)) return;
    attack(pi, row);
}

// handleInteract: the right button on an entity. What an entity does about that is its class's
// (Entity.interact: a name tag, shears, a saddle, an armor stand's slots) and none of it is here
// yet; what the packet says of the player itself is.
void Game::on_interact(u32 pi, const sb::Interact& i) {
    Player& p = players_[pi];
    if (!client_loaded(p)) return;
    p.shift = i.secondary;  // "player.setShiftKeyDown(packet.usingSecondaryAction())"
    ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);
}

// ---------------------------------------------------------------------------- the hit

// ItemStack.getDamageSource(attacker): the stack's DAMAGE_TYPE (a spear's), else what its class
// says (Item.getItemDamageSource: a mace that comes down on its victim), else the attacker's own -
// a player's is player_attack. Whatever it is, the attacker dealt it itself.
entity::DamageSource Game::attack_source(u32 pi, const ItemStack& weapon) const {
    DamageSource source;
    const u32 type = item::damage_type_of(weapon);
    // MaceItem.getItemDamageSource: "canSmashAttack(attacker) ? damageSources().mace(attacker) : null"
    const bool smash = !weapon.empty() && weapon.info().kind == gen::item_kind::kMace && can_smash(pi);
    source.type = type != combat::kNone ? type : smash ? dmg::kMaceSmash : dmg::kPlayerAttack;
    source.cause = source.direct = ents_.slot[pi];
    return source;
}

// MaceItem.canSmashAttack: "attacker.fallDistance > 1.5f && !attacker.isFallFlying()" - it has
// come down a block and a half. (Nothing glides here.)
bool Game::can_smash(u32 pi) const { return movers_[ents_.slot[pi]].body.fall_distance > 1.5; }

// MaceItem.getAttackDamageBonus: what a mace adds for the fall behind it - four a block for the
// first three, two a block up to eight, one a block from there - and what density adds a block.
float Game::mace_bonus(u32 pi, const ItemStack& weapon, const item::Hit& who) const {
    if (weapon.empty() || weapon.info().kind != gen::item_kind::kMace || !can_smash(pi)) return 0.0f;
    const double fall = movers_[ents_.slot[pi]].body.fall_distance;
    return static_cast<float>(hit::smash_damage(fall) + static_cast<double>(item::enchanted_smash(weapon, who, 0.0f)) * fall);
}

// MaceItem.hurtEnemy, of a mace that came down on its victim: its holder stops falling - and
// what is left of the fall hurts only by what lies below here (setIgnoreFallDamageFromCurrentImpulse) -
// the blow is heard, heavier from more than five blocks, and what stands within three and a half
// blocks of the victim is thrown away from it (MaceItem.knockback).
void Game::mace_hurt_enemy(u32 pi, entity::Handle target) {
    if (!can_smash(pi)) return;
    Player& p = players_[pi];
    const double fall = movers_[ents_.slot[pi]].body.fall_distance;
    const double x = ents_.x[pi], y = ents_.y[pi], z = ents_.z[pi];
    ents_.vy[pi] = 0.009999999776482582;  // "getDeltaMovement().with(Direction.Axis.Y, 0.01f)"
    // calculateImpactPosition: where an impulse it is still under began, if that is not above it.
    if (!(p.impulse && p.impulse_y <= y)) p.impulse_y = y;
    p.impulse = true;
    p.impulse_grace = std::max<u8>(p.impulse_grace, 40);  // applyPostImpulseGraceTime(40)
    send(pi, cb::SetEntityMotion{ents_.net_id(pi), ents_.vx[pi], ents_.vy[pi], ents_.vz[pi]});
    const u32 row = ents_.resolve(target);
    const bool grounded = row != kNone && (ents_.flags[row] & flag::kOnGround);
    // (On the ground it also raises the dust of its landing - ServerPlayer.setSpawnExtraParticlesOnFall -
    // which nothing here sends: docs/architecture.md, "Combat".)
    play_sound(!grounded    ? gen::sound::kItemMaceSmashAir
               : fall > 5.0 ? gen::sound::kItemMaceSmashGroundHeavy
                            : gen::sound::kItemMaceSmashGround,
               x, y, z);
    if (row == kNone) return;
    // "level.levelEvent(2013, entity.getOnPos(), 750)": LevelEvent.PARTICLES_SMASH_ATTACK, from the block under the victim.
    const double tx = ents_.x[row], ty = ents_.y[row], tz = ents_.z[row];
    level_event(2013, {floor_int(tx), floor_int(ty - 1.0E-5), floor_int(tz)}, 750);
    world::Aabb box = box_of(row);  // "entity.getBoundingBox().inflate(3.5)"
    for (u32 a = 0; a < 3; ++a) box.min[a] -= 3.5, box.max[a] += 3.5;
    std::vector<entity::Handle> near;
    living_in(box, near);
    const entity::Handle self = ents_.handle(pi);
    for (const entity::Handle h : near) {
        if (h == self || h == target) continue;
        const u32 n = ents_.resolve(h);
        if (n == kNone) continue;
        // knockbackPredicate: no marker, nobody who flies as a creative player. (Allies and pets: there are none.)
        const entity::Cold* cold = ents_.cold(n);
        if (ents_.type[n] == entity_type::kArmorStand && cold && (cold->bits & entity::cold::kMarker)) continue;
        if (n < players_.size() && players_[n].mode == GameType::kCreative && players_[n].flying) continue;
        const double dx = ents_.x[n] - tx, dy = ents_.y[n] - ty, dz = ents_.z[n] - tz;
        const double d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > 3.5 * 3.5) continue;
        // getKnockbackPower: "(3.5 - direction.length()) * 0.7f * (fallDistance > 5.0 ? 2 : 1) * (1.0 - knockback_resistance)"
        const double length = std::sqrt(d2);
        const double power = (3.5 - length) * 0.699999988079071 * static_cast<double>(fall > 5.0 ? 2 : 1) *
                             (1.0 - ents_.attrs.value(ents_.slot[n], attr::kKnockbackResistance));
        if (!(power > 0.0)) continue;
        // "direction.normalize().scale(power)": Vec3.normalize is nothing for what is shorter than 1e-5
        const double kx = length < 1.0E-5 ? 0.0 : dx / length * power, kz = length < 1.0E-5 ? 0.0 : dz / length * power;
        push(n, kx, 0.699999988079071, kz);
        if (n < players_.size()) send(n, cb::SetEntityMotion{ents_.net_id(n), ents_.vx[n], ents_.vy[n], ents_.vz[n]});
    }
}

// Player.canCriticalAttack: it is coming down, off the ground and off anything to climb, out of
// the water, on its own feet and not sprinting - and what it hits lives.
bool Game::can_crit(u32 pi, u32 row) const {
    const phys::Body& body = movers_[ents_.slot[pi]].body;
    if (!(body.fall_distance > 0.0) || (ents_.flags[pi] & flag::kOnGround)) return false;
    const world::BlockState in = world_.block(floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi]));
    if (in != world::kAir && (gp::kMaterials[gp::kState[in] >> gp::kMaterialShift].flags & gp::kClimbable)) return false;
    if (body.in_water) return false;
    if (!living(row)) return false;
    return !((ents_.shared_flags[pi] >> entity::shared_flag::kSprinting) & 1);
}

// Player.attack(entity).
void Game::attack(u32 pi, u32 row) {
    Player& p = players_[pi];
    const u32 type = ents_.type[row];
    // cannotAttack: "!entity.isAttackable() || entity.skipAttackInteraction(this)" - the second is
    // spawn protection's (ArmorStand, BlockAttachedEntity), of which there is none.
    if (combat::kAttackable[type] & combat::kNotAttackable) return;
    float base = static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kAttackDamage));
    const ItemStack weapon = p.menu.inv.selected_item();  // getWeaponItem
    const DamageSource source = attack_source(pi, weapon);
    const float scale = attack_strength(pi, 0.5f);
    const item::Hit who{type, entity_type::kPlayer, entity_type::kPlayer};
    // "attackStrengthScale * (getEnchantedDamage(entity, baseDamage, damageSource) - baseDamage)"
    const float magic = scale * (item::enchanted_damage(weapon, who, base) - base);
    base = base * hit::damage_scale(scale);
    p.attack_reset = p.ticks;  // onAttack: resetOnlyAttackStrengthTicker
    const double x = ents_.x[pi], y = ents_.y[pi], z = ents_.z[pi];
    if (base > 0.0f || magic > 0.0f) {
        const bool full = scale > 0.9f;
        bool knock = false;
        if (((ents_.shared_flags[pi] >> entity::shared_flag::kSprinting) & 1) && full) {
            play_sound(gen::sound::kEntityPlayerAttackKnockback, x, y, z);
            knock = true;
        }
        base = base + mace_bonus(pi, weapon, who);  // Item.getAttackDamageBonus: a mace's alone
        const bool crit = full && can_crit(pi, row);
        if (crit) base = base * 1.5f;
        const float total = base + magic;
        // isSweepAttack: a rested arm, on the ground, no faster than a walk, with a sword.
        bool sweep = false;
        if (full && !crit && !knock && (ents_.flags[pi] & flag::kOnGround)) {
            const double speed2 =
                p.known[0] * p.known[0] + p.known[2] * p.known[2];  // getKnownMovement().horizontalDistanceSqr()
            // "(double) getSpeed() * 2.5": LivingEntity.speed, which Player.aiStep sets to its movement_speed
            const double most =
                static_cast<double>(static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kMovementSpeed))) * 2.5;
            sweep = speed2 < most * most && item::is_sword(weapon);
        }
        const bool was_living = living(row);
        const float old_health = was_living ? health(row) : 0.0f;
        const double old[3] = {ents_.vx[row], ents_.vy[row], ents_.vz[row]};
        const world::Aabb box = box_of(row);
        const double middle[3] = {ents_.x[row], ents_.y[row] + (box.max[1] - box.min[1]) * 0.5, ents_.z[row]};
        const i32 target_id = ents_.net_id(row);
        const entity::Handle target = ents_.handle(row);
        const bool was_hurt = hurt(row, source, total);  // (rows may have moved: the target is its handle from here on)
        if (was_hurt) {
            // "getKnockback(entity, damageSource) + (knockbackAttack ? 0.5f : 0.0f)"
            const float back = item::enchanted_knockback(
                                   weapon, who, static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kAttackKnockback))) /
                               2.0f;
            extra_knockback(pi, ents_.resolve(target), back + (knock ? 0.5f : 0.0f), old);
            if (sweep) sweep_attack(pi, target, box, base, source, scale);
            attack_effects(pi, target_id, crit, sweep, full, false, magic);
            item_attack_interaction(pi, target, was_living, source, true);
            // damageStatsAndHearts: what it took, as hearts flying off - if it took more than a heart.
            if (const u32 now = ents_.resolve(target); was_living && now != kNone) {
                const float dealt = old_health - health(now);
                if (dealt > 2.0f)
                    send_particles(gen::particle::kDamageIndicator, middle[0], middle[1], middle[2],
                                   static_cast<i32>(static_cast<double>(dealt) * 0.5), 0.1, 0.0, 0.1, 0.2);
            }
            cause_exhaustion(pi, 0.1f);
        } else {
            play_sound(gen::sound::kEntityPlayerAttackNodamage, x, y, z);
        }
    }
}

// Player.causeExtraKnockback: what is hit is thrown the way its attacker looks - what lives by
// LivingEntity.knockback, anything else by a push - and the attacker stops sprinting. A player
// that was hit is told its velocity at once, and has what it had before again (the server moves
// no player by it; its client does).
void Game::extra_knockback(u32 pi, u32 row, float amount, const double old[3]) {
    if (amount > 0.0f) {
        const double yaw = radians(ents_.yaw[pi]);
        if (row != kNone) {
            if (living(row))
                knockback(row, static_cast<double>(amount), static_cast<double>(phys::mth_sin(yaw)),
                          static_cast<double>(-phys::mth_cos(yaw)));
            else
                push(row, static_cast<double>(-phys::mth_sin(yaw) * amount), 0.1,
                     static_cast<double>(phys::mth_cos(yaw) * amount));
        }
        ents_.vx[pi] = ents_.vx[pi] * 0.6, ents_.vz[pi] = ents_.vz[pi] * 0.6;  // "getDeltaMovement().multiply(0.6, 1.0, 0.6)"
        set_sprinting(pi, false);
    }
    if (row != kNone && row < players_.size() && (ents_.flags[row] & flag::kSyncVelocity)) {
        send(row, cb::SetEntityMotion{ents_.net_id(row), ents_.vx[row], ents_.vy[row], ents_.vz[row]});
        ents_.flags[row] &= static_cast<u16>(~flag::kSyncVelocity);
        ents_.vx[row] = old[0], ents_.vy[row] = old[1], ents_.vz[row] = old[2];
    }
}

// Level.getEntitiesOfClass(LivingEntity.class, box): what lives and touches the box, but for
// spectators (EntitySelector.NO_SPECTATORS) - as handles, since what is done to one may move the
// rows. In the order of the grid's cells, where vanilla has that of its entity sections.
void Game::living_in(const world::Aabb& box, std::vector<entity::Handle>& found) {
    found.clear();
    const double reach = static_cast<double>(push_half_width_);
    push_scratch_.clear();
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) { push_scratch_.push_back(slot); });
    const u32 np = static_cast<u32>(players_.size());
    for (const u32 slot : push_scratch_) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone || !living(row)) continue;
        if (row < np && (players_[row].spectator() || players_[row].dead)) continue;
        if (world::intersects(box, box_of(row))) found.push_back(ents_.handle(row));
    }
}

// Player.doSweepAttack: a sword's swing takes what stands about its victim - within a block of
// its box and three of the attacker - for one point and what sweeping edge adds, and throws it back.
void Game::sweep_attack(u32 pi, entity::Handle target, const world::Aabb& target_box, float base, const DamageSource& source,
                        float scale) {
    const double x = ents_.x[pi], y = ents_.y[pi], z = ents_.z[pi];
    play_sound(gen::sound::kEntityPlayerAttackSweep, x, y, z);
    const float sweep_damage = 1.0f + static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kSweepingDamageRatio)) * base;
    world::Aabb box = target_box;  // "entity.getBoundingBox().inflate(1.0, 0.25, 1.0)"
    box.min[0] -= 1.0, box.min[1] -= 0.25, box.min[2] -= 1.0;
    box.max[0] += 1.0, box.max[1] += 0.25, box.max[2] += 1.0;
    std::vector<entity::Handle> near;
    living_in(box, near);
    const entity::Handle self = ents_.handle(pi);
    const double yaw = radians(ents_.yaw[pi]);
    for (const entity::Handle h : near) {
        if (h == self || h == target) continue;
        u32 row = ents_.resolve(h);
        if (row == kNone) continue;
        const entity::Cold* cold = ents_.cold(row);
        if (ents_.type[row] == entity_type::kArmorStand && cold && (cold->bits & entity::cold::kMarker)) continue;
        const double dx = ents_.x[row] - x, dy = ents_.y[row] - y, dz = ents_.z[row] - z;
        if (dx * dx + dy * dy + dz * dz >= 9.0) continue;  // "distanceToSqr(nearby) < 9.0"
        const ItemStack weapon = players_[pi].menu.inv.selected_item();
        const item::Hit who{ents_.type[row], entity_type::kPlayer, entity_type::kPlayer};
        const float damage = item::enchanted_damage(weapon, who, sweep_damage) * scale;
        if (!hurt(row, source, damage)) continue;
        if ((row = ents_.resolve(h)) != kNone)
            knockback(row, kDefaultKnockback, static_cast<double>(phys::mth_sin(yaw)), static_cast<double>(-phys::mth_cos(yaw)));
        // EnchantmentHelper.doPostAttackEffects(level, nearby, source): with the attacker's weapon
        post_attack_effects(h, source, &players_[pi].menu.inv.selected_item());
    }
    const double dx = static_cast<double>(-phys::mth_sin(yaw)), dz = static_cast<double>(phys::mth_cos(yaw));
    const world::Aabb own = box_of(pi);
    send_particles(gen::particle::kSweepAttack, x + dx, y + (own.max[1] - own.min[1]) * 0.5, z + dz, 0, dx, 0.0, dz, 0.0);
}

// Player.attackVisualEffects: what a hit sounds like - critical, or strong or weak by how rested
// the arm was; a sweep and a stab have their own - and the stars of a critical and of an
// enchanted one.
void Game::attack_effects(u32 pi, i32 target_id, bool crit, bool sweep, bool full, bool stab, float magic) {
    const double x = ents_.x[pi], y = ents_.y[pi], z = ents_.z[pi];
    if (crit) {
        play_sound(gen::sound::kEntityPlayerAttackCrit, x, y, z);
        animate(pi, target_id, cb::Animate::kCriticalHit);
    }
    if (!crit && !sweep && !stab)
        play_sound(full ? gen::sound::kEntityPlayerAttackStrong : gen::sound::kEntityPlayerAttackWeak, x, y, z);
    if (magic > 0.0f) animate(pi, target_id, cb::Animate::kMagicCriticalHit);
}

// Player.itemAttackInteraction: what the stack does about having hit - its class's hooks
// (Item.hurtEnemy, postHurtEnemy), its enchantments' and the victim's (POST_ATTACK), and - a stack
// with a WEAPON component - its wear.
void Game::item_attack_interaction(u32 pi, entity::Handle target, bool target_lives, const DamageSource& source, bool apply) {
    bool item_hurt = false;
    if (target_lives) {
        // ItemStack.hurtEnemy: "getItem().hurtEnemy(...); return has(WEAPON)"
        const ItemStack& with = players_[pi].menu.inv.selected_item();
        if (!with.empty() && with.info().kind == gen::item_kind::kMace) mace_hurt_enemy(pi, target);
        item_hurt = item::weapon_of(players_[pi].menu.inv.selected_item()).is;
    }
    if (apply) post_attack_effects(target, source, &players_[pi].menu.inv.selected_item());
    const ItemStack& held = players_[pi].menu.inv.selected_item();
    if (!held.empty() && target_lives && item_hurt) {
        // ItemStack.postHurtEnemy: "getItem().postHurtEnemy(...); hurtAndBreak(weapon.itemDamagePerAttack(), attacker, MAINHAND)"
        // - MaceItem's: after a smash its holder has not fallen.
        if (held.info().kind == gen::item_kind::kMace && can_smash(pi)) movers_[ents_.slot[pi]].body.fall_distance = 0;
        if (const item::Weapon w = item::weapon_of(held); w.is) hurt_and_break(pi, 0, w.wear_per_attack);
    }
}

// EnchantmentHelper.doPostAttackEffectsWithItemSource(level, victim, source, weapon): the
// enchantments' POST_ATTACK effects - those of what the victim holds and wears first (thorns),
// then those of the weapon in its dealer's main hand (fire aspect).
void Game::post_attack_effects(entity::Handle victim, const DamageSource& source, const ItemStack* weapon) {
    const bool direct = source.cause == source.direct;  // DamageSource.isDirect
    // runIterationOnEquipment(victim, ...): slot by slot, the enchantments that are for the slot -
    // those of their effects whose `enchanted` is the victim. In the jar's data that is thorns: at
    // a chance by its level, whoever dealt the hit is hurt by between one and five, and the piece
    // that did it wears.
    if (u32 row = ents_.resolve(victim); row != kNone && living(row)) {
        for (u32 slot = 0; slot < equip::kCount; ++slot) {
            if (LIKELY(!equipment(row, slot).enchanted())) continue;
            const ItemStack piece = equipment(row, slot);  // (copied: the effect wears the stack it is read from)
            for (u32 i = 0; i < combat::kThornsCount; ++i) {
                const combat::Thorns& e = combat::kThorns[i];
                if (e.enchanted != combat::kTargetVictim || !item::enchantment_for_slot(e.enchantment, slot)) continue;
                const i32 level = static_cast<i32>(piece.enchantment_level(e.enchantment));
                if (!level) continue;
                // LootItemRandomChanceCondition: "context.getRandom().nextFloat() < chance"
                const float draw = random_float();
                if (!(draw < item::level_value(e.chance, level))) continue;
                const u32 whom = e.affected == combat::kTargetVictim ? row
                                 : e.affected == combat::kTargetAttacker
                                     ? (source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause))
                                     : (source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct));
                if (whom == kNone) continue;
                // DamageEntity: "Mth.randomBetween(entity.getRandom(), min, max)", dealt by the stack's owner
                const float least = item::level_value(e.min, level), most = item::level_value(e.max, level);
                const float damage = random_float() * (most - least) + least;
                DamageSource thorns;
                thorns.type = e.damage_type;
                thorns.cause = thorns.direct = ents_.slot[row];
                hurt(whom, thorns, damage);
                // ChangeItemDamage: "(int) amount.calculate(level)" off the stack that did it
                if ((row = ents_.resolve(victim)) == kNone) return;
                wear(row, slot, static_cast<i32>(item::level_value(e.wear, level)));
            }
        }
    }
    if (weapon && source.cause != entity::kNoEntity && LIKELY(!weapon->empty()) && UNLIKELY(weapon->enchanted())) {
        const ItemStack stack = *weapon;  // (an effect may wear the stack it is read from)
        // runIterationOnItem(weapon, MAINHAND, attacker, ...): the enchantments that are for the main hand
        for (u32 i = 0; i < combat::kIgnitesCount; ++i) {
            const combat::Ignite& e = combat::kIgnites[i];
            if (e.enchanted != combat::kTargetAttacker || !direct || !item::enchantment_for_slot(e.enchantment, equip::kMainhand))
                continue;
            const u32 level = stack.enchantment_level(e.enchantment);
            if (!level) continue;
            // (affected: the victim, the attacker, or what hit - which a blow by hand is the attacker)
            const u32 row = e.affected == combat::kTargetVictim ? ents_.resolve(victim) : ents_.by_slot(source.cause);
            if (row != kNone) ignite(row, item::level_value(e.seconds, static_cast<i32>(level)));
        }
        // ExplodeEffect (wind burst): for a dealer that has come down so far and does not fly, a burst
        // of wind where the affected stands - it hurts nothing and breaks nothing, and throws what is
        // about, the dealer first of all, by the enchantment's level.
        for (u32 i = 0; i < combat::kExplodesCount; ++i) {
            const combat::Explode& e = combat::kExplodes[i];
            if (e.enchanted != combat::kTargetAttacker || !item::enchantment_for_slot(e.enchantment, equip::kMainhand)) continue;
            const u32 level = stack.enchantment_level(e.enchantment);
            if (!level) continue;
            // (the requirement asks the direct attacker: of a blow by hand, the dealer)
            const u32 by = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
            if (by == kNone || !living(by) || (by < players_.size() && players_[by].flying)) continue;
            if (!(movers_[ents_.slot[by]].body.fall_distance >= static_cast<double>(e.fall_min))) continue;
            const u32 at = e.affected == combat::kTargetVictim ? ents_.resolve(victim) : ents_.by_slot(source.cause);
            if (at == kNone) continue;
            // LevelBasedValue.Lookup: "level <= values.size() ? values.get(level - 1) : fallback.calculate(level)"
            const Blast wind{level <= 3 ? e.knockback[level - 1] : item::level_value(e.knockback_else, static_cast<i32>(level)),
                             false,
                             false,
                             true,
                             false,
                             e.small_particle,
                             e.large_particle,
                             e.sound};
            explode(ents_.x[at], ents_.y[at], ents_.z[at], e.radius, kNone, &wind);
        }
    }
}

}  // namespace server
