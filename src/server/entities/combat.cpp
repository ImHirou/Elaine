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
//   Player.deflectProjectile                                    ->  deflect_projectile() (server/entities/wind_charges.cpp)
//   PiercingWeapon.attack, ProjectileUtil.getHitEntitiesAlong,
//   Player.stabAttack                                            ->  piercing_attack(), entities_along(), stab_attack()
//   KineticWeapon.damageEntities                                 ->  kinetic_tick()
//   EnchantmentHelper.doPostPiercingAttackEffects                ->  post_piercing_attack()
//
// What a hit takes of its victim, and who is told of that, is Game::hurt's (server/entities/damage.cpp);
// the arithmetic is server/entities/combat.hpp's, what the stacks say item/combat.hpp's.
//
// How hard an arm hits is how long it has rested (Player.attackStrengthTicker): a count of the
// player's own ticks since its last punch, its last hit, or the tick another item came into its
// hand - kept as the tick it was last nought in (Player::attack_reset).
//
// What is NOT here, each left out where vanilla has it:
//   * the impulse a mace leaves on a mob that came down with it (a fox): only a player's fall is asked about one.
#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "item/combat.hpp"
#include "phys/mth.hpp"
#include "server/entities/combat.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/criteria.hpp"
#include "server/records/tracks.hpp"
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

// Entity.isAttackable, and who is put out for hitting it. AbstractArrow's: "is(EntityTypeTags.REDIRECTABLE_PROJECTILE)".
u32 attackable(u32 type) {
    const u32 says = combat::kAttackable[type];
    if (LIKELY(says != combat::kIfRedirectable)) return says;
    const bool may = gen::tag::has(gen::tag::entity_type::kRedirectableProjectile, type);
    return may ? 0 : combat::kNotAttackable | combat::kKicks;
}

constexpr double kDefaultKnockback = 0.4000000059604645;  // (double) 0.4f

// "yRot * ((float) Math.PI / 180.0f)", as every knockback of a player's has it.
ALWAYS_INLINE double radians(float degrees) { return static_cast<double>(degrees * 0.017453292f); }

}  // namespace

// Entity.getBoundingBox: a player's is its pose's, anything else's its type's - or its own, where it has one (size_of).
world::Aabb Game::box_of(u32 row) const {
    if (row < players_.size()) {
        const PoseSize size = pose_size(ents_.pose[row]);
        return world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], size.width, size.height);
    }
    const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
    // (A shulker's is by the face it sits on and how far it is open: Shulker.makeBoundingBox.)
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) return shulker_box(row);
    if (UNLIKELY(hangs(row)))
        return hung_of(row)->box;  // (...and of what hangs by the way it faces: server/entities/hanging.cpp)
    // (A wind charge's is about its middle: AbstractWindCharge.makeBoundingBox.)
    if (UNLIKELY(ents_.type[row] == entity_type::kWindCharge || ents_.type[row] == entity_type::kBreezeWindCharge))
        return world::entity_box(ents_.x[row], ents_.y[row] - phys::kWindChargeDown, ents_.z[row], info.width, info.height);
    // (A baby is smaller: AgeableMob.DATA_BABY_ID, Zombie.DATA_BABY_ID -> refreshDimensions. So is a camel that lies, a
    // sniffer that digs, a goat that jumps far.)
    if (const entity::Cold* cold = ents_.cold(row); UNLIKELY(cold != nullptr) && has_own_size(row, *cold)) {
        const PoseSize size = size_of_ageable(row);
        return world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], size.width, size.height);
    }
    return world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], info.width, info.height);
}

// Entity.getEyeY of a player: where its pose has its eyes.
double Game::eye_y(u32 pi) const { return ents_.y[pi] + static_cast<double>(pose_size(ents_.pose[pi]).eyes); }

// ServerLevel.sendParticles(particle, x, y, z, count, xDist, yDist, zDist, speed): to every player
// whose block is within 32 blocks of the place (BlockPos.closerToCenterThan). One serialization.
u32 Game::send_particles(u32 particle, double x, double y, double z, i32 count, double dx, double dy, double dz, double speed,
                         u32 item, u32 block, const cb::LevelParticles::Vibration* vibration) {
    const float s = static_cast<float>(speed);
    return send_particles(cb::LevelParticles{particle, false, false, x, y, z, static_cast<float>(dx), static_cast<float>(dy),
                                             static_cast<float>(dz), s, s, s, count, 0, item, block, nullptr, vibration});
}

u32 Game::send_particles(const cb::LevelParticles& particles) {
    if (UNLIKELY(!may_be_loud())) return 0;
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, particles);
    const double x = particles.x, y = particles.y, z = particles.z;
    const bool vibration = particles.vibration != nullptr;
    u32 told = 0;
    // (Of vibrations a tick may bring thousands: asked are those near its chunk, who are all that can be so near.)
    const std::span<const u32> near = vibration ? players_near(chunk_of(x), chunk_of(z)).players : std::span<const u32>{};
    for (u32 i = 0, n = static_cast<u32>(vibration ? near.size() : players_.size()); i < n; ++i) {
        const u32 pi = vibration ? near[i] : i;
        const double cx = static_cast<double>(floor_int(ents_.x[pi])) + 0.5 - x;
        const double cy = static_cast<double>(floor_int(ents_.y[pi])) + 0.5 - y;
        const double cz = static_cast<double>(floor_int(ents_.z[pi])) + 0.5 - z;
        if (cx * cx + cy * cy + cz * cz < 32.0 * 32.0) out(pi).append(scratch_.data, scratch_.len), ++told;
    }
    return told;
}

