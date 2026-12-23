// SPDX-License-Identifier: GPL-3.0-or-later
// Wind charges - a player's, a dispenser's and a breeze's -, a ghast's fireball, and how a blow throws those back
// (#redirectable_projectile). Ports of (26.3):
//   WindChargeItem (use, asProjectile, createDispenseConfig), AbstractWindCharge (tick, onHitEntity, onHitBlock, onHit, its
//   calculator), WindCharge (tick, deflect, explode), BreezeWindCharge.explode, Player.deflectProjectile,
//   Projectile.onRedirectProjectile (and ShulkerBullet's), ProjectileDeflection.AIM_DEFLECT and MOMENTUM_DEFLECT,
//   AbstractHurtingProjectile.onDeflection of what was hit back; LargeFireball (onHitEntity, onHit)
//
// A charge is a Shot (server/entities/projectiles.cpp): add_shot makes it, tick_shot hands it its tick, what it hits comes back
// here. It flies as every AbstractHurtingProjectile does (Game::tick_fireball, phys::hurting_*) - in the body of
// phys::kWindCharge, which nothing slows and nothing pulls down -, and has no power of its own while it is as it was thrown:
// what a tag makes one of has a fireball's (AbstractHurtingProjectile.readAdditionalSaveData: 0.1, where the tag says nothing
// of it), and so has one that was hit back. Both are vanilla's.
//
// What it does to what is about it is a Blast that hurts nothing and breaks nothing (Game::explode,
// server/entities/explosion.cpp): it throws, and what opens, is pressed, rings or burns with a small flame answers it
// (Game::explosion_hit). Whom a player's charge throws falls from there as from nowhere: Player::impulse, which
// Game::cause_fall_damage asks.
//
// What is NOT here:
//   * the ghast, which shoots none: it has no mind yet (one is summoned, or was hit back by somebody);
//   * the bees that a burst at their hive angers (BeehiveBlock.onExplosionHit): a bee has no mind yet;
//   * whom its thrower hit last (onHitEntity: "owner.setLastHurtMob(entity)", which OwnerHurtTargetGoal and a fox ask of an
//     owner): nothing here keeps it, of any hit;
//   * the look of an owner who is in another dimension: vanilla finds that one in any level, and what its arrow hits goes the
//     way it looks there; here a game reads its own alone, and the charge goes on as it went - and is that one's all the same
//     (shot_redirects);
//   * the statistic of a charge thrown, and what a client makes of a charge by itself;
//   * two game rules are as they are made: mob_griefing, by which a breeze's burst leaves the blocks alone
//     (ServerExplosion.canTriggerBlocks) and a fireball breaks and burns none, and mob_explosion_drop_decay, which lets one in
//     `radius` of a block's drops be - and drops do not decay by any blast here (nor by a creeper's:
//     server/mobs/mob_monsters.cpp).
#include <cmath>

#include "item/food.hpp"
#include "phys/physics.hpp"
#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace dmg = proto::gen::damage;
namespace flag = entity::flag;

namespace {

constexpr float kThrowPower = 1.5f;                           // WindChargeItem.PROJECTILE_SHOOT_POWER
constexpr i32 kAboveTheWorld = 30;                            // AbstractWindCharge.tick: "level().getMaxY() + 30"
constexpr float kRadius = 1.2f, kBreezeRadius = 3.0f;         // WindCharge.RADIUS, BreezeWindCharge.RADIUS
constexpr float kKnockback = 1.22f, kBreezeKnockback = 1.0f;  // SimpleExplosionDamageCalculator.knockbackMultiplier; none: 1
constexpr double kOffTheBlock = 0.25;                         // AbstractWindCharge.JUMP_SCALE

}  // namespace

// ---------------------------------------------------------------------------- thrown

// WindCharge's constructors for what is thrown, BreezeWindCharge's (`type`), and Projectile.spawnProjectile: one that is
// `owner`'s (a row; kNone: nobody's), that moves and is turned as `m` and `rot` say and speeds up by nothing
// ("this.accelerationPower = 0.0"). `stack`: what it was thrown out of (applyOnProjectileSpawned: with flame in it, it burns).
// Returns its slot.
u32 Game::make_wind_charge(const phys::Motion& m, const float rot[2], const ItemStack& stack, u32 owner, u32 type) {
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_shot(type, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1], ItemStack{}, owner);
    const u32 row = ents_.by_slot(slot);
    ents_.make_cold(row).power = 0.0;
    ents_.flags[row] |= flag::kNeedsSync;  // Projectile.shoot: "needsSync = true"
    spawned_of(slot, stack);
    return slot;
}

// WindChargeItem.use: from its thrower's eyes, the way that one looks, at a block and a half a tick - and heard behind it, by
// everybody about; one less in the hand, and half a second before the next (its use_cooldown).
Game::Used Game::use_wind_charge(u32 pi, const ItemStack& held, u32 hand) {
    if (UNLIKELY(ents_.full())) return Used::kFail;
    // "new WindCharge(player, level, player.position().x(), player.getEyePosition().y(), player.position().z())"
    phys::Motion m{{ents_.x[pi], eye_y(pi), ents_.z[pi]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot_from_rotation(m, rot, ents_.pitch[pi], ents_.yaw[pi], 0.0f, kThrowPower, 1.0f, drawn, known_movement(pi).data(),
                              (ents_.flags[pi] & flag::kOnGround) != 0);
    make_wind_charge(m, rot, held, pi);
    play_sound(gen::sound::kEntityWindChargeThrow, cb::Sound::kSourceNeutral, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0.5f,
               0.4f / (random_float() * 0.4f + 0.8f));
    const u32 item = held.item();
    consume(pi, hand);
    if (const u32 ticks = item::use_cooldown(item)) add_cooldown(pi, item, ticks);
    return Used::kSuccess;
}

// Projectile.spawnProjectileUsingShoot of a wind charge (Game::shoot_stack: a dispenser's, or one that hung over a trial's
// players, both nobody's; a breeze's own: Shoot.tick, server/mobs/mob_breeze.cpp): made at `at`, and shot along `way`.
// (asProjectile draws a way for it first, which Projectile.shoot then writes over: here that one is not drawn.) Its slot.
u32 Game::shoot_wind_charge(const double at[3], const double way[3], const ItemStack& stack, float power, float uncertainty,
                            u32 type, u32 owner) {
    phys::Motion m{{at[0], at[1], at[2]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot(m, rot, way[0], way[1], way[2], power, uncertainty, drawn);
    return make_wind_charge(m, rot, stack, owner, type);
}

// ---------------------------------------------------------------------------- the tick, and what it hits

// AbstractWindCharge.tick: more than thirty blocks over the top of the world it bursts where it is, whatever is there; else
// AbstractHurtingProjectile's. And WindCharge.tick: a tick less in which nothing turns it back.
void Game::tick_wind_charge(u32 slot, u32 row) {
    if (UNLIKELY(floor_int(ents_.y[row]) > world_.max_y() + kAboveTheWorld)) {
        wind_bursts(slot, ents_.x[row], ents_.y[row], ents_.z[row]);
        if (is_shot(slot)) remove_shot(slot);
        return;
    }
    tick_fireball(slot, row);
    if (is_shot(slot) && shots_[slot].no_deflect > 0) --shots_[slot].no_deflect;
}

// AbstractWindCharge.onHitEntity: whom it hits is hurt by a point, by whoever threw it if that one lives, and it bursts where it
// is; onHitBlock: the block is told, and it bursts a quarter of a block off the face it came to. Then (onHit) it is gone.
void Game::wind_charge_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block) {
    if (block) {
        shot_hits_block(slot, *block, world_.block(block->x, block->y, block->z));  // Projectile.onHitBlock
        if (!is_shot(slot)) return;
        // "hitResult.getLocation().add(Vec3.atLowerCornerOf(direction.getUnitVec3i()).multiply(0.25, 0.25, 0.25))"
        wind_bursts(slot, at[0] + static_cast<double>(world::kStepX[block->face]) * kOffTheBlock,
                    at[1] + static_cast<double>(world::kStepY[block->face]) * kOffTheBlock,
                    at[2] + static_cast<double>(world::kStepZ[block->face]) * kOffTheBlock);
    } else {
        // DamageSources.windCharge(this, owner), "getOwner() instanceof LivingEntity"
        const u32 owner = shot_owner(slot);
        entity::DamageSource source;
        source.type = dmg::kWindCharge;
        source.direct = slot;
        source.cause = owner == kNone || !living(owner) ? entity::kNoEntity : ents_.slot[owner];
        if (const u32 hit = ents_.resolve(victim); hit != kNone) {
            const u32 part = shots_[slot].met_part;
            if (source.cause != entity::kNoEntity)
                hurt_somebody(owner, part == kNone ? hit : kNone);  // "owner.setLastHurtMob(entity)"
            // "if (entity.hurtServer(level, source, 1.0f) && entity instanceof LivingEntity mob) doPostAttackEffects(level, mob,
            // source)" (a part of a dragon is none)
            if (hurt_part(hit, part, source, 1.0f) && LIKELY(part == kNone)) post_attack_effects(victim, source, nullptr);
        }
        if (!is_shot(slot)) return;
        const u32 row = ents_.by_slot(slot);  // (the hit may have moved the rows)
        wind_bursts(slot, ents_.x[row], ents_.y[row], ents_.z[row]);
    }
    if (is_shot(slot)) remove_shot(slot);
}

// ---------------------------------------------------------------------------- the burst

// "new SimpleExplosionDamageCalculator(true, false, knockbackMultiplier, #blocks_wind_charge_explosions)", with
// ExplosionInteraction.TRIGGER, GUST_EMITTER_SMALL and GUST_EMITTER_LARGE, no particles of its blocks, and `sound`: what
// WindCharge, BreezeWindCharge and WindChargedMobEffect burst as. (A mace's wind burst has its numbers from its enchantment.)
Game::Blast Game::wind_blast(float knockback, u32 sound) {
    return {knockback, false, false, true, false, gen::particle::kGustEmitterSmall, gen::particle::kGustEmitterLarge, sound};
}

// WindCharge.explode, BreezeWindCharge.explode: "level().explode(this, null, calculator, x, y, z, radius, false, TRIGGER, ...)".
// It has the charge for its source, which is therefore still there.
void Game::wind_bursts(u32 slot, double x, double y, double z) {
    const bool breeze = shots_[slot].kind == kShotBreezeWindCharge;
    Blast wind = wind_blast(breeze ? kBreezeKnockback : kKnockback,
                            breeze ? gen::sound::kEntityBreezeWindBurst : gen::sound::kEntityWindChargeWindBurst);
    // Explosion.getIndirectSourceEntity: "projectile.getOwner() instanceof LivingEntity" - whose the charges about it are then.
    if (const u32 owner = shot_owner(slot); owner != kNone && living(owner)) wind.cause = ents_.slot[owner];
    explode(x, y, z, breeze ? kBreezeRadius : kRadius, slot, &wind);
}

// ---------------------------------------------------------------------------- a ghast's

// LargeFireball.onHitEntity: whom it hits is hurt by six points, by whoever it is of - its shooter, or who hit it back -, or by
// itself where that is nobody (DamageSources.fireball), and what they wear answers it, hurt or not. Then (onHit), of whatever it
// hit, it blows up as a mob's blast does, with fire behind it ("explode(this, getX(), getY(), getZ(), (float) explosionPower,
// grief, ExplosionInteraction.MOB)": `grief` is the game rule mob_griefing, as it is made), and is gone.
void Game::large_fireball_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block) {
    if (const u32 hit = ents_.resolve(victim); hit != kNone) {
        const u32 owner = shot_owner(slot), part = shots_[slot].met_part;
        entity::DamageSource source;
        source.type = owner == kNone ? dmg::kUnattributedFireball : dmg::kFireball;
        source.direct = slot;
        source.cause = owner == kNone ? slot : ents_.slot[owner];
        hurt_part(hit, part, source, 6.0f);
        if (LIKELY(part == kNone)) post_attack_effects(victim, source, nullptr);
    }
    if (!is_shot(slot)) return;
    if (block)
        shot_landed_in(slot, {block->x, block->y, block->z});
    else
        shot_landed(slot, shot_source(slot), at[0], at[1], at[2]);
    const u32 row = ents_.by_slot(slot);
    Blast blast = tnt_blast();
    blast.fire = true;
    if (const u32 owner = shot_owner(slot); owner != kNone && living(owner)) blast.cause = ents_.slot[owner];
    explode(ents_.x[row], ents_.y[row], ents_.z[row], static_cast<float>(shots_[slot].explosion_power), slot, &blast);
    if (is_shot(slot)) remove_shot(slot);
}

// ---------------------------------------------------------------------------- thrown back

// Projectile.setOwner(EntityReference), of one that flies already: it is `owner`'s from now on, or nobody's.
void Game::own_shot(u32 slot, const entity::Ref& owner) {
    Shot& s = shots_[slot];
    s.has_owner = owner.some;
    s.owner_uuid = owner.id;
    ents_.set_shot_owner(ents_.by_slot(slot), owner.some ? owner.at : 0);
}

// Projectile.deflect(deflection, by, owner, true, 1.0), of what is in #redirectable_projectile: from now on it goes along `way`,
// a block a tick (null: there is nobody to say where to, and it goes on as it went), is `owner`'s, and speeds up as a fireball
// does (AbstractHurtingProjectile.onDeflection: "if (byAttack) accelerationPower = 0.1"). False: it is not to be turned back yet
// (WindCharge.deflect: "noDeflectTicks > 0 ? false : super.deflect(...)").
bool Game::redirect_shot(u32 slot, const double* way, const entity::Ref& owner) {
    const Shot& s = shots_[slot];
    if (s.kind == kShotWindCharge && s.no_deflect > 0) return false;
    const u32 row = ents_.by_slot(slot);
    if (way) {
        ents_.vx[row] = way[0], ents_.vy[row] = way[1], ents_.vz[row] = way[2];
        ents_.flags[row] |= flag::kNeedsSync;
    }
    own_shot(slot, owner);
    if (ents_.cold(row)) ents_.make_cold(row).power = 0.1;  // (one with nothing said of it has that)
    return true;
}

// Player.deflectProjectile: what a player hits of what is thrown back goes where that one looks (AIM_DEFLECT: getLookAngle), and
// is that one's. True: it was, and is not hit besides.
bool Game::deflect_projectile(u32 pi, u32 row) {
    const u32 slot = ents_.slot[row];
    if (LIKELY(!is_shot(slot)) || !redirectable_kind(shots_[slot].kind)) return false;
    double look[3];
    look_of(pi, ents_.yaw[pi], look);
    if (!redirect_shot(slot, look, refer_to(pi))) return false;
    play_sound(gen::sound::kEntityPlayerAttackNodamage, ents_.x[pi], ents_.y[pi], ents_.z[pi]);
    return true;
}

// Projectile.onRedirectProjectile, of the shot `slot` that has hit `target`, where that is thrown back by it: the way whoever
// shot it looks by now (AIM_DEFLECT), and it is that one's, here or not. (Who is in another dimension: its look is not known
// here, and is not asked for - unlike vanilla's, whose getOwner finds an entity in any level.) `momentum`: a ShulkerBullet's, by
// what it was known to move by itself (MOMENTUM_DEFLECT: "getKnownSpeed().normalize()").
void Game::shot_redirects(u32 slot, u32 target, const double* momentum) {
    const u32 its = ents_.slot[target];
    if (LIKELY(!is_shot(its)) || !redirectable_kind(shots_[its].kind)) return;
    const u32 owner = shot_owner(slot);
    double way[3] = {0, 0, 0};
    if (momentum) {
        const double length = std::sqrt(momentum[0] * momentum[0] + momentum[1] * momentum[1] + momentum[2] * momentum[2]);
        if (!(length < 9.999999747378752E-6))
            for (u32 a = 0; a < 3; ++a) way[a] = momentum[a] / length;
    } else if (owner != kNone) {
        look_of(owner, ents_.yaw[owner], way);
    }
    const Shot& s = shots_[slot];
    redirect_shot(its, momentum || owner != kNone ? way : nullptr,
                  {s.owner_uuid, ents_.shot_owner(ents_.by_slot(slot)), s.has_owner});
}

}  // namespace server