// ServerLevel.sendParticles(option, overrideLimiter, alwaysShow, x, y, z, 1, 0, 0, 0, 0), both true, of a TrailParticleOption:
// what is shown whatever a client's settings say goes to everyone within 512 blocks.
void Game::send_trail(double x, double y, double z, const cb::LevelParticles::Trail& trail) {
    if (UNLIKELY(!may_be_loud())) return;
    scratch_.clear();
    cb::LevelParticles pkt{gen::particle::kTrail, true, true, x, y, z, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1};
    pkt.trail = &trail;
    write_packet(scratch_, s_.compression_threshold, pkt);
    for (u32 pi = 0, n = static_cast<u32>(players_.size()); pi < n; ++pi) {
        const double cx = static_cast<double>(floor_int(ents_.x[pi])) + 0.5 - x;
        const double cy = static_cast<double>(floor_int(ents_.y[pi])) + 0.5 - y;
        const double cz = static_cast<double>(floor_int(ents_.z[pi])) + 0.5 - z;
        if (cx * cx + cy * cy + cz * cz < 512.0 * 512.0) out(pi).append(scratch_.data, scratch_.len);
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
    combat::Range own;
    if (const combat::Range* r = item::attack_range_of(weapon, own)) {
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
    acted(pi);
    // Level.getEntityOrPart: a dragon is hit where a part of it is, and is as far away as that.
    u32 part = kNone, row = named_by(pi, a.id);
    if (row == kNone && (row = part_named_by(pi, a.id, part)) == kNone) return;
    if (UNLIKELY(!in_border(block_of_target(row, part)))) return;  // "getWorldBorder().isWithinBounds(target.blockPosition())"
    const ItemStack held = p.menu.inv.selected_item();
    if (!within_attack_range(pi, held, part == kNone ? box_of(row) : dragon_part_box(row, part), 3.0)) return;
    // A weapon that stabs has its own packet (player_action STAB): a hit with it is none.
    if (item::is_piercing(held)) return;
    // (No client comes to this by itself: it cannot aim at itself, an item, an orb or an arrow - Entity.isPickable -, and
    // the number of what it could aim at is no other thing's before it has seen it go: entity::Store::kRestMs.)
    if (row == pi || (attackable(ents_.type[row]) & combat::kKicks)) {
        LOG_WARN("Player %s tried to attack an invalid entity", p.name.c_str());
        kick(pi, Text::translatable("multiplayer.disconnect.invalid_entity_attacked"));
        return;
    }
    if (cannot_attack_with(pi, held, 5)) return;
    attack(pi, row, part);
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
    source.type = type != item::kHoldersOwn ? type : smash ? dmg::kMaceSmash : dmg::kPlayerAttack;
    source.cause = source.direct = ents_.slot[pi];
    return source;
}

// MaceItem.canSmashAttack: "attacker.fallDistance > 1.5 && !attacker.isFallFlying()" - it has
// come down a block and a half, and not on its wings.
// (What is no player has no wings that it opens.)
bool Game::can_smash(u32 row) const {
    return movers_[ents_.slot[row]].body.fall_distance > 1.5 && !(row < players_.size() && players_[row].own.glides);
}

// MaceItem.getAttackDamageBonus: what a mace adds for the fall behind it - four a block for the
// first three, two a block up to eight, one a block from there - and what density adds a block.
float Game::mace_bonus(u32 row, const ItemStack& weapon, const item::Hit& who, u32 victim, const DamageSource& source) {
    if (LIKELY(weapon.empty()) || weapon.info().kind != gen::item_kind::kMace || !can_smash(row)) return 0.0f;
    const double fall = movers_[ents_.slot[row]].body.fall_distance;
    return static_cast<float>(hit::smash_damage(fall) +
                              static_cast<double>(Enchants::smash(*this, weapon, who, victim, source, 0.0f)) * fall);
}

// MaceItem.hurtEnemy, of a mace that came down on its victim: its holder stops falling - and
// what is left of the fall hurts only by what lies below here (setIgnoreFallDamageFromCurrentImpulse) -
// the blow is heard, heavier from more than five blocks, and what stands within three and a half
// blocks of the victim is thrown away from it (MaceItem.knockback). Of a mob - a fox that pounces with one in its mouth - too,
// but that no impulse is kept of it: should it fall on, it falls as far as it does.
void Game::mace_hurt_enemy(u32 holder, entity::Handle target) {
    if (!can_smash(holder)) return;
    const double fall = movers_[ents_.slot[holder]].body.fall_distance;
    const double x = ents_.x[holder], y = ents_.y[holder], z = ents_.z[holder];
    ents_.vy[holder] = 0.009999999776482582;  // "getDeltaMovement().with(Direction.Axis.Y, 0.01f)"
    if (holder < players_.size()) {
        const Player& p = players_[holder];
        // calculateImpactPosition: where an impulse it is still under began, if that is not above it.
        if (p.impulse && p.impulse_y <= y)
            begin_impulse(holder, p.impulse_x, p.impulse_y, p.impulse_z);
        else
            begin_impulse(holder, x, y, z);
        send(holder, cb::SetEntityMotion{ents_.net_id(holder), ents_.vx[holder], ents_.vy[holder], ents_.vz[holder]});
    }
    const u32 row = ents_.resolve(target);
    const bool grounded = row != kNone && (ents_.flags[row] & flag::kOnGround);
    // "if (mob.onGround()) { if (attacker instanceof ServerPlayer player) player.setSpawnExtraParticlesOnFall(true); ... }"
    if (grounded && holder < players_.size()) players_[holder].dusty = true;
    if (holder < players_.size() || !silent(holder))  // "if (!attacker.isSilent())"
        play_sound(!grounded    ? gen::sound::kItemMaceSmashAir
                   : fall > 5.0 ? gen::sound::kItemMaceSmashGroundHeavy
                                : gen::sound::kItemMaceSmashGround,
                   sound_source(holder), x, y, z, 1.0f, 1.0f);  // (attacker.getSoundSource())
    if (row == kNone) return;
    // "level.levelEvent(2013, entity.getOnPos(), 750)": LevelEvent.PARTICLES_SMASH_ATTACK, from the block under the victim.
    const double tx = ents_.x[row], ty = ents_.y[row], tz = ents_.z[row];
    level_event(2013, {floor_int(tx), floor_int(ty - 1.0E-5), floor_int(tz)}, 750);
    world::Aabb box = box_of(row);  // "entity.getBoundingBox().inflate(3.5)"
    for (u32 a = 0; a < 3; ++a) box.min[a] -= 3.5, box.max[a] += 3.5;
    std::vector<entity::Handle> near;
    living_in(box, near);
    const entity::Handle self = ents_.handle(holder);
    for (const entity::Handle h : near) {
        if (h == self || h == target) continue;
        const u32 n = ents_.resolve(h);
        if (n == kNone) continue;
        // knockbackPredicate: no marker, nobody who flies as a creative player - and nobody who is its holder's ally ("!attacker.
        // isAlliedTo(nearby)": its own wolf, an allay that likes it), or the animal of whom it came down on ("animal.isTame() &&
        // animal.isOwnedBy(<the victim>)").
        if (UNLIKELY(allied(holder, n)) || (UNLIKELY(is_tame(n)) && owned_by(n, row))) continue;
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
// the water, not blind (isMobilityRestricted), on its own feet and not sprinting - and what it hits lives.
bool Game::can_crit(u32 pi, u32 row) const {
    const phys::Body& body = movers_[ents_.slot[pi]].body;
    if (UNLIKELY(ents_.effects.has(ents_.slot[pi], gen::effect::kBlindness))) return false;
    if (!(body.fall_distance > 0.0) || (ents_.flags[pi] & flag::kOnGround)) return false;
    if (on_climbable(pi)) return false;
    if (body.in_water || is_passenger(pi)) return false;
    if (!living(row)) return false;
    return !((ents_.shared_flags[pi] >> entity::shared_flag::kSprinting) & 1);
}

// Player.attack(entity). `part`: which of a dragon's parts that is (EnderDragonPart) - which is no LivingEntity: no hit of it
// is a critical one, no hearts fly off it, what throws the hit back throws the part, which moves nobody, and a sword sweeps what
// is about the part. What the weapon does for having hit, it does to the dragon (itemAttackInteraction: parentMob).
void Game::attack(u32 pi, u32 row, u32 part) {
    Player& p = players_[pi];
    const u32 type = ents_.type[row];
    // cannotAttack: "!entity.isAttackable() || entity.skipAttackInteraction(this)" - the second is
    // an armor stand's where the player may not interact, and that of what hangs, which is taken down by it.
    if (attackable(type) & combat::kNotAttackable) return;
    if (UNLIKELY(out_of_hand(row))) return;
    if (UNLIKELY(hangs(row)) && hung_struck(pi, row)) return;
    // (BlockAttachedEntity.skipAttackInteraction: "hurtOrSimulate(damageSources().playerAttack(player), 0.0f)", and that is all.)
    if (UNLIKELY(type == entity_type::kLeashKnot) && hurt_knot(row, attack_source(pi, weapon_item(pi)))) return;
    // "isAutoSpinAttack() ? autoSpinAttackDmg : (float) getAttributeValue(Attributes.ATTACK_DAMAGE)"
    const bool spins = UNLIKELY(spinning(pi));
    float base = spins ? p.spin.damage : static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kAttackDamage));
    const ItemStack weapon = weapon_item(pi);  // getWeaponItem
    const DamageSource source = attack_source(pi, weapon);
    const float scale = attack_strength(pi, 0.5f);
    const item::Hit who{type, entity_type::kPlayer, entity_type::kPlayer};
    // "attackStrengthScale * (getEnchantedDamage(entity, baseDamage, damageSource) - baseDamage)"
    const float magic = scale * (Enchants::damage(*this, weapon, who, row, source, base) - base);
    base = base * hit::damage_scale(scale);
    p.attack_reset = p.ticks;  // onAttack: resetOnlyAttackStrengthTicker
    if (UNLIKELY(deflect_projectile(pi, row))) return;
    const double x = ents_.x[pi], y = ents_.y[pi], z = ents_.z[pi];
    if (base > 0.0f || magic > 0.0f) {
        const bool full = scale > 0.9f;
        bool knock = false;
        if (((ents_.shared_flags[pi] >> entity::shared_flag::kSprinting) & 1) && full) {
            play_sound(gen::sound::kEntityPlayerAttackKnockback, x, y, z);
            knock = true;
        }
        base = base + mace_bonus(pi, weapon, who, row, source);  // Item.getAttackDamageBonus: a mace's alone
        const bool whole = LIKELY(part == kNone);                // (else: a part of a dragon)
        const bool crit = full && whole && can_crit(pi, row);
        if (crit) base = base * 1.5f;
        const float total = base + magic;
        // isSweepAttack: a rested arm, on the ground, no faster than a walk, with a sword.
        bool sweep = false;
        if (full && !crit && !knock && (ents_.flags[pi] & flag::kOnGround)) {
            const std::array<double, 3> known = known_movement(pi);
            const double speed2 = known[0] * known[0] + known[2] * known[2];  // horizontalDistanceSqr()
            // "(double) getSpeed() * 2.5": LivingEntity.speed, which Player.aiStep sets to its movement_speed
            const double most =
                static_cast<double>(static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kMovementSpeed))) * 2.5;
            // (isSweepAttack asks what is in the main hand: "getItemInHand(InteractionHand.MAIN_HAND).is(ItemTags.SWORDS)")
            sweep = speed2 < most * most && item::is_sword(p.menu.inv.selected_item());
        }
        const bool was_living = living(row);
        const float old_health = was_living ? health(row) : 0.0f;
        const double old[3] = {ents_.vx[row], ents_.vy[row], ents_.vz[row]};
        const world::Aabb box = whole ? box_of(row) : dragon_part_box(row, part);
        const double middle[3] = {ents_.x[row], ents_.y[row] + (box.max[1] - box.min[1]) * 0.5, ents_.z[row]};
        const i32 target_id = ents_.net_id(row) + (whole ? 0 : static_cast<i32>(part) + 1);
        const entity::Handle target = ents_.handle(row);
        // (Rows may move by it: the target is its handle from here on.)
        const bool was_hurt = hurt_part(row, part, source, total);
        if (was_hurt) {
            // "getKnockback(entity, damageSource) + (knockbackAttack ? 0.5f : 0.0f)"
            const u32 struck = ents_.resolve(target);
            const float base_back = static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kAttackKnockback));
            const float back = Enchants::knockback(*this, weapon, who, struck, source, base_back) / 2.0f;
            extra_knockback(pi, whole ? ents_.resolve(target) : kNone, back + (knock ? 0.5f : 0.0f), old, {&source, total, true});
            // (The dragon itself is among those about its part - "nearby == entity" is asked of the part.)
            if (sweep) sweep_attack(pi, whole ? target : 0, box, base, source, scale);
            attack_effects(pi, target_id, crit, sweep, full, false, magic);
            hurt_somebody(pi, whole ? ents_.resolve(target) : kNone);  // "setLastHurtMob(entity)"
            if (LIKELY(!spins))
                item_attack_interaction(pi, target, was_living, source, true, equip::kMainhand, part);
            else
                spin_interaction(pi, target, was_living, source, part);
            if (was_living && whole) damage_stats_and_hearts(pi, target, type, old_health, middle);
            cause_exhaustion(pi, 0.1f);
        } else {
            play_sound(gen::sound::kEntityPlayerAttackNodamage, x, y, z);
        }
    }
    post_piercing_attack(pi);  // (of any hit, not a stab's alone: Player.attack ends with it)
}

// Player.damageStatsAndHearts: what it took, counted - and seen as hearts that fly off, if it was more than a heart. (`type`:
// what it was. Whoever is gone by now has no health left - but an armor stand that broke, which breaks with all it had.)
void Game::damage_stats_and_hearts(u32 pi, entity::Handle target, u32 type, float old_health, const double (&middle)[3]) {
    const u32 now = ents_.resolve(target);
    const float left = LIKELY(now != kNone) ? health(now) : type == entity_type::kArmorStand ? old_health : 0.0f;
    const float dealt = old_health - left;
    award_stat(pi, stat::gen::kDamageDealt, tenths(dealt));
    if (dealt > 2.0f)
        send_particles(gen::particle::kDamageIndicator, middle[0], middle[1], middle[2],
                       static_cast<i32>(static_cast<double>(dealt) * 0.5), 0.1, 0.0, 0.1, 0.2);
}

// Player.causeExtraKnockback: what is hit is thrown the way its attacker looks - what lives by
// LivingEntity.knockback, anything else by a push - and the attacker stops sprinting. A player
// that was hit is told its velocity at once, and has what it had before again: its client goes by it, its body here does not.
void Game::extra_knockback(u32 pi, u32 row, float amount, const double old[3], const Thrown& by) {
    if (amount > 0.0f) {
        const double yaw = radians(ents_.yaw[pi]);
        if (row != kNone) {
            if (living(row))
                knockback(row, static_cast<double>(amount), static_cast<double>(phys::mth_sin(yaw)),
                          static_cast<double>(-phys::mth_cos(yaw)), by);
            else
                push(row, static_cast<double>(-phys::mth_sin(yaw) * amount), 0.1,
                     static_cast<double>(phys::mth_cos(yaw) * amount));
        }
        ents_.vx[pi] = ents_.vx[pi] * 0.6, ents_.vz[pi] = ents_.vz[pi] * 0.6;  // "getDeltaMovement().multiply(0.6, 1.0, 0.6)"
        set_sprinting(pi, false);
    }
    // "entity.getControllingPassengerOrSelf() instanceof ServerPlayer serverPlayer && entity.syncVelocity": the player it is, or
    // who steers it.
    const u32 told = row == kNone || row < players_.size() ? row : driver_of(row);
    if (told != kNone && (ents_.flags[row] & flag::kSyncVelocity)) {
        send(told, cb::SetEntityMotion{ents_.net_id(row), ents_.vx[row], ents_.vy[row], ents_.vz[row]});
        ents_.flags[row] &= static_cast<u16>(~flag::kSyncVelocity);
        ents_.vx[row] = old[0], ents_.vy[row] = old[1], ents_.vz[row] = old[2];
    }
}

// Who may touch `area`, by the cells they are in: what lives and moves, players among them (push_grid_), and what stays where it
// was put because nothing here moves it (still_grid_: a mannequin - and what does not live, a crystal). Slots, which stay where
// rows move, into push_scratch_; whether the box of one touches is for the caller to see.
void Game::gather_near(const world::Aabb& area) {
    push_scratch_.clear();
    const auto in = [&](const PushGrid& grid, float half_width) {
        const double reach = static_cast<double>(half_width);
        grid.for_each(push_cell_of(area.min[0] - reach), push_cell_of(area.min[2] - reach), push_cell_of(area.max[0] + reach),
                      push_cell_of(area.max[2] + reach), [&](u32 slot) { push_scratch_.push_back(slot); });
    };
    in(push_grid_, push_half_width_);
    if (still_grid_.size() != 0) in(still_grid_, still_half_width_);
}

// Level.getEntitiesOfClass(LivingEntity.class, box): what lives and touches the box, but for
// spectators (EntitySelector.NO_SPECTATORS) - as handles, since what is done to one may move the
// rows. In the order of the grids' cells, where vanilla has that of its entity sections.
void Game::living_in(const world::Aabb& box, std::vector<entity::Handle>& found) {
    found.clear();
    gather_near(box);
    const u32 np = static_cast<u32>(players_.size());
    for (const u32 slot : push_scratch_) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone || !living(row)) continue;
        if (row < np && (players_[row].spectator() || players_[row].dead)) continue;
        if (out_of_sections(row, box)) continue;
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
        if (UNLIKELY(allied(pi, row))) continue;  // "!isAlliedTo(nearby)": its own wolf, an allay that likes it
        const double dx = ents_.x[row] - x, dy = ents_.y[row] - y, dz = ents_.z[row] - z;
        if (dx * dx + dy * dy + dz * dz >= 9.0) continue;  // "distanceToSqr(nearby) < 9.0"
        const ItemStack weapon = weapon_item(pi);
        const item::Hit who{ents_.type[row], entity_type::kPlayer, entity_type::kPlayer};
        const float damage = Enchants::damage(*this, weapon, who, row, source, sweep_damage) * scale;
        if (!hurt(row, source, damage)) continue;
        if ((row = ents_.resolve(h)) != kNone)
            knockback(row, kDefaultKnockback, static_cast<double>(phys::mth_sin(yaw)), static_cast<double>(-phys::mth_cos(yaw)),
                      {&source, damage});
        // EnchantmentHelper.doPostAttackEffects(level, nearby, source): with the attacker's weapon
        post_attack_effects(h, source, &weapon_item(pi), weapon_place(pi));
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
void Game::item_attack_interaction(u32 pi, entity::Handle target, bool target_lives, const DamageSource& source, bool apply,
                                   u32 slot, u32 part) {
    // (`slot`: where the stack that hit is - the main hand, or the off hand that holds a spear out.)
    bool item_hurt = false;
    if (target_lives) {
        // ItemStack.hurtEnemy: "getItem().hurtEnemy(...); return has(WEAPON)"
        const ItemStack& with = equipment(pi, slot);
        if (!with.empty() && with.info().kind == gen::item_kind::kMace) mace_hurt_enemy(pi, target);
        item_hurt = item::weapon_of(equipment(pi, slot)).is;
        if (item_hurt) award_stat(pi, stat::used(equipment(pi, slot).item()));
    }
    // (Of a hit on a part of a dragon they are done to the part: that is set alight, or slowed, and shows nothing of it.)
    if (apply) post_attack_effects(target, source, &equipment(pi, slot), slot, part);
    const ItemStack& held = equipment(pi, slot);
    if (!held.empty() && target_lives && item_hurt) {
        // ItemStack.postHurtEnemy: "getItem().postHurtEnemy(...); hurtAndBreak(weapon.itemDamagePerAttack(), attacker, MAINHAND)"
        // - MaceItem's: after a smash its holder has not fallen.
        if (held.info().kind == gen::item_kind::kMace && can_smash(pi)) Tracks::reset_fall_distance(*this, pi);
        if (const item::Weapon w = item::weapon_of(held); w.is) wear(pi, slot, w.wear_per_attack);
    }
}

// ...and what the trident does that took the player into it (riptide), whichever hand that is in by now: its enchantments'
// effects, and a use of it.
u32 Game::weapon_place(u32 pi) const { return UNLIKELY(spinning(pi)) ? Enchants::kSpun : u32{equip::kMainhand}; }
void Game::spin_interaction(u32 pi, entity::Handle target, bool target_lives, const DamageSource& source, u32 part) {
    if (target_lives && item::weapon_of(weapon_item(pi)).is)  // ItemStack.hurtEnemy
        award_stat(pi, stat::used(weapon_item(pi).item()));
    post_attack_effects(target, source, &weapon_item(pi), weapon_place(pi), part);
    if (!target_lives) return;
    if (const item::Weapon w = item::weapon_of(weapon_item(pi)); w.is) wear_weapon_item(pi, w.wear_per_attack);
}

// EnchantmentHelper.doPostAttackEffectsWithItemSource(level, victim, source, weapon): the
// enchantments' POST_ATTACK effects - those of what the victim holds and wears first (thorns),
// then those of the weapon in its dealer's main hand (fire aspect).
void Game::post_attack_effects(entity::Handle victim, const DamageSource& source, const ItemStack* weapon, u32 place, u32 part) {
    if (beside(combat::kDoesPostAttack)) return Enchants::after_hit(*this, victim, part, source, weapon, place);
    // (Of what the jar's do to a part of a dragon nobody sees anything: it is set alight, or slowed.)
    if (UNLIKELY(part != kNone)) victim = 0;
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
    // ("source.getEntity() instanceof LivingEntity": of one who has shot and is gone nothing on the bow does anything.)
    const u32 dealer = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (weapon && dealer != kNone && LIKELY(!weapon->empty()) && UNLIKELY(weapon->enchanted()) && living(dealer)) {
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
        // ApplyMobEffect (bane of arthropods' slowness): one of its effects, drawn - "toApply.getRandomElement(
        // random)", a draw where there is but one - for a time and of a strength drawn between two
        // values each: "Math.round(Mth.randomBetween(random, min, max) * 20.0f)" ticks, and an
        // amplifier of "Math.max(0, Math.round(Mth.randomBetween(random, min, max)))".
        for (u32 i = 0; i < combat::kApplyEffectsCount; ++i) {
            const combat::ApplyEffect& e = combat::kApplyEffects[i];
            if (e.enchanted != combat::kTargetAttacker || !direct || !item::enchantment_for_slot(e.enchantment, equip::kMainhand))
                continue;
            const i32 level = static_cast<i32>(stack.enchantment_level(e.enchantment));
            if (!level) continue;
            if (e.who != combat::kAnybody) {  // (the requirement: the entity of that role is of such a type)
                const u32 asked = e.who == combat::kVictim ? ents_.resolve(victim)
                                  : e.who == combat::kDirect
                                      ? (source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct))
                                      : ents_.by_slot(source.cause);
                if (asked == kNone || !((combat::kTypeSets[e.types][ents_.type[asked] >> 6] >> (ents_.type[asked] & 63)) & 1))
                    continue;
            }
            const u32 row = e.affected == combat::kTargetVictim ? ents_.resolve(victim) : ents_.by_slot(source.cause);
            if (row == kNone || !living(row)) continue;
            const u32 given = e.effects[random_int(e.effect_count)];
            const auto between = [&](const combat::Level& least, const combat::Level& most) {  // Mth.randomBetween
                const float lo = item::level_value(least, level), hi = item::level_value(most, level);
                return random_float() * (hi - lo) + lo;
            };
            const auto round = [](float v) { return static_cast<i32>(std::floor(v + 0.5f)); };  // Math.round(float)
            const float seconds = between(e.min_duration, e.max_duration);
            const i32 ticks = round(seconds * 20.0f);
            const i32 amplifier = std::max(0, round(between(e.min_amplifier, e.max_amplifier)));
            // "new MobEffectInstance(effect, duration, amplifier)": clamped to what an instance holds.
            add_effect(row, {ticks, static_cast<u8>(given), static_cast<u8>(std::min(amplifier, 255))});
        }
        // (SummonEntityEffect of lightning, channeling's, asks for a trident that was thrown: Game::trident_hit_entity runs it,
        // which knows where whom it hit was if that is gone by now.)
        // ExplodeEffect (wind burst): for a dealer that has come down so far and neither flies nor glides
        // (EntityFlagsPredicate.isFlying is both), a burst of wind where the affected stands - it hurts nothing
        // and breaks nothing, and throws what is about, the dealer first of all, by the enchantment's level.
        for (u32 i = 0; i < combat::kExplodesCount; ++i) {
            const combat::Explode& e = combat::kExplodes[i];
            if (e.enchanted != combat::kTargetAttacker || !item::enchantment_for_slot(e.enchantment, equip::kMainhand)) continue;
            const u32 level = stack.enchantment_level(e.enchantment);
            if (!level) continue;
            // (the requirement asks the direct attacker: of a blow by hand, the dealer)
            const u32 by = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
            if (by == kNone || !living(by)) continue;
            if (by < players_.size() && (players_[by].flying || players_[by].own.glides)) continue;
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

// ---------------------------------------------------------------------------- the spear

// Entity.calculateViewVector(xRot, yRot): the way something with this pitch and `yaw` looks.
void Game::look_of(u32 pi, float yaw, double view[3]) const {
    const float real_x = ents_.pitch[pi] * 0.017453292f, real_y = -yaw * 0.017453292f;
    const float y_cos = phys::mth_cos(static_cast<double>(real_y)), y_sin = phys::mth_sin(static_cast<double>(real_y));
    const float x_cos = phys::mth_cos(static_cast<double>(real_x)), x_sin = phys::mth_sin(static_cast<double>(real_x));
    view[0] = static_cast<double>(y_sin * x_cos), view[1] = static_cast<double>(-x_sin),
    view[2] = static_cast<double>(y_cos * x_cos);
}

// ProjectileUtil.getHitEntitiesAlong(attacker, range, PiercingWeapon::canHitEntity, COLLIDER): what
// a spear reaches - everything its way passes through, or passes within the weapon's margin of
// with nothing between, from the least of its reach to the most, which is further by how fast its
// holder comes on. A block in the way ends it there; one nearer than the least reach ends it all.
// (AttackRange.effectiveMinRange, effectiveMaxRange: a mob's reach with it is its `mob_factor` of a player's.)
void Game::entities_along(u32 pi, const ItemStack& weapon, std::vector<Touched>& hit) {
    hit.clear();
    const bool player = pi < players_.size();
    float least, most, margin;
    combat::Range own;
    if (const combat::Range* r = item::attack_range_of(weapon, own)) {
        const bool creative = player && players_[pi].mode == GameType::kCreative;
        least = creative ? r->min_creative_reach : r->min_reach;
        most = creative ? r->max_creative_reach : r->max_reach;
        if (!player) least = least * r->mob_factor, most = most * r->mob_factor;
        margin = r->hitbox_margin;
    } else {
        least = 0.0f, most = static_cast<float>(entity_reach(pi)), margin = 0.0f;
    }
    double look[3];
    look_of(pi, ents_.head_yaw[pi], look);  // getHeadLookAngle
    const double eye[3] = {ents_.x[pi], player ? eye_y(pi) : ents_.y[pi] + static_cast<double>(size_of(pi).eyes), ents_.z[pi]};
    const std::array<double, 3> known = known_movement(pi);
    const double coming = std::max(0.0, known[0] * look[0] + known[1] * look[1] + known[2] * look[2]);
    double from[3], to[3];
    for (u32 a = 0; a < 3; ++a) {
        from[a] = eye[a] + look[a] * static_cast<double>(least);
        to[a] = eye[a] + look[a] * (static_cast<double>(most) + coming);
    }
    const auto dist2 = [](const double u[3], const double v[3]) {
        return (u[0] - v[0]) * (u[0] - v[0]) + (u[1] - v[1]) * (u[1] - v[1]) + (u[2] - v[2]) * (u[2] - v[2]);
    };
    if (const world::ClipHit block = world::clip_to_border(world_, eye, to); block.hit) {
        for (u32 a = 0; a < 3; ++a) to[a] = block.at[a];
        if (dist2(eye, to) < dist2(eye, from)) return;
    }
    // "AABB.ofSize(from, margin, margin, margin).expandTowards(to - from).inflate(1.0)"
    world::Aabb area;
    const double half = static_cast<double>(margin) / 2.0;
    for (u32 a = 0; a < 3; ++a) {
        area.min[a] = std::min(from[a], to[a]) - half - 1.0;
        area.max[a] = std::max(from[a], to[a]) + half + 1.0;
    }
    std::vector<entity::Handle>& near = stab_near_;
    living_in(area, near);
    // (What hangs can be hit too, and a lead's knot: it is taken down.)
    if (UNLIKELY(!hung_.empty() || type_count(entity_type::kLeashKnot) != 0))
        for (const u32 slot : push_scratch_)  // (living_in has gathered who is there)
            if (const u32 row = ents_.by_slot(slot); row != kNone && attached(row) && world::intersects(area, box_of(row)))
                near.push_back(ents_.handle(row));
    // (And primed TNT - it is pushed -, what flies and can be hit, and an end crystal; nothing else that is no living
    // thing can.)
    for (const u32 slot : tnt_)
        if (const u32 row = ents_.by_slot(slot); row != kNone && world::intersects(area, box_of(row)))
            near.push_back(ents_.handle(row));
    targets_in(area, [&](u32 row) { near.push_back(ents_.handle(row)); });
    crystals_in(area, crystal_rows_);
    for (const u32 row : crystal_rows_) near.push_back(ents_.handle(row));
    const entity::Handle self = ents_.handle(pi);
    // Whether the way of the spear meets this box.
    const auto meets = [&](const world::Aabb& box) {
        double at[3];
        bool met = from[0] >= box.min[0] && from[0] < box.max[0] && from[1] >= box.min[1] && from[1] < box.max[1] &&
                   from[2] >= box.min[2] && from[2] < box.max[2];  // AABB.contains(from)
        if (!met) met = world::clip_box(box, from, to, at);
        if (!met && margin > 0.0f) {
            // Beside it, within the margin: a hit if nothing stands between there and its middle.
            world::Aabb wide = box;
            for (u32 a = 0; a < 3; ++a) wide.min[a] -= static_cast<double>(margin), wide.max[a] += static_cast<double>(margin);
            double outside[3];
            if (world::clip_box(wide, from, to, outside)) {
                double towards[3];
                for (u32 a = 0; a < 3; ++a) towards[a] = (box.min[a] + box.max[a]) / 2.0;
                if (const world::ClipHit block = world::clip_to_border(world_, outside, towards); block.hit)
                    for (u32 a = 0; a < 3; ++a) towards[a] = block.at[a];
                met = world::clip_box(box, outside, towards, at);
            }
        }
        return met;
    };
    for (const entity::Handle h : near) {
        if (h == self) continue;
        const u32 row = ents_.resolve(h);
        if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon)) continue;  // (isPickable: its parts are, below)
        // PiercingWeapon.canHitEntity: not what nothing hurts, for good or for a while yet (isInvulnerable), not what is dying;
        // no marker (canBeHitByProjectile: isPickable); a player only where the one may hurt the other (canHarmPlayer).
        const entity::Cold* cold = ents_.cold(row);
        if (cold && ((cold->bits & entity::cold::kInvulnerable) || UNLIKELY(safe_for(row) > 0))) {
            const auto proof = hooks_of(ents_.type[row]).spear_proof;  // (isInvulnerableToPiercingWeapon)
            if (LIKELY(proof == nullptr) || proof(*this, row)) continue;
        }
        if (living(row) && dead_or_dying(row)) continue;
        if (ents_.type[row] == entity_type::kArmorStand && cold && (cold->bits & entity::cold::kMarker)) continue;
        if (player && row < players_.size() && !can_harm_player(pi, row)) continue;
        if (UNLIKELY(ents_.mounted(row)) && same_vehicle(row, pi)) continue;  // "!jabber.isPartOfSameEntityGraph(target)"
        if (meets(box_of(row))) hit.push_back({h});
    }
    parts_in(area, [&](u32 row, u32 part) {  // (EnderDragonPart: it lives whatever its dragon does, and nothing guards it)
        if (UNLIKELY(ents_.mounted(row)) && same_vehicle(row, pi)) return;  // (getGraphRoot: its dragon's)
        if (meets(dragon_part_box(row, part))) hit.push_back({ents_.handle(row), part});
    });
}

// Player.stabAttack(slot, target, baseDamage, dealsDamage, dealsKnockback, dismounts): one thing a
// spear touched - by a stab, or held out, which throws it off what it rides if it came on fast enough. A stab is as hard as the
// arm is rested; a spear that is held out is as hard as it came on. True: it did something to it.
bool Game::stab_attack(u32 pi, u32 slot, Touched touched, float base, bool deals_damage, bool deals_knockback, bool dismounts) {
    Player& p = players_[pi];
    const entity::Handle target = touched.who;
    const bool whole = LIKELY(touched.part == kNone);  // (else: a part of a dragon, as in attack())
    u32 row = ents_.resolve(target);
    if (row == kNone || (attackable(ents_.type[row]) & combat::kNotAttackable)) return false;  // cannotAttack
    if (UNLIKELY(out_of_hand(row))) return false;                                              // (skipAttackInteraction)
    if (UNLIKELY(hangs(row)) && hung_struck(pi, row)) return false;                            // (...skipAttackInteraction)
    if (UNLIKELY(ents_.type[row] == entity_type::kLeashKnot) && hurt_knot(row, attack_source(pi, equipment(pi, slot))))
        return false;
    const DamageSource source = attack_source(pi, equipment(pi, slot));
    const item::Hit who{ents_.type[row], entity_type::kPlayer, entity_type::kPlayer};
    // getEnchantedDamage: "EnchantmentHelper.modifyDamage(level, getWeaponItem(), ...)" - of the main hand's, whichever hand hit
    float magic = Enchants::damage(*this, p.menu.inv.selected_item(), who, row, source, base) - base;
    // "if (!isUsingItem() || getUsedItemHand().asEquipmentSlot() != slot)": not what is held out
    if (!(p.use.remaining > 0 && (p.use.hand == 0 ? equip::kMainhand : equip::kOffhand) == slot)) {
        magic = magic * attack_strength(pi, 0.5f);
        base = base * hit::damage_scale(attack_strength(pi, 0.5f));
    }
    // "if (dealsKnockback && deflectProjectile(target)) return true": and it is neither hurt nor thrown.
    if (deals_knockback && UNLIKELY(deflect_projectile(pi, row))) return true;
    const float total = deals_damage ? base + magic : 0.0f;
    const bool was_living = living(row);
    const float old_health = was_living ? health(row) : 0.0f;
    const double old[3] = {ents_.vx[row], ents_.vy[row], ents_.vz[row]};
    const world::Aabb box = box_of(row);
    const double middle[3] = {ents_.x[row], ents_.y[row] + (box.max[1] - box.min[1]) * 0.5, ents_.z[row]};
    const i32 target_id = ents_.net_id(row) + (whole ? 0 : static_cast<i32>(touched.part) + 1);
    const bool was_hurt = deals_damage && hurt_part(row, touched.part, source, total);
    if (deals_knockback) {
        extra_knockback(pi, whole ? ents_.resolve(target) : kNone, 0.4f, old, {&source, total});
        const u32 struck = ents_.resolve(target);
        const float base_back = static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kAttackKnockback));
        const float back =
            Enchants::knockback(*this, players_[pi].menu.inv.selected_item(), who, struck, source, base_back) / 2.0f;
        extra_knockback(pi, whole ? ents_.resolve(target) : kNone, back, old, {&source, total, true});
    }
    bool dismounted = false;
    if (dismounts)
        if (const u32 now = whole ? ents_.resolve(target) : kNone;
            now != kNone && is_passenger(now) && !(gen::riding::kRows[ents_.type[now]].flags & gen::riding::kHeldFast))
            dismounted = true, stop_riding(now);
    if (!was_hurt && !deals_knockback && !dismounted) return false;
    attack_effects(pi, target_id, false, false, deals_damage, true, magic);
    hurt_somebody(pi, whole ? ents_.resolve(target) : kNone);  // "setLastHurtMob(target)"
    item_attack_interaction(pi, target, was_living, source, was_hurt, slot, touched.part);
    if (was_living && whole) damage_stats_and_hearts(pi, target, who.victim, old_health, middle);
    cause_exhaustion(pi, 0.1f);
    return true;
}

// PiercingWeapon.attack(player, MAINHAND): the stab - everything along the look is hit with the
// arm's attack damage, the arm begins to rest, the weapon is heard (by the others: its holder's
// client made the sound), and the others see the arm go.
void Game::piercing_attack(u32 pi) {
    Player& p = players_[pi];
    const ItemStack weapon = p.menu.inv.selected_item();
    item::Piercing stab;
    if (!item::piercing_of(weapon, stab) || cannot_attack_with(pi, weapon, 5)) return;
    const float damage = static_cast<float>(ents_.attrs.value(ents_.slot[pi], attr::kAttackDamage));
    const proto::Swing how = weapon.attack_swing();
    std::vector<Touched>& hits = stab_hits_;  // (kept: a spear held out asks every tick)
    entities_along(pi, weapon, hits);
    bool hit_something = false;
    for (usize i = 0; i < hits.size(); ++i)
        hit_something |= stab_attack(pi, equip::kMainhand, hits[i], damage, true, stab.deals_knockback, stab.dismounts);
    players_[pi].attack_reset = players_[pi].ticks;  // onAttack
    post_piercing_attack(pi);
    const double x = ents_.x[pi], y = ents_.y[pi], z = ents_.z[pi];
    if (hit_something && stab.hit_sound) play_sound(stab.hit_sound, pi, cb::Sound::kSourcePlayers, x, y, z, 1.0f, 1.0f);
    if (stab.sound) play_sound(stab.sound, pi, cb::Sound::kSourcePlayers, x, y, z, 1.0f, 1.0f, pi);
    // ServerPlayer.swingAndResetAttackStrength: "if (swing(hand, animation, false)) resetAttackStrengthTicker()"
    swing_for_use(pi, cb::SwingAnimation::kMainHand, how, false);
}

// KineticWeapon.damageEntities, a tick of a weapon that is held out: after its delay, what stands
// before it is touched - not again within the contact cooldown - by how fast its holder comes at
// it along its look, against how fast the other goes that way: fast enough, and soon enough after
// it was raised, it throws back; faster against the other, it hurts, by the holder's own attack
// damage (the attribute's base: not the weapon's) and a point for each block a second of that
// speed, times the weapon's multiplier. A mob's needs a fifth of the speeds a player's does. `used`: for how many ticks it has
// been held out.
void Game::kinetic_tick(u32 pi, const ItemStack& stack, u32 hand, i32 used) {
    item::Kinetic k;
    if (!item::kinetic_of(stack, k)) return;
    ask_known_speeds();
    if (used < k.delay_ticks) return;
    used -= k.delay_ticks;
    const u32 attacker = ents_.slot[pi];
    const bool player = pi < players_.size();
    double look[3];
    look_of(pi, ents_.yaw[pi], look);  // getLookAngle
    const auto along = [&](const double v[3]) {
        return look[0] * (v[0] * 20.0) + look[1] * (v[1] * 20.0) + look[2] * (v[2] * 20.0);
    };
    const double coming = along(known_speed(pi).data());  // getMotion: "getKnownSpeed().scale(20.0)"
    const float base = static_cast<float>(ents_.attrs.base(ents_.slot[pi], attr::kAttackDamage));
    const u32 slot = hand == 0 ? equip::kMainhand : equip::kOffhand;
    std::vector<Touched>& hits = stab_hits_;
    entities_along(pi, stack, hits);
    // "if (otherEntity instanceof EnderDragonPart part) otherEntity = part.parentMob": a dragon is touched once, and whole.
    for (Touched& t : hits) t.part = kNone;
    // Condition.test: "attackerSpeed >= minSpeed * entityFactor && relativeSpeed >= minRelativeSpeed * entityFactor", which is
    // "livingEntity instanceof Player ? 1.0f : 0.2f".
    const double factor = static_cast<double>(player ? 1.0f : 0.2f);
    const auto passes = [&](const combat::Condition& c, double relative) {
        return c.max_duration_ticks >= 0 && used <= c.max_duration_ticks && coming >= static_cast<double>(c.min_speed) * factor &&
               relative >= static_cast<double>(c.min_relative_speed) * factor;
    };
    bool affected = false;
    for (usize i = 0; i < hits.size(); ++i) {
        const entity::Handle h = hits[i].who;
        // wasRecentlyStabbed / rememberStabbedEntity: by the game's time, which stands while the game does.
        const u32 touched = ents_.resolve(h);
        if (player) {
            Player& p = players_[pi];
            auto known = std::find_if(p.stabbed.begin(), p.stabbed.end(), [&](const Player::Stabbed& s) { return s.whom == h; });
            if (known != p.stabbed.end() && time_ - known->at < static_cast<u64>(k.contact_cooldown_ticks)) continue;
            if (known != p.stabbed.end())
                known->at = time_;
            else
                p.stabbed.push_back({h, time_, touched != kNone && living(touched)});
        } else {
            // (A stab may have made or removed entities. Whoever has died of one's thorns stabs the rest all the same, and
            // remembers nobody: "recentKineticEnemies = null", stopUsingItem.)
            if ((pi = ents_.by_slot(attacker)) == kNone) return;
            ai::Mind* const mind = mind_of(attacker);
            if (mind && mob_uses(pi) && recently_stabbed(*mind, h, static_cast<u64>(k.contact_cooldown_ticks))) continue;
        }
        const u32 row = ents_.resolve(h);
        if (row == kNone) continue;
        const double relative = std::max(0.0, coming - along(known_speed(row).data()));
        const bool dismounts = passes(k.dismount, relative);
        const bool deals_knockback = passes(k.knockback, relative), deals_damage = passes(k.damage, relative);
        if (!dismounts && !deals_knockback && !deals_damage) continue;
        const float damage = base + static_cast<float>(floor_int(relative * static_cast<double>(k.damage_multiplier)));
        affected |= player ? stab_attack(pi, slot, {h}, damage, deals_damage, deals_knockback, dismounts)
                           : mob_stab(pi, slot, h, damage, deals_damage, deals_knockback, dismounts);
    }
    if (!player && (pi = ents_.by_slot(attacker)) == kNone) return;
    if (!affected) return;
    entity_event(pi, 2);  // EntityEvent.KINETIC_HIT: its client and the others' sound the hit
    // "SPEAR_MOBS_TRIGGER.trigger(player, livingEntity.stabbedEntities(e -> e instanceof LivingEntity))": all that lived of what
    // it has touched since it was held out, dead by now or not.
    if (player && Criteria::heard(*this, pi, trigger::kSpearMobs)) {
        const std::vector<Player::Stabbed>& all = players_[pi].stabbed;
        const auto lived = std::count_if(all.begin(), all.end(), [](const Player::Stabbed& s) { return s.lives; });
        Criteria::spear_mobs(*this, pi, static_cast<i32>(lived));
    }
}

// EnchantmentHelper.doPostPiercingAttackEffects (LivingEntity.postPiercingAttack: behind every hit of a player's and of a mob's,
// whether or not it hurt): the enchantments of the main hand's stack that act after its holder struck - lunge, in the jar's data:
// for one that is on its feet - no rider -, out of the water and, a player, fed (or creative), the stack wears, the holder tires
// and is thrown the way it looks, along the ground.
void Game::post_piercing_attack(u32 row) {
    if (beside(combat::kDoesPostPiercingAttack)) return Enchants::after_stab(*this, row);
    if (LIKELY(!weapon_of(row).enchanted()) || is_passenger(row)) return;
    const ItemStack weapon = weapon_of(row);  // "user.getWeaponItem()"
    const bool player = row < players_.size();
    for (u32 i = 0; i < combat::kLungesCount; ++i) {
        const combat::Lunge& e = combat::kLunges[i];
        if (!item::enchantment_for_slot(e.enchantment, equip::kMainhand)) continue;
        const i32 level = static_cast<i32>(weapon.enchantment_level(e.enchantment));
        if (!level) continue;
        if ((player && players_[row].own.glides) || movers_[ents_.slot[row]].body.in_water) continue;
        if (player && players_[row].mode != GameType::kCreative && players_[row].food.level < e.min_food) continue;
        wear(row, equip::kMainhand, static_cast<i32>(item::level_value(e.wear, level)));      // ChangeItemDamage
        if (player) cause_exhaustion(row, item::level_value(e.exhaustion, level));            // ApplyExhaustion
        throw_as_it_looks(row, e.direction, e.scale, item::level_value(e.magnitude, level));  // ApplyEntityImpulse
        // PlaySoundEffect: the sound of its level, where it stands, to everyone.
        if (!silent(row))
            play_sound(e.sounds[std::clamp(level - 1, 0, 2)], sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row],
                       e.volume, e.pitch);
    }
}

// ApplyEntityImpulse.apply: `direction` as the entity looks (Entity.calculateViewQuaternion: about its yaw, then its pitch), each
// axis scaled, times the magnitude - added to what it moves by, told at once to who is a player, and for ten ticks what it does
// is forgiven (applyPostImpulseGraceTime).
void Game::throw_as_it_looks(u32 row, const double (&direction)[3], const double (&scale)[3], float magnitude) {
    const double yaw = static_cast<double>(-ents_.yaw[row] * 0.017453292f),
                 pitch = static_cast<double>(ents_.pitch[row] * 0.017453292f);
    const double sy = std::sin(yaw), cy = std::cos(yaw), sx = std::sin(pitch), cx = std::cos(pitch);
    // rotationY(yaw) * rotationX(pitch), applied to the direction
    const double ry = direction[1] * cx - direction[2] * sx, rz = direction[1] * sx + direction[2] * cx;
    const double turned[3] = {direction[0] * cy + rz * sy, ry, -direction[0] * sy + rz * cy};
    double thrown[3];
    for (u32 a = 0; a < 3; ++a) thrown[a] = turned[a] * scale[a] * static_cast<double>(magnitude);
    if (!std::isfinite(thrown[0]) || !std::isfinite(thrown[1]) || !std::isfinite(thrown[2])) return;  // "momentum.isFinite()"
    if (!stays_put(row)) {
        // (As fast as this says, in vanilla. What goes a million blocks in a tick asks each of them whether it is in the way: so
        // nobody is thrown by more than kMostThrown a tick. The jar's lunge gets there at its 218th level.)
        ents_.vx[row] = std::clamp(ents_.vx[row] + thrown[0], -kMostThrown, kMostThrown);
        ents_.vy[row] = std::clamp(ents_.vy[row] + thrown[1], -kMostThrown, kMostThrown);
        ents_.vz[row] = std::clamp(ents_.vz[row] + thrown[2], -kMostThrown, kMostThrown);
    }
    if (row >= players_.size()) {
        wake(ents_.slot[row]);
        ents_.flags[row] |= flag::kSyncVelocity;
        return;
    }
    send(row, cb::SetEntityMotion{ents_.net_id(row), ents_.vx[row], ents_.vy[row], ents_.vz[row]});
    ents_.flags[row] &= static_cast<u16>(~flag::kSyncVelocity);  // "entity.syncVelocity = false": it has been told
    players_[row].impulse_grace = std::max<u8>(players_[row].impulse_grace, 10);
}

}  // namespace server
