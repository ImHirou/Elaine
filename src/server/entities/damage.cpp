// SPDX-License-Identifier: GPL-3.0-or-later
// Health and damage: what a hit does to what lives, and what follows from it. Nothing takes
// health off anything but through Game::hurt - the port of the chain a hit runs down in vanilla
// (26.3), each function named after the method it follows:
//
//   Entity.isInvulnerableToBase, ServerPlayer.isInvulnerableTo / hurtServer, Player.hurtServer,
//   LivingEntity.hurtServer (the arithmetic of its cooldown: entity/damage.hpp) and actuallyHurt,
//   ItemEntity.hurtServer, ArmorStand.hurtServer             ->  hurt()
//   LivingEntity.knockback, dealDefaultKnockback, ServerPlayer.indicateDamage  ->  knockback()
//   LivingEntity.die, tickDeath, baseTick's counters          ->  die(), tick_vitals()
//   ServerPlayer.die, CombatTracker, DamageSource.getLocalizedDeathMessage  ->  player_dies(), death_message()
//   LivingEntity.kill, Entity.kill, ArmorStand.kill           ->  kill()
//
// A hit is told as vanilla tells it: damage_event to whoever sees the entity and to itself, the
// sound of its pain (its kind's: gen::damage::kEntity) to everyone near but itself if it is a
// player, its health with its next update (the tracker: DATA_HEALTH_ID), a player's own with
// set_health. What a hit throws back hears its velocity at once, and a player its hurt_animation.
//
// What stands between a hit and health is what its victim wears (actually_hurt): armor
// (getDamageAfterArmorAbsorb: CombatRules, in server/entities/combat.hpp - and a player's armor wears by
// it), then the enchantments of that armor (getDamageAfterMagicAbsorb: DAMAGE_PROTECTION).
//
// Before any of it, what a player holds up may take the hit (apply_item_blocking: a shield's
// BLOCKS_ATTACKS) - and before that, a hit on a player is what the difficulty makes of it, where its kind scales with
// it (scales_with_difficulty, hit::by_difficulty); a hit on anything else never does. In a peaceful world such a hit
// is none: hurt() says false, and whoever dealt it goes on as from a hit that hurt nobody.
//
// What an effect keeps off (fire resistance, resistance), the hits it has in store (absorption)
// and the stack in its hand that keeps it from dying (Game::death_protection) stand where
// vanilla has them; the effects themselves are server/entities/effects.cpp's.
//
// What is NOT here, each left out where vanilla has it:
//   * a kill whose killer has gone to another dimension since: vanilla finds them there and counts it (Tracks::kill_credit).
//     The scoreboard's part of it is counted (Scores::kill_from_afar).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "base/log.hpp"
#include "item/combat.hpp"
#include "item/using.hpp"
#include "phys/mth.hpp"
#include "server/entities/combat.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/locator.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/sulfur_cube.hpp"
#include "server/records/criteria.hpp"
#include "server/records/scores.hpp"
#include "server/records/teams.hpp"
#include "server/records/tracks.hpp"
#include "world/block.hpp"
#include "world/block_sounds.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using text::Text;
namespace dmg = proto::gen::damage;
namespace gp = proto::gen::physics;
namespace flag = entity::flag;
namespace attr = entity::attr;
namespace fx = proto::gen::effect;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

constexpr u8 kEventArmorStandHit = 32;                    // EntityEvent.ARMORSTAND_WOBBLE
constexpr u8 kTwitchTicks = 45;                           // Creaking.TWITCH_DEATH_DURATION
constexpr u8 kEventHoneyFall = 54;                        // EntityEvent.HONEY_JUMP: the drops of what came down on honey
constexpr double kDefaultKnockback = 0.4000000059604645;  // (double) 0.4f
constexpr float kMostCounted = 3.4028235e37f;             // no statistic counts what is as much or more: a /kill

}  // namespace

entity::Vitals& Game::vitals_of(u32 row) {
    const u32 slot = ents_.slot[row];
    DCHECK(slot < movers_.size());  // (what lives has a Mover: start_ticking, enter_push_grid, keep_untickable)
    return movers_[slot].vitals;
}

// What lives and nothing here ticks (a mannequin) has a Mover all the same, for what a hit
// leaves behind. Not grown where it is asked for: a hit comes while others' Movers are held.
void Game::keep_untickable(u32 slot) {
    if (slot >= movers_.size()) movers_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    movers_[slot] = {};
    movers_[slot].born = next_pass();
}

bool Game::dead_or_dying(u32 row) const {
    if (!living(row)) return false;
    const u32 slot = ents_.slot[row];
    return health(row) <= 0.0f || (slot < movers_.size() && movers_[slot].vitals.dead);
}

// LivingEntity.heal: "if (health > 0) setHealth(health + heal)".
void Game::heal(u32 row, float amount) {
    const float now = health(row);
    if (now > 0.0f) set_health(row, now + amount);
}

// Level.broadcastEntityEvent: to whoever sees the entity, and to itself if it is a player.
void Game::entity_event(u32 row, u8 event) {
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::EntityEvent{ents_.net_id(row), event});
    tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
    if (row < players_.size()) out(row).append(scratch_.data, scratch_.len);
}

// What was said of entities in the tick they were made in (entity_event_of_new), now that they are shown.
void Game::send_new_entity_events() {
    for (const NewEntityEvent& e : new_entity_events_)
        if (const u32 row = ents_.resolve(e.who); row != kNone) entity_event(row, e.event);
    new_entity_events_.clear();
}

// LivingEntity.getHurtSound(source) / getDeathSound(), of the entity as it is: a player's pain
// sounds like what hurt it (DamageEffects.sound), a few sound another way in water.
u32 Game::hurt_sound(u32 row, const DamageSource& source, bool death) const {
    const u32 type = ents_.type[row];
    const dmg::Entity& e = dmg::kEntity[type];
    // LivingEntity.getHurtSoundForDamage: "source.is(DamageTypeTags.NO_HURT_SOUND) ? null : getHurtSound(source)"
    if (UNLIKELY(!death && source.is(dmg::kTagNoHurtSound))) return gen::mobs::kNoSound;
    if (row < players_.size()) return death ? e.death : dmg::kEffectSound[source.kind().effects];
    // A cow's, a pig's, a chicken's: its sound variant's (AbstractCow.getHurtSound: "getSoundSet().hurtSound()").
    // (...or what its class has for it: a wolf's armor.)
    const auto of_class = hooks_of(type).hurt_sound;
    if (const proto::gen::mobs::SoundSet* set = sound_set(row); UNLIKELY(set != nullptr)) {
        const u32 sound = death ? set->death : set->hurt;
        return UNLIKELY(of_class != nullptr) ? of_class(*this, row, source, death, sound) : sound;
    }
    // Armadillo.getHurtSound: "isScared() ? SoundEvents.ARMADILLO_HURT_REDUCED : SoundEvents.ARMADILLO_HURT"
    if (UNLIKELY(type == entity_type::kArmadillo) && !death && ents_.state(row) != 0)
        return gen::sound::kEntityArmadilloHurtReduced;
    // Goat.getHurtSound, getDeathSound: of one that screams, GOAT_SCREAMING_HURT and GOAT_SCREAMING_DEATH
    if (UNLIKELY(type == entity_type::kGoat) && screams(row))
        return death ? gen::sound::kEntityGoatScreamingDeath : gen::sound::kEntityGoatScreamingHurt;
    // Horse.getHurtSound, getDeathSound: "isBaby() ? SoundEvents.HORSE_HURT_BABY : SoundEvents.HORSE_HURT", and so its death
    if (UNLIKELY(type == entity_type::kHorse) && age_of(row) < 0)
        return death ? gen::sound::kEntityBabyHorseDeath : gen::sound::kEntityBabyHorseHurt;
    // Creaking.getHurtSound: "isHeartBound() ? SoundEvents.CREAKING_SWAY : super.getHurtSound(source)"
    if (!death && heart_bound(row)) return gen::sound::kEntityCreakingSway;
    // Shulker.getHurtSound: "isClosed() ? SoundEvents.SHULKER_HURT_CLOSED : SoundEvents.SHULKER_HURT"
    if (UNLIKELY(type == entity_type::kShulker) && !death)
        return ents_.state(row) == 0 ? gen::sound::kEntityShulkerHurtClosed : gen::sound::kEntityShulkerHurt;
    bool wet = false;
    if (e.hurt_wet != e.hurt || e.death_wet != e.death) wet = in_any_water(row);
    const u32 sound = death ? (wet ? e.death_wet : e.death) : (wet ? e.hurt_wet : e.hurt);
    return UNLIKELY(of_class != nullptr) ? of_class(*this, row, source, death, sound) : sound;
}

bool Game::in_any_water(u32 row) const {
    const u32 slot = ents_.slot[row];
    if (slot < movers_.size() && movers_[slot].kind != gp::kMoverNone) return movers_[slot].body.in_water;
    return world::water_around(world_, box_of(row), ents_.x[row], ents_.y[row], ents_.z[row]).in;
}

// Entity.getSoundSource: among which sounds a client counts it - its type's, or its class's say (a killer rabbit's).
u32 Game::sound_source(u32 row) const {
    const u32 type = ents_.type[row];
    const auto fn = hooks_of(type).sound_source;
    return UNLIKELY(fn != nullptr) ? fn(*this, row) : u32{gp::kEntity[type].sound_source};
}

// LivingEntity.makeSound: Entity.playSound(sound, getSoundVolume(), getVoicePitch()) - not of
// what is silent, and a player does not hear its own (Player.playSound: its client makes it). `louder`, `higher`: what a
// class that plays its sound itself multiplies the two by (ZombifiedPiglin.playAngerSound: "getSoundVolume() * 2,
// getVoicePitch() * 1.8f").
void Game::make_sound(u32 row, u32 sound, float louder, float higher) {
    if (UNLIKELY(sound == gen::mobs::kNoSound)) return;  // "if (sound != null)"
    const u32 type = ents_.type[row];
    const dmg::Entity& e = dmg::kEntity[type];
    float pitch = 1.0f;
    const entity::Cold* cold = ents_.cold(row);
    // LivingEntity.getVoicePitch: a baby's is half as high again - a zombie villager's twice as high -; a bat's is 0.95 of it
    if (e.pitch != dmg::kPitchOne) {
        const bool baby = UNLIKELY(cold != nullptr) && is_small(row, *cold);  // LivingEntity.isBaby, and a zombie's
        const float young = UNLIKELY(e.pitch == dmg::kPitchYoungTwo) ? 2.0f : 1.5f;
        pitch = (random_float() - random_float()) * 0.2f + (baby ? young : 1.0f);
        if (e.pitch == dmg::kPitchBat) pitch = pitch * 0.95f;
    }
    pitch = pitch * higher;
    if (cold && (cold->bits & entity::cold::kSilent)) return;
    const bool player = row < players_.size();
    float volume = e.volume;
    if (const auto fn = hooks_of(type).volume; UNLIKELY(fn != nullptr)) volume = fn(*this, row, volume);
    play_sound(sound, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], volume * louder, pitch, player ? row : kNone);
}

// Entity.markHurt: its velocity goes to whoever sees it, and to itself, when the tracker next looks - as it is then. A mob
// has moved by it since, and so has a player, whose body travels by itself here (tick_player_body): what threw it in the
// tick of the entities is told with one tick of friction and gravity in it. What did so between two ticks - a packet, a
// command - is told as it was given.
void Game::mark_hurt(u32 row) {
    ents_.flags[row] |= flag::kSyncVelocity;
    wake(ents_.slot[row]);
}

// LivingEntity.knockback(power, xd, zd): thrown away from (xd, zd), half of what it moved by
// kept, and up if it stands - a player by what its own travel, or its client since, last said of the ground.
void Game::knockback(u32 row, double power, double xd, double zd, const Thrown& by) {
    if (const auto fn = hooks_of(ents_.type[row]).knockback; UNLIKELY(fn != nullptr) && !fn(*this, row, power, xd, zd, by))
        return;
    // EnderDragon.knockback: "if (phaseManager.getCurrentPhase().isSitting()) return"
    if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon) && dragon_of(row).sits()) return;
    if (UNLIKELY(creaking_frozen(row))) return;  // Creaking.knockback: "if (!canMove()) return"
    power = power * (1.0 - ents_.attrs.value(ents_.slot[row], attr::kKnockbackResistance));
    if (!(power > 0.0)) return;
    ents_.flags[row] |= flag::kNeedsSync;
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker || stays_put(row))) return;  // (Shulker.setDeltaMovement: nothing)
    // (From nowhere: any way.)
    while (xd * xd + zd * zd < 9.999999747378752E-6) {
        xd = (random_double() - random_double()) * 0.01;
        zd = (random_double() - random_double()) * 0.01;
    }
    const double length = std::sqrt(xd * xd + 0.0 * 0.0 + zd * zd);  // Vec3.normalize().scale(power)
    const double dx = xd / length * power, dz = zd / length * power;
    const double vy = ents_.vy[row];
    const bool stands = row < players_.size() ? players_[row].own.on_ground : (ents_.flags[row] & flag::kOnGround) != 0;
    ents_.vx[row] = ents_.vx[row] / 2.0 - dx;
    ents_.vy[row] = stands ? std::min(0.4, vy / 2.0 + power) : vy;
    ents_.vz[row] = ents_.vz[row] / 2.0 - dz;
    wake(ents_.slot[row]);
}

// LivingEntity.dealDefaultKnockback, but for what a player is shown of it (indicateDamage): away from where it came from - a
// place, or what hit. From where that is, as (xd, zd).
std::array<double, 2> Game::default_knockback(u32 row, const DamageSource& source, float damage) {
    double xd = 0.0, zd = 0.0;
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    // (What flies throws the way it flew: Projectile.calculateHorizontalHurtKnockbackDirection, turned about - but a
    // potion, away from where it broke (AbstractThrownPotion's), and a rocket, away from where it is
    // (FireworkRocketEntity's).)
    if (direct != kNone && is_shot(source.direct) && !potion_kind(shots_[source.direct].kind) &&
        shots_[source.direct].kind != kShotRocket)
        xd = -ents_.vx[direct], zd = -ents_.vz[direct];
    else if (source.has_position || UNLIKELY(source.direct_gone))
        xd = source.pos[0] - ents_.x[row], zd = source.pos[2] - ents_.z[row];
    else if (direct != kNone)
        xd = ents_.x[direct] - ents_.x[row], zd = ents_.z[direct] - ents_.z[row];
    knockback(row, kDefaultKnockback, xd, zd, {&source, damage});
    return {xd, zd};
}

// ---------------------------------------------------------------------------- a hit

// ItemEntity.hurtServer: five points of health, and gone when they are. What its stack resists
// does not hurt it (ItemStack.canBeHurtBy: DAMAGE_RESISTANT).
bool Game::hurt_item(u32 row, const DamageSource& source, float damage) {
    const u32 slot = ents_.slot[row];
    const ItemStack& stack = ents_.item[row];
    if (slot >= item_of_slot_.size() || item_of_slot_[slot] == kNone || spared_by_rule(source)) return false;
    if (item::resists(stack, source.type)) return false;
    ents_.flags[row] |= flag::kSyncVelocity;  // markHurt
    wake(slot);
    game_event_of(events::kEntityDamage, row, source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause));
    // "health = (int) ((float) health - damage); ... if (health <= 0) { ... discard(); }"
    const i32 left = java_int(static_cast<double>(static_cast<float>(item_health_[item_of_slot_[slot]]) - damage));
    if (left <= 0) {
        const ItemStack gone = stack;  // "getItem().onDestroyed(this); discard();"
        const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
        remove_item(slot);
        spill_destroyed(gone, x, y, z);
    } else {
        item_health_[item_of_slot_[slot]] = static_cast<i16>(left);  // (no more than it had, which was a short)
    }
    return true;
}

// ArmorStand.hurtServer: nothing takes health off one - it is broken, set alight, or wobbles.
bool Game::hurt_armor_stand(u32 row, const DamageSource& source, float) {
    if (spared_by_rule(source)) return false;
    const u32 slot = ents_.slot[row];
    const entity::Cold* cold = ents_.cold(row);
    const u32 np = static_cast<u32>(players_.size());
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    const bool by_player = by != kNone && by < np;
    const bool by_creative = by_player && players_[by].instabuild();
    const auto broken_by_anything = [&] {  // playBrokenSound, and what it wears pops off above it
        play_sound(gen::sound::kEntityArmorStandBreak, cb::Sound::kSourceNeutral, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f,
                   1.0f);
        if (!cold) return;
        const BlockPos above{floor_int(ents_.x[row]), floor_int(ents_.y[row]) + 1, floor_int(ents_.z[row])};
        entity::Cold& c = ents_.make_cold(row);
        for (ItemStack& worn : c.worn) {
            if (worn.empty()) continue;
            ItemStack stack = worn.take();  // "equipment.set(slot, ItemStack.EMPTY)", whether it drops or not
            if (!loot::never_drops(stack)) pop_resource(above, std::move(stack));
        }
    };
    // showBreakingParticles, of what a player broke: ten chips of oak planks, two thirds of the way up
    // ("getY(0.6666666666666666)").
    const auto show_breaking = [&] {
        const PoseSize size = size_of(row);
        const double wide = static_cast<double>(size.width / 4.0f), high = static_cast<double>(size.height / 4.0f);
        send_particles(gen::particle::kBlock, ents_.x[row], ents_.y[row] + static_cast<double>(size.height) * 0.6666666666666666,
                       ents_.z[row], 10, wide, high, wide, 0.05, 0, gen::block::kOakPlanks);
    };
    if (source.is(dmg::kTagBypassesInvulnerability)) {
        kill_entity(row, by);
        return false;
    }
    if (invulnerable_to_base(row, source)) return false;
    if ((ents_.shared_flags[row] >> entity::shared_flag::kInvisible) & 1) return false;
    if (cold && (cold->bits & entity::cold::kMarker)) return false;
    if (source.is(dmg::kTagIsExplosion)) {
        broken_by_anything();
        kill_entity(ents_.by_slot(slot), by);
        return false;
    }
    Mover& mv = movers_[slot];
    const auto cause_damage = [&](float amount) {  // ArmorStand.causeDamage
        const float left = health(row) - amount;
        if (left <= 0.5f) {
            broken_by_anything();
            kill_entity(ents_.by_slot(slot), by);
        } else {
            set_health(row, left);
            game_event_of(events::kEntityDamage, row, by);
        }
    };
    if (source.is(dmg::kTagIgnitesArmorStands)) {
        if (mv.body.fire_ticks > 0)  // isOnFire
            cause_damage(0.15f);
        else
            ignite(row, 5.0f);
        return false;
    }
    if (source.is(dmg::kTagBurnsArmorStands) && health(row) > 0.5f) {
        cause_damage(4.0f);
        return false;
    }
    const bool breaks = source.is(dmg::kTagCanBreakArmorStand), kills = source.is(dmg::kTagAlwaysKillsArmorStands);
    if (!breaks && !kills) return false;
    if (by_player && !players_[by].may_build()) return false;
    if (by_creative) {
        play_sound(gen::sound::kEntityArmorStandBreak, cb::Sound::kSourceNeutral, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f,
                   1.0f);
        show_breaking();
        kill_entity(row, by);
        return true;
    }
    // A second hit within five ticks breaks it, and it lies there as an item; a first one shakes it.
    if (static_cast<i64>(time_) - mv.vitals.last_hit <= 5 || kills) {
        // brokenByPlayer: "result.set(DataComponents.CUSTOM_NAME, getCustomName())" - named as it was, if it was.
        item::PatchBuilder named;
        if (cold && !cold->name.empty()) named.set(item::component::kCustomName, cold->name);
        item::PatchId patch = 0;
        if (named.build(patch) != item::Verdict::kOk) patch = 0;
        const BlockPos at{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
        pop_resource(at, ItemStack(gen::item::kArmorStand, 1, patch));
        broken_by_anything();
        show_breaking();
        kill_entity(ents_.by_slot(slot), by);
    } else {
        entity_event(row, kEventArmorStandHit);
        game_event_of(events::kEntityDamage, row, by);
        mv.vitals.last_hit = static_cast<i64>(time_);
    }
    return true;
}

// Entity.igniteForSeconds: it burns for at least so long (LivingEntity.igniteForTicks: times its
// burning_time).
void Game::ignite(u32 row, float seconds) {
    const u32 slot = ents_.slot[row];
    // (Nothing ticks the fire of what has no mover - but a player's, whose body its connection ticks.)
    if (slot >= movers_.size() || (movers_[slot].kind == gp::kMoverNone && row >= players_.size())) return;
    i32 ticks = floor_int(static_cast<double>(seconds * 20.0f));
    if (living(row)) ticks = java_int(std::ceil(static_cast<double>(ticks) * ents_.attrs.value(slot, attr::kBurningTime)));
    phys::Body& body = movers_[slot].body;
    if (body.fire_ticks < ticks) body.fire_ticks = ticks;
    if (ents_.frozen(row) != 0) {  // "clearFreeze()"
        ents_.set_frozen(row, 0);
        frost_speed(row);
    }
    wake(slot);
}

// Entity.invulnerableTime, of whatever it is (Cold::safe_until): the ticks nothing hurts it for yet - commonTick takes one of
// them, at the beginning of each -, and setInvulnerableTime.
void Game::keep_safe(u32 row, i32 ticks) { ents_.make_cold(row).safe_until = java_add(tick_count(row), ticks); }
i32 Game::safe_for(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    return LIKELY(!c || c->safe_until == 0) ? 0 : std::max(java_sub(c->safe_until, tick_count(row)), 0);
}

// Entity.isInvulnerableToBase.
// LivingEntity.isInvulnerableTo: "isInvulnerableToBase(source) || EnchantmentHelper.isImmuneToDamage(...)", and its class's.
bool Game::invulnerable_to(u32 row, const DamageSource& source) {
    const ClassHooks& own_code = hooks_of(ents_.type[row]);
    if ((invulnerable_to_base(row, source) || immune_to(row, source)) &&
        !(UNLIKELY(own_code.vulnerable != nullptr) && own_code.vulnerable(*this, row, source)))
        return true;
    return UNLIKELY(own_code.invulnerable != nullptr) && own_code.invulnerable(*this, row, source);
}

bool Game::invulnerable_to_base(u32 row, const DamageSource& source) const {
    const u32 type = ents_.type[row];
    const u32 np = static_cast<u32>(players_.size());
    if (ents_.flags[row] & flag::kGone) return true;  // isRemoved
    const entity::Cold* cold = ents_.cold(row);
    // isInvulnerable: for good (a tag's), or for a while yet (safe_for)
    if (cold && ((cold->bits & entity::cold::kInvulnerable) || UNLIKELY(safe_for(row) > 0)) &&
        !source.is(dmg::kTagBypassesInvulnerability)) {
        // "...&& !source.isCreativePlayer()": a creative player's hit gets by it
        const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
        if (!(by != kNone && by < np && players_[by].instabuild())) return true;
    }
    if (source.is(dmg::kTagIsFire) && (gp::kEntity[type].fire_immune || heart_bound(row))) return true;  // fireImmune()
    if (source.is(dmg::kTagIsFall) && (dmg::kEntity[type].flags & dmg::kFallImmune)) return true;
    return false;
}

// DamageSource.scalesWithDifficulty, by its type's DamageScaling: never; "causingEntity instanceof LivingEntity &&
// !(causingEntity instanceof Player)"; always. Who is behind it is the cause, not what hit (a skeleton's arrow
// scales, one out of a dispenser is its own cause and does not), and a cause that is gone is nobody - as an owner
// that is removed is null (Projectile.getOwner). One that lies dying is still behind it.
bool Game::scales_with_difficulty(const DamageSource& source) const {
    switch (source.kind().scaling) {
        case dmg::kScalingWhenCausedByLivingNonPlayer: {
            const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
            return by != kNone && by >= players_.size() && living(by);
        }
        case dmg::kScalingAlways: return true;
        default: return false;  // dmg::kScalingNever
    }
}

// An item, an armor stand, what hangs: "if (!getGameRules().get(MOB_GRIEFING) && source.getEntity() instanceof Mob) return
// false".
bool Game::spared_by_rule(u32 row) const {
    return UNLIKELY(!mob_griefing_) && row != kNone && row >= players_.size() && entity_type::kInfo[ents_.type[row]].mob;
}
bool Game::spared_by_rule(const DamageSource& source) const {
    return UNLIKELY(!mob_griefing_) && source.cause != entity::kNoEntity && spared_by_rule(ents_.by_slot(source.cause));
}

// Player.isInvulnerableTo, behind LivingEntity's: a game rule for each of four kinds of hurt, and the first of them the source is
// of is the one that is asked.
bool Game::spared_by_rules(const DamageSource& source) const {
    if (source.is(dmg::kTagIsDrowning)) return !drowning_damage_;
    if (source.is(dmg::kTagIsFall)) return !fall_damage_;
    if (source.is(dmg::kTagIsFire)) return !fire_damage_;
    if (source.is(dmg::kTagIsFreezing)) return !freeze_damage_;
    return false;
}

// Entity.hurtServer, of whatever the entity is. True: it was hurt.
bool Game::hurt(u32 row, const DamageSource& source, float damage) {
    const u32 type = ents_.type[row];
    if (!living(row)) {
        if (type == entity_type::kExperienceOrb) return hurt_orb(row, source, damage);
        if (UNLIKELY(type == entity_type::kShulkerBullet)) return hurt_bullet(row);        // ShulkerBullet.hurtServer
        if (UNLIKELY(hangs(row))) return hurt_hung(row, source);                           // (server/entities/hanging.cpp)
        if (UNLIKELY(type == entity_type::kEndCrystal)) return hurt_crystal(row, source);  // (server/end/crystals.cpp)
        if (UNLIKELY(type == entity_type::kTntMinecart) && tnt_cart_shot(row, source)) return true;  // (.../minecarts.cpp)
        if (entity::is_hull(type)) return hurt_vehicle(row, source, damage);                // (server/entities/vehicles.cpp)
        if (UNLIKELY(type == entity_type::kLeashKnot)) return hurt_knot(row, source);       // (server/entities/leashes.cpp)
        if (type != entity_type::kItem || invulnerable_to_base(row, source)) return false;  // (a falling block, a TNT: nothing)
        return hurt_item(row, source, damage);
    }
    if (type == entity_type::kArmorStand) return hurt_armor_stand(row, source, damage);
    // A class whose hurtServer is its own around LivingEntity's: an enderman's (server/mobs/mob_enderman.cpp), a
    // silverfish's (server/mobs/mob_mites.cpp), an iron golem's.
    if (const auto fn = hooks_of(type).hurt; UNLIKELY(fn != nullptr)) return fn(*this, row, source, damage);
    if (UNLIKELY(type == entity_type::kEnderman)) return enderman_hurt(row, source, damage);
    // (Zombie's: also a husk's and a zombified piglin's - server/mobs/reinforcements.cpp.)
    namespace mobs = proto::gen::mobs;
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassZombie))
        return zombie_hurt(row, source, damage);
    if (UNLIKELY(type == entity_type::kShulker)) return shulker_hurt(row, source, damage);  // (server/mobs/mob_shulker.cpp)
    if (UNLIKELY(type == entity_type::kSilverfish)) return silverfish_hurt(row, source, damage);
    if (UNLIKELY(type == entity_type::kIronGolem)) return iron_golem_hurt(row, source, damage);  // (mob_iron_golem.cpp)
    if (UNLIKELY(entity::is_horse(type))) return horse_hurt(row, source, damage);                // (mob_horse.cpp)
    // EnderDragon.hurtServer: "return hurt(level, this.body, source, damage)" (server/end/dragon.cpp)
    if (UNLIKELY(type == entity_type::kEnderDragon)) return hurt_dragon(row, dragon_part::kBody, source, damage);
    if (UNLIKELY(type == entity_type::kCreaking)) return creaking_hurt(row, source, damage);  // (mob_creaking.cpp)
    return hurt_living(row, source, damage);
}

// LivingEntity.hurtServer - and Player's and ServerPlayer's before it. True: it was hurt.
bool Game::hurt_living(u32 row, const DamageSource& source, float damage) {
    const u32 type = ents_.type[row];
    // Armadillo.hurtServer, before LivingEntity's: what one that hides takes of a hit.
    if (UNLIKELY(type == entity_type::kArmadillo)) damage = armadillo_damage(row, damage);
    const u32 np = static_cast<u32>(players_.size());
    const bool player = row < np;
    if (UNLIKELY(!raids_.empty()) && !player) raider_hurt(row);  // Raider.hurtServer, likewise: its raid's bar
    if (invulnerable_to(row, source)) return false;
    if (player) {
        if (UNLIKELY(!(drowning_damage_ && fall_damage_ && fire_damage_ && freeze_damage_)) && spared_by_rules(source))
            return false;
        const Player& p = players_[row];
        // ServerPlayer.isInvulnerableTo: until its client has its level (hasClientLoaded), which
        // one that died has no more - and "isChangingDimension() && !source.is(ENDER_PEARL)": while it has
        // not confirmed where another dimension put it.
        if (!client_loaded(p)) return false;
        if (UNLIKELY(p.changing_dimension) && source.type != dmg::kEnderPearl) return false;
        // ServerPlayer.hurtServer: "source.getEntity() instanceof Player player && !canHarmPlayer(player)" -
        // the game rule pvp, and a team that does not let its own be hurt: by itself neither.
        if (UNLIKELY(!pvp_ || teams_spare_) && source.cause != entity::kNoEntity) {
            if (const u32 by = ents_.by_slot(source.cause); by != kNone && by < np && !can_harm_player(row, by)) return false;
        }
        // Player.hurtServer
        if ((p.abilities().flags & Abilities::kInvulnerable) && !source.is(dmg::kTagBypassesInvulnerability)) return false;
        if (dead_or_dying(row)) return false;
        if (UNLIKELY(p.shouldered)) empty_shoulders(row);  // (whatever comes of the hit; its row and `p` stay where they are)
        // "if (source.scalesWithDifficulty()) {...}", then "if (damage == 0.0f && (item == null || !item.is(
        // KNOCKS_BACK_PLAYERS_EVEN_WITH_ZERO_DAMAGE))) return false": in peace it ends here - it wakes nobody, wears no shield,
        // is neither seen nor heard, and whoever dealt it is told that it hurt nobody. But a snowball throws them back.
        if (scales_with_difficulty(source)) damage = hit::by_difficulty(damage, difficulty_);
        if (damage == 0.0f && !throws_back_at_nought(source)) return false;
    }
    // LivingEntity.hurtServer
    if (dead_or_dying(row)) return false;
    // "if (source.is(DamageTypeTags.IS_FIRE) && hasEffect(MobEffects.FIRE_RESISTANCE)) return false"
    if (UNLIKELY(ents_.effects.has(ents_.slot[row], fx::kFireResistance)) && source.is(dmg::kTagIsFire)) return false;
    if (UNLIKELY(ents_.sleeping(row))) {  // "if (isSleeping()) stopSleeping()" (of who lies in no bed that is nothing: a fox)
        const u32 its = ents_.slot[row];
        get_up(row);
        if ((row = ents_.by_slot(its)) == kNone) return false;
    }
    if (!player) mind_hurt(row);  // "noActionTime = 0"
    if (damage < 0.0f) damage = 0.0f;
    const float original = damage;  // originalDamage
    // applyItemBlocking: what it holds up takes of the hit what it can.
    ItemStack held_up;
    std::optional<float>
        kept;  // damageBlocked: none, where it blocks nothing - of a snowball it blocks all there is, which is nought
    if (UNLIKELY(player ? players_[row].use.remaining > 0 : mob_uses(row))) {
        const u32 hand = ents_.living_flags[row] & entity::living_flag::kOffHand ? item::equip::kOffhand : item::equip::kMainhand;
        held_up = equipment(row, hand);
        if (item::blocks_attacks(held_up)) {
            kept = apply_item_blocking(row, source, damage);
            // ("itemInUse" is the stack itself, and one that broke by it is nothing any more: then the hit is told, and no block
            // is heard.)
            if (kept && equipment(row, hand).empty()) held_up = {};
        }
    }
    const bool blocked = kept.has_value();
    if (blocked) damage = damage - *kept;
    if (source.is(dmg::kTagIsFreezing) && (dmg::kEntity[type].flags & dmg::kFreezeHurtsExtra)) damage *= 5.0f;
    // What comes down on a head (an anvil, a stalactite) wears what is on it, and takes a quarter less.
    if (UNLIKELY(source.is(dmg::kTagDamagesHelmet)) && !equipment(row, item::equip::kHead).empty()) {
        if (player) hurt_equipment(row, source, damage, item::equip::kHead, item::equip::kHead);  // hurtHelmet: Player's alone
        damage *= 0.75f;
    }
    damage = entity::finite_damage(damage);
    const u32 slot = ents_.slot[row];
    const bool was_at_rest = vitals_of(row).at_rest();
    const entity::Taken taken = entity::take_hit(vitals_of(row), damage, source.is(dmg::kTagBypassesCooldown));
    if (taken.hit == entity::Hit::kNone) return false;
    wake(slot);
    // What nothing ticks has its counters looked at beside the others' ticks from here on.
    if (!player && was_at_rest) count_vitals_apart(row);
    if (UNLIKELY(entity::is_camel(type))) camel_stand_up_instantly(row);  // Camel.actuallyHurt, before LivingEntity's
    if (const auto fn = hooks_of(type).actually_hurt; UNLIKELY(fn != nullptr))
        fn(*this, row, source, taken.amount);
    else
        actually_hurt(row, source, taken.amount);
    if (UNLIKELY(type == entity_type::kArmadillo)) armadillo_hurt(row, source);  // Armadillo.actuallyHurt, behind it
    hurt_by_mob(row, source);                                                    // resolveMobResponsibleForDamage
    hurt_by_player(row, source);
    const bool full = taken.hit == entity::Hit::kFull;
    if (full) {
        if (item::Blocks shield; blocked && item::blocks_of(held_up, shield)) {
            // BlocksAttacks.onBlocked: the hit on the shield is heard, at a pitch that is drawn - and
            // that is told in the place of the hit.
            if (shield.block_sound)
                play_sound(shield.block_sound, row, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 1.0f,
                           0.8f + random_float() * 0.4f);
        } else {
            // ServerLevel.broadcastDamageEvent
            cb::DamageEvent event{ents_.net_id(row), source.type};
            if (source.cause != entity::kNoEntity) event.cause = static_cast<i32>(source.cause) + 1;
            if (source.direct != entity::kNoEntity) event.direct = static_cast<i32>(source.direct) + 1;
            event.has_position = source.has_position;
            event.x = source.pos[0], event.y = source.pos[1], event.z = source.pos[2];
            scratch_.clear();
            write_packet(scratch_, s_.compression_threshold, event);
            tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
            if (player) out(row).append(scratch_.data, scratch_.len);
        }
        if (!source.is(dmg::kTagNoImpact) && (!blocked || damage > 0.0f)) mark_hurt(row);
        // (A hit that was kept off whole throws nobody.)
        if (!source.is(dmg::kTagNoKnockback) && !(blocked && damage <= 0.0f)) {
            const auto [xd, zd] = default_knockback(row, source, damage);
            if (player && !blocked) {  // ServerPlayer.indicateDamage
                const float dir =
                    static_cast<float>(phys::mth_atan2(zd, xd) * 57.2957763671875 - static_cast<double>(ents_.yaw[row]));
                send(row, cb::HurtAnimation{ents_.net_id(row), dir});
            }
        }
    }
    // "lastDamageSource = source; lastDamageStamp = level().getGameTime()", of a hit that came through: what a
    // PanicGoal asks for forty ticks.
    if (!blocked || damage > 0.0f) {
        entity::Vitals& v = vitals_of(row);
        v.has_last_damage = true, v.last_damage_type = source.type, v.last_damage_stamp = time_;
        const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
        v.last_damage_by = by == kNone ? 0 : ents_.handle(by);
    }
    if (dead_or_dying(row)) {
        // "if (!checkTotemDeathProtection(source)) { if (flag) makeSound(getDeathSound()); die(source); }"
        if (LIKELY(!death_protection(row, source))) {
            if (full) make_sound(row, hurt_sound(row, source, true));
            if (player)
                player_dies(row, source);
            else
                die(row, source);
        }
    } else if (full) {
        // playHurtSound: Mob's, "resetAmbientSoundTime()", and LivingEntity's behind it
        if (ai::Mind* const mind = mind_of(slot)) reset_ambient_sound(row, *mind);
        make_sound(row, hurt_sound(row, source, false));
    }
    // playSecondaryHurtSound: what thorns did is heard beside the cry - by its victim too -, but of who is silent.
    if (UNLIKELY(full && source.type == dmg::kThorns) && (row = ents_.by_slot(slot)) != kNone && !silent(row))
        play_sound(gen::sound::kEnchantThornsHit, player ? cb::Sound::kSourcePlayers : cb::Sound::kSourceHostile, ents_.x[row],
                   ents_.y[row], ents_.z[row], 1.0f, 1.0f);
    const bool success = !blocked || damage > 0.0f;  // (a hit that was kept off whole is none to whoever dealt it)
    // "for (MobEffectInstance effect : getActiveEffects()) effect.onMobHurt(level, this, source, damage)"
    if (UNLIKELY(success && ents_.effects.any(slot)) && (row = ents_.by_slot(slot)) != kNone) on_mob_hurt(row);
    tell_of_hit(slot, source, original, damage, kept);
    // Zoglin.hurtServer, behind LivingEntity's: of a hit that came through, who dealt it.
    if (UNLIKELY(success && type == entity_type::kZoglin) && (row = ents_.by_slot(slot)) != kNone) zoglin_hurt(row, source);
    // Hoglin.hurtServer: likewise (HoglinAi.wasHurtBy).
    if (UNLIKELY(success && type == entity_type::kHoglin) && (row = ents_.by_slot(slot)) != kNone) hoglin_hurt(row, source);
    return success;
}

// LivingEntity.hurtServer, the end of it, of every hit that its cooldown let through - kept off whole or not, and the end of its
// victim or not: "if (this instanceof ServerPlayer serverPlayer) { ENTITY_HURT_PLAYER.trigger(serverPlayer, source,
// originalDamage, damage, blocked); if (damageBlocked.isPresent() && damageBlocked.get() < 3.4028235E37f)
// serverPlayer.awardStat(Stats.DAMAGE_BLOCKED_BY_SHIELD, Math.round(damageBlocked.get() * 10.0f)); } if (source.getEntity()
// instanceof ServerPlayer sourcePlayer) PLAYER_HURT_ENTITY.trigger(sourcePlayer, this, source, originalDamage, damage, blocked)".
void Game::tell_of_hit(u32 slot, const DamageSource& source, float original, float damage, const std::optional<float>& kept) {
    const u32 np = static_cast<u32>(players_.size());
    const u32 row = ents_.by_slot(slot);  // (kNone: what it was is another by now - a villager that a zombie killed)
    const bool blocked = kept.has_value();
    if (row < np) {
        Criteria::entity_hurt_player(*this, row, source, original, damage, blocked);
        // (Nought of a snowball, too: an objective of it has a score of this player from then on.)
        if (blocked && *kept < kMostCounted) award_stat(row, stat::gen::kDamageBlockedByShield, tenths(*kept));
    }
    if (const u32 by = player_behind_hit(source); UNLIKELY(by != kNone))
        Criteria::player_hurt_entity(*this, by, row, source, original, damage, blocked);
}

// "source.getEntity() instanceof ServerPlayer": which; kNone - it is none.
u32 Game::player_behind_hit(const DamageSource& source) const {
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    return by < players_.size() ? by : kNone;
}

// LivingEntity.resolvePlayerResponsibleForDamage: a player's hit is remembered for a hundred ticks - and the bite of a wolf that
// is somebody's is that one's, here or not ("setLastHurtByPlayer(wolf.getOwnerReference().getUUID(), 100)"); one that is tame and
// nobody's makes it forget whose the last hit was.
void Game::hurt_by_player(u32 row, const DamageSource& source) {
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (by == kNone) return;
    entity::Ref who;
    if (by < players_.size())
        who = refer_to(by);
    else if (UNLIKELY(ents_.type[by] == entity_type::kWolf) && is_tame(by))
        who = owner_ref(by);
    else
        return;
    entity::Vitals& v = vitals_of(row);
    v.by_player = who;
    v.by_player_time = who.some ? entity::kPlayerMemory : 0;
}

// LivingEntity.applyItemBlocking: how much of a hit what it holds up takes - a player's shield, and whatever a mob uses that says
// so: the bow that a skeleton draws. A stack with BLOCKS_ATTACKS that has been up for its delay blocks what does
// not get by it (bypassed_by) and comes from before its holder - within the angle of each of its
// reductions, measured on the ground from where the head looks to where the hit came from - and
// wears for it. A blow by something alive that is not kept off whole throws the holder (blockedByItem),
// and a weapon that disables blocking - an axe - puts a player's shield down for its seconds (BlocksAttacks.disable). A mob's
// does not wear, nor is it put down (hurtBlockingItem: "user instanceof Player"; Player.blockUsingItem). None: it takes nothing;
// and of a snowball, which does no damage and yet throws a player back, nought: that is blocked, and wears nothing.
std::optional<float> Game::apply_item_blocking(u32 row, const DamageSource& source, float damage) {
    const bool player = row < players_.size();
    const ai::Mind* const mind = player ? nullptr : mind_of(ents_.slot[row]);
    if (player ? players_[row].use.remaining <= 0 : !mind || !mob_uses(row)) return {};  // isUsingItem
    const u32 slot = ents_.living_flags[row] & entity::living_flag::kOffHand ? item::equip::kOffhand : item::equip::kMainhand;
    const ItemStack held = equipment(row, slot);  // (a copy: what follows may be the end of the one in the hand)
    const i32 left = player ? players_[row].use.remaining : mind->use_remaining;
    item::Blocks b;
    // getItemBlockingWith: "getUseDuration() - useItemRemaining >= blocksAttacks.blockDelayTicks()"
    if (!item::blocks_of(held, b) || item::use_duration(held) - left < proto::java_round(b.block_delay_seconds * 20.0f))
        return {};
    if (b.bypassed(source.type)) return {};
    // "source.getDirectEntity() instanceof AbstractArrow arrow && arrow.getPierceLevel() > 0": no shield stops that one.
    if (UNLIKELY(source.direct != entity::kNoEntity && is_shot(source.direct)) && arrow_kind(shots_[source.direct].kind) &&
        ents_.arrow_pierce(ents_.by_slot(source.direct)) > 0)
        return {};
    // DamageSource.getSourcePosition: the place it names, or where what hit is.
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    double angle = 3.1415927410125732;  // (double) (float) Math.PI: from nowhere is from behind
    if (source.has_position || direct != kNone) {
        const double sx = source.has_position ? source.pos[0] : ents_.x[direct],
                     sz = source.has_position ? source.pos[2] : ents_.z[direct];
        // "calculateViewVector(0.0f, getYHeadRot())", and "new Vec3(to.x, 0.0, to.z).normalize()"
        const float real_y = -ents_.head_yaw[row] * 0.017453292f;
        const double vx = static_cast<double>(phys::mth_sin(static_cast<double>(real_y)) * phys::mth_cos(0.0)),
                     vz = static_cast<double>(phys::mth_cos(static_cast<double>(real_y)) * phys::mth_cos(0.0));
        double tx = sx - ents_.x[row], tz = sz - ents_.z[row];
        const double length = std::sqrt(tx * tx + tz * tz);
        if (length < 1.0E-5)
            tx = tz = 0.0;
        else
            tx /= length, tz /= length;
        angle = std::acos(tx * vx + tz * vz);
    }
    if (!(damage > 0.0f)) {
        // "return blocksAttacks.resolveBlockedDamage(source, 1.0f, angle).map(blocked -> 0.0f)"
        if (!throws_back_at_nought(source) || !(b.keeps_off(source.type, 1.0f, angle) > 0.0f)) return {};
        return 0.0f;
    }
    const float kept_off = b.keeps_off(source.type, damage, angle);
    // hurtBlockingItem: counted as used, whatever it kept off; then ItemDamageFunction.apply - nothing for less than its
    // threshold.
    if (player) {
        award_stat(row, stat::used(held.item()));
        if (const i32 by = b.worn_by(kept_off); by > 0) wear(row, slot, by);
    }
    if (kept_off > 0.0f && !source.is(dmg::kTagIsProjectile) && direct != kNone && living(direct)) {
        // LivingEntity.blockedByItem: "defender.knockback(0.5, defender.getX() - getX(), defender.getZ() - getZ())"
        // (Zoglin.blockedByItem is its own: "if (!isBaby()) HoglinBase.throwTarget(this, defender)".)
        const bool fully = kept_off >= damage;
        if (const auto fn = hooks_of(ents_.type[direct]).blocked_by_item; UNLIKELY(fn != nullptr)) {
            fn(*this, direct, row, source, damage, fully);
        } else if (UNLIKELY(ents_.type[direct] == entity_type::kZoglin)) {
            if (!baby_zombie(direct)) hoglin_throw(direct, row);
        } else if (UNLIKELY(ents_.type[direct] == entity_type::kHoglin)) {  // Hoglin.blockedByItem: "if (isAdult()) ..."
            if (age_of(direct) >= 0) hoglin_throw(direct, row);
        } else if (!fully) {
            knockback(row, 0.5, ents_.x[row] - ents_.x[direct], ents_.z[row] - ents_.z[direct], {&source, damage});
        }
        // Player.blockUsingItem: what the attacker's weapon says of blocking.
        const float seconds = player ? disables_blocking(direct) : 0.0f;
        const float cooldown = seconds * b.disable_cooldown_scale;
        if (seconds > 0.0f && cooldown > 0.0f) {
            const i32 ticks = proto::java_round(cooldown * 20.0f);
            if (ticks > 0 && !equipment(row, slot).empty()) {
                // ItemCooldowns.addCooldown, LivingEntity.stopUsingItem, and the sound of it
                add_cooldown(row, equipment(row, slot), ticks);
                stop_using(row);
                if (b.disabled_sound)
                    play_sound(b.disabled_sound, row, cb::Sound::kSourcePlayers, ents_.x[row], ents_.y[row], ents_.z[row], 0.8f,
                               0.8f + random_float() * 0.4f);
            }
        }
    }
    return kept_off > 0.0f ? std::optional<float>(kept_off) : std::nullopt;
}

// "source.getWeaponItem() ... .is(ItemTags.KNOCKS_BACK_PLAYERS_EVEN_WITH_ZERO_DAMAGE)": what hit throws a player back though it
// does no damage - a snowball.
bool Game::throws_back_at_nought(const DamageSource& source) const {
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    if (direct == kNone || weapon_of(direct).empty()) return false;
    return item::tag_holds("minecraft:item", "minecraft:knocks_back_players_even_with_zero_damage", weapon_of(direct).item());
}

// LivingEntity.getSecondsToDisableBlocking: "weapon != null && weaponItem == getActiveItem() ? weapon.disableBlockingForSeconds()
// : 0.0f" - the WEAPON of what it hits with, if that is what it is using, or, using nothing, what is in its main hand. (So a
// trident that takes somebody along puts no shield down, whatever that one has in its hand by now.)
float Game::disables_blocking(u32 row) const {
    if (const auto fn = hooks_of(ents_.type[row]).disables_blocking; UNLIKELY(fn != nullptr)) return fn(*this, row);
    if (row < players_.size()) {
        const Player& p = players_[row];
        const u32 held = p.menu.inv.selected, with = UNLIKELY(spinning(row)) ? p.spin.at : held;
        const u32 active = p.use.remaining > 0 && p.use.hand != 0 ? static_cast<u32>(inv::kOffhand) : held;
        if (p.spectator() || with != active) return 0.0f;  // (getActiveItem: nothing, of a spectator)
    } else if (constexpr u8 kOther = entity::living_flag::kUsingItem | entity::living_flag::kOffHand;
               (ents_.living_flags[row] & kOther) == kOther) {
        return 0.0f;
    }
    return item::weapon_of(weapon_of(row)).disables_blocking;
}

// EnchantmentHelper.isImmuneToDamage: an enchantment of what it holds or wears, in the slot the
// enchantment is for, that says this kind of damage is none (frost walker: what burns from below).
bool Game::immune_to(u32 row, const DamageSource& source) {
    if (beside(gen::combat::kDoesDamageImmunity)) return Enchants::immune(*this, row, source);
    const u64 tags = source.kind().tags;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        if (const ItemStack& worn = equipment(row, slot); UNLIKELY(worn.enchanted()) && item::damage_immunity(worn, slot, tags))
            return true;
    return false;
}

// LivingEntity.doHurtEquipment(source, damage, slots): what a hit wears off what is worn - a
// quarter of it, a point at least, off every piece in `first .. last` that is worn to be worn
// down (Equippable.damageOnHurt) and that this kind of damage can touch. Whose armor wears at all is the caller's to ask:
// nobody's but a player's, and what is on the body of a wolf and of a horse.
void Game::hurt_equipment(u32 row, const DamageSource& source, float damage, u32 first, u32 last) {
    if (!(damage > 0.0f)) return;
    const i32 by = hit::armor_wear(damage);
    for (u32 slot = first; slot <= last; ++slot) {
        const ItemStack& worn = equipment(row, slot);
        if (worn.empty() || worn.equip_slot() == item::kNoEquipSlot || !item::wears_when_hurt(worn) || !worn.damageable())
            continue;
        if (item::resists(worn, source.type)) continue;  // "itemStack.canBeHurtBy(damageSource)"
        wear(row, slot, by);
    }
}

// LivingEntity.getDamageAfterArmorAbsorb: armor keeps a share of a hit off - unless the damage
// gets by armor - and wears for it. What the weapon that dealt it says of that share is asked
// of the stack in the main hand of what hit (DamageSource.getWeaponItem; breach).
float Game::after_armor(u32 row, const DamageSource& source, float damage) {
    if (source.is(dmg::kTagBypassesArmor)) return damage;
    // hurtArmor: Player's; and Wolf's and Horse's, of what is on its body - nothing wears any other mob's armor.
    if (row < players_.size())
        hurt_equipment(row, source, damage, item::equip::kFeet, item::equip::kHead);
    else if (const u32 type = ents_.type[row]; UNLIKELY(type == entity_type::kWolf || type == entity_type::kHorse))
        hurt_equipment(row, source, damage, item::equip::kBody, item::equip::kBody);
    const u32 slot = ents_.slot[row];
    const float armor = static_cast<float>(floor_int(ents_.attrs.value(slot, attr::kArmor)));  // getArmorValue
    const float toughness = static_cast<float>(ents_.attrs.value(slot, attr::kArmorToughness));
    float fraction = hit::armor_fraction(damage, armor, toughness);
    // (CombatRules.getDamageAfterAbsorb: "damageSource.getWeaponItem()" - "directEntity != null ? directEntity.getWeaponItem() :
    // null".)
    if (const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
        direct != kNone && !weapon_of(direct).empty()) {
        const ItemStack& weapon = weapon_of(direct);
        const u32 cause = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
        const item::Hit who{ents_.type[row], cause == kNone ? item::kNoType : ents_.type[cause], ents_.type[direct]};
        fraction = hit::clamp(Enchants::armor_effectiveness(*this, weapon, who, row, source, fraction), 0.0f, 1.0f);
    }
    return hit::after_armor(damage, fraction);
}

// LivingEntity.getDamageAfterMagicAbsorb: what resistance keeps off - a fifth a level, all of it
// from the fifth on - and then the enchantments: what the stacks it holds and wears keep off this
// kind of damage, summed (EnchantmentHelper.getDamageProtection), a twenty-fifth a point.
float Game::after_magic(u32 row, const DamageSource& source, float damage) {
    const auto of_all = [&]() -> float {
        if (source.is(dmg::kTagBypassesEffects)) return damage;
        if (const i32 resistance = ents_.effects.amplifier(ents_.slot[row], fx::kResistance);
            UNLIKELY(resistance >= 0) && !source.is(dmg::kTagBypassesResistance)) {
            const i32 absorb = 25 - (resistance + 1) * 5;
            const float v = damage * static_cast<float>(absorb), before = damage;
            damage = std::max(v / 25.0f, 0.0f);
            // "if (damageResisted > 0.0f && damageResisted < 3.4028235E37f)": counted for who resists, if that is a player, or
            // else for the player who dealt it.
            if (const float resisted = before - damage; resisted > 0.0f && resisted < kMostCounted) {
                if (row < players_.size())
                    award_stat(row, stat::gen::kDamageResisted, tenths(resisted));
                else if (const u32 by = player_behind_hit(source); by != kNone)
                    award_stat(by, stat::gen::kDamageDealtResisted, tenths(resisted));
            }
        }
        if (!(damage > 0.0f)) return 0.0f;
        if (source.is(dmg::kTagBypassesEnchantments)) return damage;
        const u64 tags = source.kind().tags;
        float protection = 0.0f;
        if (beside(gen::combat::kDoesDamageProtection))
            protection = Enchants::protection(*this, row, source);
        else
            for (u32 slot = 0; slot < item::equip::kCount; ++slot)
                if (const ItemStack& worn = equipment(row, slot); UNLIKELY(worn.enchanted()))
                    protection = item::damage_protection(worn, slot, tags, protection);
        return protection > 0.0f ? hit::after_protection(damage, protection) : damage;
    };
    damage = of_all();
    // Witch.getDamageAfterMagicAbsorb: what it did to itself is nothing, and of magic it takes three twentieths.
    if (UNLIKELY(ents_.type[row] == entity_type::kWitch)) {
        if (source.cause == ents_.slot[row]) damage = 0.0f;
        if (source.is(dmg::kTagWitchResistantTo)) damage = damage * 0.15f;
    }
    return damage;
}

// LivingEntity.actuallyHurt: what armor, resistance and the enchantments leave of a hit comes off
// the hits it has in store (absorption) first, and off its health then.
void Game::actually_hurt(u32 row, const DamageSource& source, float damage) {
    animal_hurt(row);  // Animal.actuallyHurt: "resetLove()", before LivingEntity's
    damage = after_armor(row, source, damage);
    damage = after_magic(row, source, damage);
    const bool player = row < players_.size();
    if (const float absorption = ents_.absorption(row); UNLIKELY(absorption != 0.0f)) {
        // "damage = Math.max(damage - getAbsorptionAmount(), 0); setAbsorptionAmount(getAbsorptionAmount() - (original -
        // damage))"
        const float original = damage;
        damage = std::max(damage - absorption, 0.0f);
        set_absorption(row, absorption - (original - damage));
        // "if (absorbedDamage > 0.0f && absorbedDamage < 3.4028235E37f)": Player's own, and LivingEntity's of who dealt it.
        if (const float absorbed = original - damage; absorbed > 0.0f && absorbed < kMostCounted) {
            if (player)
                award_stat(row, stat::gen::kDamageAbsorbed, tenths(absorbed));
            else if (const u32 by = player_behind_hit(source); by != kNone)
                award_stat(by, stat::gen::kDamageDealtAbsorbed, tenths(absorbed));
        }
    }
    if (damage == 0.0f) return;
    if (player)
        record_damage(row, source, damage);
    else if (UNLIKELY(entity::is_tamable(ents_.type[row])) || UNLIKELY(has_custom_name(row)))
        record_fight(row, source, damage);  // (nobody reads any other mob's CombatTracker)
    set_health(row, health(row) - damage);
    // LivingEntity's own - not Player's, which is written without it - takes what got through off
    // the store once more: "setAbsorptionAmount(getAbsorptionAmount() - damage)". (There is none
    // left where anything got through; the line is vanilla's.)
    if (!player && UNLIKELY(ents_.absorption(row) != 0.0f)) set_absorption(row, ents_.absorption(row) - damage);
    // Player.actuallyHurt: "causeFoodExhaustion(source.getFoodExhaustion())" - what its type says.
    if (row < players_.size()) {
        cause_exhaustion(row, source.kind().exhaustion);
        if (damage < kMostCounted) award_stat(row, stat::gen::kDamageTaken, tenths(damage));
    }
    game_event_of(events::kEntityDamage, row);
}

// Entity.kill: what lives dies of it (LivingEntity.kill: a hit of generic_kill that nothing
// withstands), everything else - an armor stand too - is gone.
void Game::kill(u32 row) {
    if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon)) return kill_dragon(row);  // (server/end/dragon.cpp)
    if (living(row) && ents_.type[row] != entity_type::kArmorStand)
        hurt(row, entity::damage_of(dmg::kGenericKill), std::numeric_limits<float>::max());
    else if (ents_.type[row] == entity_type::kEndCrystal)
        kill_crystal(row);
    else if (UNLIKELY(row >= players_.size() && hangs(row)))
        kill_hung(row, kNone);
    else
        kill_entity(row, kNone);
}

// Entity.kill: "remove(KILLED); gameEvent(ENTITY_DIE)" - told while it is still here: who listens asks of it no more than vanilla
// does of one that is gone. `by`: who broke what hangs, or an armor stand, whose kill(level, source) keeps the source as its last
// (setLastDamageSource) for whoever asks: the event itself is never the breaker's.
void Game::kill_entity(u32 row, u32 by) {
    const u32 slot = ents_.slot[row];
    if (UNLIKELY(listeners_.any())) {
        EventSource source = event_source(row);
        if (by != kNone) {
            source.broken_by = ents_.handle(by);
            if (by < players_.size()) source.has_player = true, source.player = ents_.uuid[by];
            if (living(row)) vitals_of(row).last_damage_by = source.broken_by;  // (what an enchantment makes of its experience)
        }
        post_game_event(events::kEntityDie, ents_.x[row], ents_.y[row], ents_.z[row], row, world::Section::kNoState, &source);
    }
    remove_entity(slot);
}

// ---------------------------------------------------------------------------- death

// LivingEntity.die, of a mob: it drops what it leaves, is seen to fall over, and lies dying for
// twenty ticks (tick_vitals).
void Game::die(u32 row, const DamageSource& source) {
    if (vitals_of(row).dead) return;
    if (const auto fn = hooks_of(ents_.type[row]).die; UNLIKELY(fn != nullptr)) {  // (which may make somebody: the Movers move)
        const entity::Handle dies = ents_.handle(row);
        fn(*this, row, source);
        if ((row = ents_.resolve(dies)) == kNone) return;
    }
    if (UNLIKELY(entity::is_tamable(ents_.type[row]))) tell_owner_of_death(row);  // TamableAnimal.die (server/mobs/tame.cpp)
    raider_dies(row, source);  // Raider.die, of whoever is one: "super.die(source)" behind it (server/mobs/raids.cpp)
    // Sniffer.die: "transitionTo(State.IDLING); super.die(source)"
    if (UNLIKELY(ents_.type[row] == entity_type::kSniffer)) sniffer_to(row, entity::sniffer::kIdling);
    // LivingEntity.die: "LivingEntity killer = getKillCredit(); if (killer != null) killer.awardKillScore(this, source)" -
    // whoever is to be credited, which need not be who dealt this hit.
    entity::Handle credited = 0;
    if (const u32 killer = Tracks::kill_credit(*this, row); killer != kNone) {
        credited = ents_.handle(killer);
        Tracks::award_kill_score(*this, killer, row, source);
    } else {
        Scores::kill_from_afar(*this, row);
    }
    if (UNLIKELY(ents_.sleeping(row))) {  // "if (isSleeping()) stopSleeping()" (of who lies in no bed that is nothing: a fox)
        const entity::Handle dies = ents_.handle(row);
        get_up(row);
        if ((row = ents_.resolve(dies)) == kNone) return;
    }
    if (UNLIKELY(mob_uses(row)))  // "stopUsingItem()"
        if (ai::Mind* const m = mind_of(ents_.slot[row])) mob_stop_using(row, *m);
    // "if (!level().isClientSide() && hasCustomName()) LOGGER.info("Named entity {} died: {}", this, getCombatTracker()
    // .getDeathMessage().getString())"
    if (UNLIKELY(has_custom_name(row)))
        LOG_INFO("Named entity %s died: %s", log_name(row).c_str(), death_message(row).plain().c_str());
    // handleKillingBlow: "this.dead = true" - and a dragon's own, which is not dead for it (server/end/dragon.cpp).
    if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon))
        dragon_dying(row);
    else
        vitals_of(row).dead = true;
    // dropAllDeathLoot: what its table gives, what it wore - and, last, its experience. (All of
    // them entities: the row is found again after each.)
    const entity::Handle self = ents_.handle(row);
    // "if (sourceEntity == null || sourceEntity.killedEntity(serverLevel, this, source)) {...}", first: who did it may give
    // something of its own (a charged creeper: the head - server/mobs/mob_monsters.cpp), or make something else of the
    // dead (a zombie, of a villager): then there is nobody left to drop anything, or to be seen to fall over.
    if (!killed_entity(row, source)) return;
    if ((row = ents_.resolve(self)) == kNone) return;
    // "gameEvent(GameEvent.ENTITY_DIE)", before any of the rest: a sculk catalyst that hears it takes the
    // experience (LivingEntity.skipDropExperience; server/blocks/sculk.cpp).
    game_event_of(gen::game_event::kEntityDie, row);
    if ((row = ents_.resolve(self)) == kNone) return;
    const bool consumed = vitals_of(row).experience_taken;
    if (const auto fn = hooks_of(ents_.type[row]).drops_first; UNLIKELY(fn != nullptr)) {
        fn(*this, row, source);
        if ((row = ents_.resolve(self)) == kNone) return;
    }
    drop_death_loot(row, source);
    if ((row = ents_.resolve(self)) == kNone) return;
    if (UNLIKELY(entity::is_horse(ents_.type[row]))) {  // AbstractHorse.dropEquipment: what it carries (mob_horse.cpp)
        horse_drops(row);
        if ((row = ents_.resolve(self)) == kNone) return;
    }
    if (const auto fn = hooks_of(ents_.type[row]).drops; UNLIKELY(fn != nullptr)) {
        fn(*this, row, source);
        if ((row = ents_.resolve(self)) == kNone) return;
    }
    if (!consumed) drop_experience(row, source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause));
    if ((row = ents_.resolve(self)) == kNone) return;
    if (credited != 0) create_wither_rose(row, ents_.resolve(credited));
    if ((row = ents_.resolve(self)) == kNone) return;
    entity_event(row, cb::EntityEvent::kDeath);
    ents_.set_pose(row, pose::kDying);
}

// LivingEntity.tickDeath, its twentieth tick: a puff, and "remove(RemovalReason.KILLED)". False: the entity
// is gone (a player's row stays: it is out of the level, not out of the game - Game::player_gone). `row` is
// where it is afterwards: what its effects made are entities.
bool Game::end_death(u32& row) {
    entity_event(row, cb::EntityEvent::kPoof);
    if (row >= players_.size()) {
        remove_entity(ents_.slot[row], false, true);
        return false;
    }
    // Its effects hear of the removal first (triggerOnDeathMobEffects) - and what they do may make entities.
    const entity::Handle self = ents_.handle(row);
    effects_of_the_dead(row, true);
    if ((row = ents_.resolve(self)) == kNone) return false;
    player_gone(row);
    return true;
}

// Whether a player's death has run its twenty ticks.
bool Game::death_over(u32 pi) const {
    const u32 slot = ents_.slot[pi];
    return players_[pi].dead && slot < movers_.size() && movers_[slot].vitals.death_time >= entity::kDeathDuration;
}

// LivingEntity.baseTick, the end of it: the flinch and the cooldown run down, what is dead dies
// on (tickDeath: twenty ticks, a puff, gone), a player's hit is forgotten. False: the entity is
// gone. (A player's cooldown is ServerPlayer.tick's; and one that is dead is taken out of the
// level, not out of the game: Game::player_gone.)
bool Game::tick_vitals(u32 row) {
    const bool player = row < players_.size();
    entity::Vitals& v = vitals_of(row);
    if (v.hurt_time > 0) --v.hurt_time;
    if (v.cooldown > 0 && !player) --v.cooldown;
    if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon)) {  // EnderDragon.tickDeath, ten seconds of it
        if (dead_or_dying(row) && !dragon_tick_death(row)) return false;
    } else if (UNLIKELY(heart_bound(row)) && ents_.creaking(row, entity::creaking::kTearingDown)) {
        // Creaking.tickDeath, of one that falls to pieces with its heart: "if (++deathTime > 45 && !isRemoved()) tearDown()".
        if (dead_or_dying(row) && ++v.death_time > kTwitchTicks) {
            creaking_tear_down(row);
            return false;
        }
    } else if (dead_or_dying(row) && v.death_time < entity::kDeathDuration && ++v.death_time == entity::kDeathDuration) {
        // A player that a command sent to another dimension in this loop is there already, to vanilla: its
        // death ends where it arrives (Game::arrive), or here if it does not go after all (leave_marked).
        const bool on_its_way = player && (dirty_[row] & kLeaving);
        if (!on_its_way && !end_death(row)) return false;
    }
    entity::Vitals& now = vitals_of(row);  // (what it dropped made entities: the Movers may have moved)
    if (now.by_player_time > 0)
        --now.by_player_time;
    else
        now.by_player = {};
    // LivingEntity.tick: the arrows in it fall out one by one, the sooner the more there are -
    // "if (removeArrowTime <= 0) removeArrowTime = 20 * (30 - arrowCount); if (--removeArrowTime <= 0) setArrowCount(arrowCount -
    // 1)".
    if (UNLIKELY(now.arrows > 0)) {
        if (now.arrow_time <= 0) now.arrow_time = static_cast<i16>(20 * (30 - static_cast<i32>(now.arrows)));
        if (--now.arrow_time <= 0) ents_.set_arrow_count(row, --now.arrows);
    }
    // ...and the stings of bees, by the same rule (removeStingerTime).
    if (UNLIKELY(now.stingers > 0)) {
        if (now.stinger_time <= 0) now.stinger_time = static_cast<i16>(20 * (30 - static_cast<i32>(now.stingers)));
        if (--now.stinger_time <= 0) ents_.set_stinger_count(row, --now.stingers);
    }
    return true;
}

// ---------------------------------------------------------------------------- what a tick does to it

// FellFromLocation, as Player::CombatEntry::location and Player::climbed keep it (0: none).
constexpr u8 kFallWater = 1, kFallLadder = 2, kFallVines = 3, kFallWeepingVines = 4, kFallTwistingVines = 5, kFallScaffolding = 6,
             kFallOtherClimbable = 7;

// LivingEntity.causeFallDamage: a fall of so far hurts by the blocks past what is safe
// (calculateFallDamage), with the thud of its kind - a small one, or a big one for more than
// four points - and with the sound of the block it fell on (playBlockFallSound). True: it hurts - whether that hurt anybody or
// not.
bool Game::cause_fall_damage(u32 row, double distance, float modifier, u32 type) {
    const u32 kind = ents_.type[row], slot = ents_.slot[row];
    const dmg::Entity& e = dmg::kEntity[kind];
    if (UNLIKELY(kind == entity_type::kTntMinecart) && tnt_cart_fell(row, distance)) return false;  // MinecartTNT.causeFallDamage
    if (const auto fn = hooks_of(kind).fell; UNLIKELY(fn != nullptr) && !fn(*this, row, distance)) return false;
    if (UNLIKELY(kind == entity_type::kCreeper))
        creeper_fell(row, distance);  // Creeper.causeFallDamage: its fuse is shorter for it
    if (e.flags & dmg::kFallImmune) return false;
    if (UNLIKELY(entity::is_horse(kind))) return horse_fell(row, distance, modifier, type);  // AbstractHorse.causeFallDamage
    // Entity.causeFallDamage: who sits on it falls as far, and is hurt first - which of what does not live, a cart, is all.
    if (UNLIKELY(ents_.mounted(row))) {
        const entity::Handle self = ents_.handle(row);
        fall_to_passengers(row, distance, modifier, type);
        if ((row = ents_.resolve(self)) == kNone) return false;
    }
    if (UNLIKELY(!living(row))) return false;
    // Player.causeFallDamage: "if (abilities.mayfly) return false" - not even the thud.
    if (row < players_.size() && (players_[row].abilities().flags & Abilities::kMayFly)) return false;
    // ..."if (fallDistance >= 2.0) awardStat(Stats.FALL_ONE_CM, (int) Math.round(fallDistance * 100.0))": whatever comes of it.
    if (row < players_.size() && distance >= 2.0) award_stat(row, stat::gen::kFallOneCm, stat::hundredths(distance));
    // LivingEntity.causeFallDamage: under an impulse - a mace's blow, a burst of wind - a fall counts
    // from where that was, and one that ends above it not at all.
    if (row < players_.size() && UNLIKELY(players_[row].impulse)) {
        distance = std::min(distance, players_[row].impulse_y - ents_.y[row]);
        if (distance <= 0.0)
            reset_impulse(row);
        else
            try_reset_impulse(row);
    }
    i32 damage = entity::fall_damage(distance, modifier, ents_.attrs.value(slot, attr::kSafeFallDistance),
                                     ents_.attrs.value(slot, attr::kFallDamageMultiplier));
    // Goat.calculateFallDamage: "super.calculateFallDamage(fallDistance, damageModifier) - 10"; Frog's: "... - 5"
    if (UNLIKELY(kind == entity_type::kGoat)) damage = java_sub(damage, 10);
    if (UNLIKELY(kind == entity_type::kFrog)) damage = java_sub(damage, 5);
    if (damage <= 0) return false;
    if (row < players_.size()) reset_impulse(row);
    const entity::Cold* cold = ents_.cold(row);
    if (!(cold && (cold->bits & entity::cold::kSilent))) {
        const u32 but = row < players_.size() ? row : kNone;  // (Player.playSound: its own client makes its own)
        const u32 source = sound_source(row);
        play_sound(damage > 4 ? e.fall_big : e.fall_small, source, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f, but);
        play_block_fall_sound(row, but);
    }
    hurt(row, entity::damage_of(type), static_cast<float>(damage));
    return true;
}

// LivingEntity.playBlockFallSound: the block under it, as that sounds when it is landed on. (Of what is silent, nothing:
// its callers ask.) `but`: the player whose own client makes the sound.
void Game::play_block_fall_sound(u32 row, u32 but) {
    const world::BlockState under =
        world_.block(floor_int(ents_.x[row]), floor_int(ents_.y[row] - 0.20000000298023224), floor_int(ents_.z[row]));
    if (world::is_air(under)) return;
    const world::BlockSounds& on = world::sounds_of(under);
    play_sound(on.fall, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], on.volume * 0.5f, on.pitch * 0.75f, but);
}

// Block.fallOn, of the block `state` and what lives: what the block makes of the fall.
// LivingEntity.checkFallDamage, ahead of Block.fallOn: who comes down harder than it may without harm throws up chips of what it
// comes down on - from under its middle, or from the side of the block that is nearest to that, where another holds it up.
void Game::raise_dust(u32 row, world::BlockState on, BlockPos at, double fell) {
    // calculateFallPower: "fallDistance + 1.0E-6 - getAttributeValue(SAFE_FALL_DISTANCE)"
    const double power =
        static_cast<double>(floor_int(fell + 1.0E-6 - ents_.attrs.value(ents_.slot[row], attr::kSafeFallDistance)));
    if (LIKELY(!(power > 0.0)) || world::is_air(on)) return;
    double x = ents_.x[row], z = ents_.z[row];
    const double y = ents_.y[row];
    if (at.x != floor_int(x) || at.z != floor_int(z)) {
        const double dx = x - at.x - 0.5, dz = z - at.z - 0.5;
        const double most = std::max(std::fabs(dx), std::fabs(dz));
        x = at.x + 0.5 + dx / most * 0.5, z = at.z + 0.5 + dz / most * 0.5;
    }
    const double scale = std::min(0.20000000298023224 + power / 15.0, 2.5);
    send_particles(gen::particle::kBlock, x, y, z, static_cast<i32>(150.0 * scale), 0.0, 0.0, 0.0, 0.15000000596046448, 0, on);
}

void Game::fall_on(u32 row, world::BlockState state, BlockPos at, double distance, bool carefully) {
    const gp::Material& on = gp::kMaterials[gp::kState[state] >> gp::kMaterialShift];
    // ShelfMushroomBlock.bounceOn: what comes down on it and is thrown up again is heard to. (Vanilla tells the
    // block where the fall is turned round, Entity.restituteMovementAfterCollisions: here it is told of the
    // landing, which is the same moment for what lives and does not sneak.)
    if (UNLIKELY(on.flags & gp::kBounceTold) && !carefully)
        play_sound(gen::sound::kBlockShelfMushroomBounce, cb::Sound::kSourceBlocks, at.x + 0.5, at.y + 0.5, at.z + 0.5, 1.0f,
                   1.0f);
    switch (on.fall) {
        case gp::kFallFarmland: {  // FarmlandBlock.fallOn: dirt again under what is large enough, then Block's
            const entity::Handle self = ents_.handle(row);
            trample(row, at, distance);
            if ((row = ents_.resolve(self)) == kNone) return;
            cause_fall_damage(row, distance * static_cast<double>(1.0f - on.fall_reduction), 1.0f, dmg::kFall);
            break;
        }
        case gp::kFallTurtleEgg: {  // TurtleEggBlock.fallOn: an egg may break under what is no zombie, then Block's
            // ("if (!(entity instanceof Zombie))")
            if (!std::binary_search(std::begin(gen::mobs::kZombies), std::end(gen::mobs::kZombies), ents_.type[row]))
                trample_egg(row, at, 3);
            cause_fall_damage(row, distance * static_cast<double>(1.0f - on.fall_reduction), 1.0f, dmg::kFall);
            break;
        }
        case gp::kFallHay: cause_fall_damage(row, distance, 0.2f, dmg::kFall); break;
        case gp::kFallHoney: {
            // HoneyBlock.fallOn: the slide first, and of a fall that hurts the block's own sound behind it - which
            // playBlockFallSound has made once already.
            const auto heard = [&](u32 sound, float volume, float pitch) {  // Entity.playSound; Player's: to all but itself
                const bool player = row < players_.size();
                const entity::Cold* cold = ents_.cold(row);
                if (player || !(cold && (cold->bits & entity::cold::kSilent)))
                    play_sound(sound, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], volume, pitch,
                               player ? row : kNone);
            };
            heard(gen::sound::kBlockHoneyBlockSlide, 1.0f, 1.0f);
            entity_event(row, kEventHoneyFall);
            const entity::Handle self = ents_.handle(row);
            if (!cause_fall_damage(row, distance, 0.2f, dmg::kFall) || (row = ents_.resolve(self)) == kNone) break;
            const world::BlockSounds& its = world::sounds_of(state);
            heard(its.fall, its.volume * 0.5f, its.pitch * 0.75f);
            break;
        }
        case gp::kFallSlime:  // "if (!entity.isSuppressingBounce()) entity.causeFallDamage(fallDistance, 0.0f, fall())"
            // (Of everybody: it hurts nobody, but a horse and a breeze are heard to land, a creeper's fuse is shorter for it, a
            // cart of TNT goes off - and who rides falls as far.)
            if (!carefully) cause_fall_damage(row, distance, 0.0f, dmg::kFall);
            break;
        case gp::kFallStalagmite: cause_fall_damage(row, distance + 2.5, 2.0f, dmg::kStalagmite); break;
        case gp::kFallPowderSnow: {  // no hurt: the thud alone
            const dmg::Entity& e = dmg::kEntity[ents_.type[row]];
            const entity::Cold* cold = ents_.cold(row);
            if (distance >= 4.0 && !(cold && (cold->bits & entity::cold::kSilent)))
                play_sound(distance < 7.0 ? e.fall_small : e.fall_big, sound_source(row), ents_.x[row], ents_.y[row],
                           ents_.z[row], 1.0f, 1.0f, row < players_.size() ? row : kNone);
            break;
        }
        default:  // Block.fallOn: "fallDistance * (double)(1.0f - getFallDistanceReduction())"
            cause_fall_damage(row, distance * static_cast<double>(1.0f - on.fall_reduction), 1.0f, dmg::kFall);
    }
}

// LivingEntity.canBreatheUnderwater: "is(EntityTypeTags.CAN_BREATHE_UNDER_WATER)" - of a happy ghast "if (isBaby()) return
// true" before it, and of a class that goes by what is in it its own (ClassHooks::breathes_water: a sulfur cube's).
bool Game::breathes_water(u32 row) const {
    const dmg::Entity& says = dmg::kEntity[ents_.type[row]];
    if ((says.flags & dmg::kBreathesWater) || (UNLIKELY(says.young_breathe) && age_of(row) < 0)) return true;
    const auto fn = hooks_of(ents_.type[row]).breathes_water;
    return UNLIKELY(fn != nullptr) && fn(*this, row);
}

// LivingEntity.baseTick, the breath it holds: with its eyes in water (and no bubble column
// there) what cannot breathe it loses a point of air a tick - by its oxygen_bonus, not every
// tick - and twenty ticks after the last is gone it is hurt, and has none again; out of it, and
// for what breathes water in it too, four points come back a tick.
void Game::breathe(u32 row, bool eyes_in_water, double eye_y) {
    const i32 most = ents_.max_air(row);
    i32 air = ents_.air(row);
    if (eyes_in_water && world::block_of(world_.block(floor_int(ents_.x[row]), floor_int(eye_y), floor_int(ents_.z[row]))) ==
                             world::block_of(static_cast<world::BlockState>(gen::block::kBubbleColumn)))
        eyes_in_water = false;
    const bool player = row < players_.size();
    const u32 slot = ents_.slot[row];
    // Out of the water - or in it, if it is what cannot drown: what breathes water, what an effect
    // lets (MobEffectUtil.hasWaterBreathing: water breathing, conduit power, the breath of the
    // nautilus), a player nothing hurts - its air comes back: increaseAirSupply. Unless the breath
    // of the nautilus is all that keeps it (shouldEffectsRefillAirsupply): then its air stays as it is.
    const u64 effects = ents_.effects.mask(slot);
    const bool breath = (effects >> fx::kBreathOfTheNautilus) & 1;
    const bool gills = ((effects >> fx::kWaterBreathing) | (effects >> fx::kConduitPower)) & 1;
    if (!eyes_in_water || breathes_water(row) || breath || gills ||
        (player && (players_[row].abilities().flags & Abilities::kInvulnerable))) {
        if (UNLIKELY(eyes_in_water && breath && !gills)) return;
        // increaseAirSupply - a dolphin's: "return getMaxAirSupply()".
        const bool at_once = UNLIKELY(dmg::kEntity[ents_.type[row]].gills == dmg::kLungsAtOnce);
        if (air < most) ents_.set_air(row, at_once ? most : std::min(air + 4, most));
        return;
    }
    // decreaseAirSupply - an iron golem's is "return currentSupply" (kKeepsAir), and asks no attribute.
    if (LIKELY(!(dmg::kEntity[ents_.type[row]].flags & dmg::kKeepsAir))) {
        // "getAttribute(OXYGEN_BONUS)": asked for, the instance is one it has from now on (and is told of).
        double bonus = 0.0;
        if (ents_.attrs.has(slot, attr::kOxygenBonus)) {
            if (!((ents_.attrs.touched(slot) >> attr::kOxygenBonus) & 1))
                change_attribute(row, attr::kOxygenBonus, [](entity::Attributes& at, u32 s) { at.touch(s, attr::kOxygenBonus); });
            bonus = ents_.attrs.value(slot, attr::kOxygenBonus);
        }
        if (!(bonus > 0.0) || random_double() < 1.0 / (bonus + 1.0)) air = java_sub(air, 1);
    }
    ents_.set_air(row, air);
    if (air <= -20) {  // shouldTakeDrowningDamage
        ents_.set_air(row, 0);
        entity_event(row, cb::EntityEvent::kDrownParticles);
        hurt(row, entity::damage_of(dmg::kDrown), 2.0f);
    }
}

// handleAirSupply(level, preTickAirSupply), behind all of LivingEntity.baseTick, of what breathes water (gen_damage.GILLS): while
// it lives and is out of it - an axolotl: of the rain too - it has a point less than `before` that tick, whatever that gave
// back, and is hurt by two where that is twenty below nought; else it has all its air. (A fish's and a squid's is of one with
// NoAI as well.) False: it is gone.
bool Game::gasp(u32 row, i32 before, bool dry) {
    const u8 gills = dmg::kEntity[ents_.type[row]].gills;
    const bool by_drying = gills != dmg::kGillsWater;
    if (UNLIKELY(by_drying && no_ai(row))) return true;
    if (!dry || !alive(row)) {
        ents_.set_air(row, ents_.max_air(row));  // ("setAirSupply(300)", of what has 300 at the most, or getMaxAirSupply())
        return true;
    }
    const i32 air = java_sub(before, 1);
    ents_.set_air(row, air);
    if (LIKELY(air > -20)) return true;  // shouldTakeDrowningDamage
    ents_.set_air(row, 0);
    const entity::Handle self = ents_.handle(row);
    hurt(row, entity::damage_of(by_drying ? dmg::kDryOut : dmg::kDrown), 2.0f);
    return ents_.resolve(self) != kNone;
}

// What a tick of physics said of a living entity's health (phys::Body::hurts, landed; what the
// fire and the lava took), taken - in the order vanilla's tick deals them out, which is the
// order the cooldown counts them in. First Entity.baseTick (the fire it is on, the void), LivingEntity's
// (a wall, its breath), the counters of its hits, its effects. False: it is gone (its death is over, or it was what breaks).
bool Game::tick_base_health(u32 row, u8 hurts, bool burned, double eye_y) {
    const entity::Handle self = ents_.handle(row);
    // A hit may be the end of what breaks of one (an armor stand): then there is no entity to go on with.
    const auto strike = [&](u32 type, float amount) {
        hurt(row, entity::damage_of(type), amount);
        row = ents_.resolve(self);
        return row != kNone;
    };
    const i32 air_before = ents_.air(row);  // (WaterAnimal.baseTick: "int airSupply = getAirSupply()", before super's)
    if (burned && !strike(dmg::kOnFire, 1.0f)) return false;
    if ((hurts & phys::kHurtBelowWorld) && !strike(dmg::kOutOfWorld, 4.0f)) return false;
    if (alive(row)) {
        // (LivingEntity.isInWall: "!isSleeping() && super.isInWall()". Of a player that sleeps the bed says so.)
        if (UNLIKELY(hurts & phys::kHurtInWall) && LIKELY(!sleeping(row))) {
            if (!strike(dmg::kInWall, 1.0f)) return false;
        } else if (row < players_.size()) {  // "else if (isPlayer && !level.getWorldBorder().isWithinBounds(getBoundingBox()))"
            if (const float hurt = border_hurts(row); UNLIKELY(hurt > 0.0f) && !strike(dmg::kOutsideBorder, hurt)) return false;
        }
        breathe(row, (hurts & phys::kEyesInWater) != 0, eye_y);
    }
    if (const entity::Vitals& v = vitals_of(row); (!v.at_rest() || dead_or_dying(row)) && !tick_vitals(row)) return false;
    // ...and, last of LivingEntity.baseTick, its effects (tickEffects): what poisons it poisons it
    // after the fire, the wall and the water had their turn at the cooldown, and before the fall.
    if (UNLIKELY(ents_.effects.any(ents_.slot[row])) && !tick_effects(row)) return false;
    if (const u8 gills = dmg::kEntity[ents_.type[row]].gills; LIKELY(gills == dmg::kGillsNone || gills == dmg::kLungsAtOnce))
        return true;
    return (row = ents_.resolve(self)) != kNone && gasp(row, air_before, (hurts & phys::kDry) != 0);
}

// ...and then aiStep's, applyEffectsFromBlocks: the block it stands on, the blocks it is in, lava, and then the fall. `based`:
// the base tick's part has been taken already.
bool Game::tick_health(u32 row, phys::Body& body, Burnt burnt, double eye_y, bool carefully, bool based) {
    const u8 hurts = body.hurts;
    const bool landed = body.landed;
    const world::BlockState landed_on = body.landed_on;
    const BlockPos landed_at{body.landed_at[0], body.landed_at[1], body.landed_at[2]};
    // (Twice, of one that a piston set down before its own tick: phys::Body::landed_before.)
    const double landings[2] = {std::exchange(body.landed_before, 0.0), body.landed_distance};
    const u32 freezes = body.freezes;
    const bool in_powder_snow = body.in_powder_snow, ignited = body.ignited;
    const bool stepped = body.stepped;
    const BlockPos stepped_at{body.stepped_at[0], body.stepped_at[1], body.stepped_at[2]};
    body.stepped = false;
    body.hurts = 0, body.landed = false;
    body.freezes = 0, body.ignited = false;
    // (Once its blocks have had their turn `body` is not touched again: what melts may drop what lay on it, and a hit may make
    // entities - which moves the Movers.) Powder snow, a cauldron: what burns in it melts it, takes a level of it - while it
    // lives (Entity.checkInsideBlocks: "if (!this.isAlive()) return false").
    if (UNLIKELY(body.melted)) {
        if (alive(row))
            melt_all(body, row);
        else
            body.melted = 0;
    }
    const entity::Handle self = ents_.handle(row);
    const auto strike = [&](u32 type, float amount) {
        hurt(row, entity::damage_of(type), amount);
        row = ents_.resolve(self);
        return row != kNone;
    };
    if (LIKELY(!based)) {
        if (!tick_base_health(row, hurts, burnt.burned, eye_y)) return false;
        if ((row = ents_.resolve(self)) == kNone) return false;
    }
    // Entity.move ends with its step (applyMovementEmissionAndPlaySound): before anything the blocks do.
    if (phys::Body& now = movers_[ents_.slot[row]].body; now.heard) play_step(row, now);
    if (UNLIKELY(stepped)) stepped_on(row, stepped_at, carefully || steps_carefully(row));
    if ((hurts & phys::kHurtHotFloor) && !strike(dmg::kHotFloor, 1.0f)) return false;
    if ((hurts & phys::kHurtCactus) && !strike(dmg::kCactus, 1.0f)) return false;
    if ((hurts & phys::kHurtBerries) && !strike(dmg::kSweetBerryBush, 1.0f)) return false;
    // WitherRoseBlock.entityInside: where the game is not peaceful, what the wither can hurt withers - two
    // seconds of it ("new MobEffectInstance(MobEffects.WITHER, 40)").
    if (UNLIKELY(hurts & phys::kInWitherRose) && difficulty_ != Difficulty::kPeaceful &&
        !invulnerable_to(row, entity::damage_of(dmg::kWither))) {
        add_effect(row, entity::Effect{40, static_cast<u8>(fx::kWither), 0});
        if ((row = ents_.resolve(self)) == kNone) return false;
    }
    // BaseFireBlock.entityInside: burnt behind being lit, once a block of fire - by one point, by two in soul
    // fire. (Before the lava of the same step, as InsideBlockEffectType has them; a step that came after one
    // with lava in it is dealt before that all the same - which hit of the two the cooldown lets through is
    // the same either way, the larger.)
    for (u32 i = 0; i < burnt.fire; ++i)
        if (!strike(dmg::kInFire, burnt.fire_damage(i))) return false;
    for (u32 i = 0; i < burnt.lava; ++i) {  // Entity.lavaHurt, once a cell: a hit that lands is heard
        // (A squid that nobody hurt says that it was not, and may have died of it: Squid.hurtServer.)
        const bool was_hurt = hurt(row, entity::damage_of(dmg::kLava), 4.0f);
        if ((row = ents_.resolve(self)) == kNone) return false;
        if (!was_hurt) continue;
        const entity::Cold* cold = ents_.cold(row);
        if (!(cold && (cold->bits & entity::cold::kSilent)))
            play_sound(gen::sound::kEntityGenericBurn, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 0.4f,
                       2.0f + random_float() * 0.4f);
    }
    // Then the fall that its way of this tick ended (updateFallDistanceAndCheckFallDamage).
    if (landed) {
        if (UNLIKELY(movers_[ents_.slot[row]].boots)) {  // LivingEntity.checkFallDamage: "onChangedBlock(level, pos)"
            run_boots(row);
            if ((row = ents_.resolve(self)) == kNone) return false;
        }
        if (UNLIKELY(ents_.type[row] == entity_type::kSulfurCube)) {  // (...as SulfurCube has it)
            SulfurCubeCode::lands(*this, row);
            if ((row = ents_.resolve(self)) == kNone) return false;
        }
        for (const double fell : landings) {
            if (!(fell > 0.0)) continue;
            raise_dust(row, landed_on, landed_at, fell);
            fall_on(row, landed_on, landed_at, fell, carefully);
            if ((row = ents_.resolve(self)) == kNone) return false;
        }
    }
    // ...and at the end the hiss of a fire that a block or the rain put out, or of a frost that one of them ended: "wasFreezing
    // && !isFreezing()" - once, be it both.
    if (phys::Body& now = movers_[ents_.slot[row]].body; UNLIKELY(now.extinguished || (ignited && ents_.frozen(row) > 0)))
        hiss(row, now);
    if (UNLIKELY(freezes || ignited || ents_.frozen(row) != 0)) {  // (below nought by a tag: "Math.max(0, ticksFrozen - 2)" too)
        tick_frost(row, freezes, in_powder_snow, ignited);
        if ((row = ents_.resolve(self)) == kNone) return false;
    }
    return true;
}

// LivingEntity.canFreeze: not what its type keeps warm (Entity.canFreeze: #immune_to_freezing,
// and the classes that say so), not a spectator, not in anything of #freeze_immune_wearables. (Nor what is on fire: Entity's too.
// Who asks this asks that beside it.)
bool Game::can_freeze(u32 row) const {
    if (dmg::kEntity[ents_.type[row]].flags & dmg::kFreezeImmune) return false;
    if (const auto fn = hooks_of(ents_.type[row]).freezes; UNLIKELY(fn != nullptr) && !fn(*this, row)) return false;
    const auto warm = [](const ItemStack& stack) {
        return !stack.empty() && gen::tag::has(dmg::kFreezeImmuneWearables, stack.item());
    };
    namespace eq = item::equip;  // EquipmentSlotGroup.ARMOR
    if (row < players_.size()) {
        const Player& p = players_[row];
        if (p.spectator()) return false;
        const Inventory& inv = p.menu.inv;
        return !(warm(inv.items[inv::kHead]) || warm(inv.items[inv::kChest]) || warm(inv.items[inv::kLegs]) ||
                 warm(inv.items[inv::kFeet]) || warm(inv.items[inv::kBody]));
    }
    const entity::Cold* c = ents_.cold(row);
    return !(c && (warm(c->worn[eq::kHead]) || warm(c->worn[eq::kChest]) || warm(c->worn[eq::kLegs]) ||
                   warm(c->worn[eq::kFeet]) || warm(c->worn[eq::kBody])));
}

// Entity.freezeForTicks: "if (canFreeze()) setTicksFrozen(Math.min(getTicksRequiredToFreeze(), getTicksFrozen() +
// numberOfTicks))" - of the effect `freezing`, a tick each tick, in Entity.baseTick.
void Game::freeze_for_ticks(u32 row, i32 ticks) {
    if (on_fire(row) || !can_freeze(row)) return;
    ents_.set_frozen(row, std::min(kTicksToFreeze, java_add(ents_.frozen(row), ticks)));
}

// Frost (LivingEntity.aiStep, behind applyEffectsFromBlocks): every step of this tick's way that
// was in powder snow froze it a tick more (InsideBlockEffectType.FREEZE), up to the hundred and
// forty it takes, but for one that it found on fire (phys::flush); out of the snow and not under the effect
// `freezing` - or kept warm, or on fire - two ticks thaw; a fire that is lit ends it
// (Entity.igniteForTicks: clearFreeze). It is slowed by how frozen it is, and once it is frozen
// through it is hurt every fortieth tick of its life, the more under that effect. (Only the snow holds it to a hundred and
// forty: what a tag says beyond that thaws from there.)
void Game::tick_frost(u32 row, u32 freezes, bool in_powder_snow, bool ignited) {
    bool can = can_freeze(row);
    i32 frozen = ents_.frozen(row);
    if (can)  // freezeForTicks(1), once a step
        for (u32 i = 0; i < freezes; ++i) frozen = std::min(kTicksToFreeze, java_add(frozen, 1));
    if (ignited) frozen = 0;
    can = can && !on_fire(row);
    const bool effect = ents_.effects.has(ents_.slot[row], fx::kFreezing);
    if (!can || !(in_powder_snow || effect)) frozen = std::max(0, java_sub(frozen, 2));
    ents_.set_frozen(row, frozen);
    frost_speed(row);
    if (tick_count(row) % 40 == 0 && frozen >= kTicksToFreeze && can)
        hurt(row, entity::damage_of(dmg::kFreeze), effect ? 1.5f : 1.0f);  // (FreezingMobEffect.DAMAGE_VALUE)
}

// The same for what lives and has no tick here: looked at when the entities tick, for as long
// as there is something to count.
// (count_vitals_apart: something of `row` began to count, or it died - and neither was so before: else it is among them.)
void Game::count_vitals_apart(u32 row) {
    const u32 slot = ents_.slot[row];
    if (slot < movers_.size() && movers_[slot].kind == gp::kMoverNone) vitals_pending_.push_back(ents_.handle(row));
}
void Game::tick_untickable_vitals() {
    if (LIKELY(vitals_pending_.empty())) return;
    usize kept = 0;
    for (usize i = 0; i < vitals_pending_.size(); ++i) {
        const u32 row = ents_.resolve(vitals_pending_[i]);
        if (row == kNone) continue;
        // (Where its chunk does not tick it waits, as everything does there: passed_by.)
        if (LIKELY(ticks_where_it_is(row)) && !tick_vitals(row)) continue;
        if (!vitals_of(row).at_rest() || dead_or_dying(row)) vitals_pending_[kept++] = vitals_pending_[i];
    }
    vitals_pending_.resize(kept);
}

// ---------------------------------------------------------------------------- a player's death

// CombatTracker.recordDamage: the entry of a hit that `row` took.
Game::Player::CombatEntry Game::combat_entry(u32 row, const DamageSource& source, float damage) const {
    const auto handle = [&](u32 slot) -> entity::Handle {
        const u32 who = slot == entity::kNoEntity ? kNone : ents_.by_slot(slot);
        return who == kNone ? 0 : ents_.handle(who);
    };
    // FellFromLocation.getCurrentFellFromLocation: what it last climbed, or else the water it is in.
    // (Of a mob what it climbed is not known: it is in the water, or nowhere to speak of.)
    const phys::Body& body = movers_[ents_.slot[row]].body;
    const u8 climbed = row < players_.size() ? players_[row].climbed : u8{0};
    return {source.type,
            handle(source.cause),
            handle(source.direct),
            damage,
            static_cast<float>(body.fall_distance),
            climbed         ? climbed
            : body.in_water ? kFallWater
                            : u8{0}};
}

void Game::record_damage(u32 pi, const DamageSource& source, float damage) {
    recheck_combat(pi);
    Player& p = players_[pi];
    p.combat.push_back(combat_entry(pi, source, damage));
    p.last_damage_tick = tick_count(pi);
    p.taking_damage = true;
    // shouldEnterCombat: something alive did it.
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (!p.in_combat && alive(pi) && by != kNone && living(by)) {
        p.in_combat = true;
        p.combat_start_tick = p.combat_end_tick = p.last_damage_tick;
        send(pi, cb::PlayerCombatEnter{});
    }
}

// ...of what may be somebody's, or has a name by now. (recheckStatus, which LivingEntity.tick asks with every twentieth tick, is
// asked here alone: what was over by then is over now, and nobody reads the hits but its death, which comes of one.)
void Game::record_fight(u32 row, const DamageSource& source, float damage) {
    Fight& f = fights_.make(ents_.slot[row]);
    const i32 now = tick_count(row);
    if (!f.hits.empty() && java_sub(now, f.last_damage_tick) > (f.in_combat ? 300 : 100)) f.hits.clear(), f.in_combat = false;
    f.hits.push_back(combat_entry(row, source, damage));
    f.last_damage_tick = now;
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    f.in_combat |= alive(row) && by != kNone && living(by);  // shouldEnterCombat
}

// CombatTracker.recheckStatus: a fight is over a while after the last hit - or with a death. In its own ticks (tickCount),
// and asked with every twentieth of them (tick_player_health), before another hit and as it dies.
void Game::recheck_combat(u32 pi) {
    Player& p = players_[pi];
    if (!p.taking_damage) return;
    const i32 reset = p.in_combat ? 300 : 100, now = tick_count(pi);
    if (alive(pi) && java_sub(now, p.last_damage_tick) <= reset) return;
    const bool was = p.in_combat;
    p.taking_damage = p.in_combat = false;
    p.combat_end_tick = now;
    if (was) send(pi, cb::PlayerCombatEnd{static_cast<u32>(java_sub(p.combat_end_tick, p.combat_start_tick))});
    p.combat.clear();
}

// CombatTracker.getDeathMessage, of a player or of whoever has a Fight.
Text Game::death_message(u32 row) {
    static const std::vector<Player::CombatEntry> kUnhurt;
    const Fight* const fight = row < players_.size() ? nullptr : fights_.find(ents_.slot[row]);
    const std::vector<Player::CombatEntry>& combat = row < players_.size() ? players_[row].combat : fight ? fight->hits : kUnhurt;
    const Text victim = display_name(row);
    if (combat.empty()) return tr("death.attack.generic").arg(victim);
    using Entry = Player::CombatEntry;
    const auto tagged = [](const Entry& e, u64 tag) { return (dmg::kTypes[e.type].tags & tag) != 0; };
    const auto row_of = [&](entity::Handle h) { return h ? ents_.resolve(h) : kNone; };
    const Entry& killing = combat.back();
    const dmg::Type& type = dmg::kTypes[killing.type];
    // getMostSignificantFall: the hit before the furthest fall - or, where none was far enough,
    // the hardest hit taken in water.
    const Entry* knocked_off = nullptr;
    {
        const Entry *result = nullptr, *alternative = nullptr;
        float alt_damage = 0.0f, best_fall = 0.0f;
        for (usize i = 0; i < combat.size(); ++i) {
            const Entry& entry = combat[i];
            const bool fake_fall = tagged(entry, dmg::kTagAlwaysMostSignificantFall);
            const float fall = fake_fall ? std::numeric_limits<float>::max() : entry.fall_distance;
            if ((tagged(entry, dmg::kTagIsFall) || fake_fall) && fall > 0.0f && (result == nullptr || fall > best_fall)) {
                result = i > 0 ? &combat[i - 1] : &entry;
                best_fall = fall;
            }
            if (entry.location && (alternative == nullptr || entry.damage > alt_damage)) {
                alternative = &entry;
                alt_damage = entry.damage;
            }
        }
        if (best_fall > 5.0f && result != nullptr)
            knocked_off = result;
        else if (alt_damage > 5.0f && alternative != nullptr)
            knocked_off = alternative;
    }
    if (type.death_message == dmg::kMessageFallVariants && knocked_off != nullptr) {  // getFallMessage
        if (tagged(*knocked_off, dmg::kTagIsFall) || tagged(*knocked_off, dmg::kTagAlwaysMostSignificantFall)) {
            static constexpr std::string_view kWhere[] = {"generic",       "water",          "ladder",      "vines",
                                                          "weeping_vines", "twisting_vines", "scaffolding", "other_climbable"};
            std::string key = "death.fell.accident.";
            key += kWhere[knocked_off->location];
            return tr(key).arg(victim);
        }
        const u32 killer = row_of(killing.cause), attacker = row_of(knocked_off->cause);
        const auto assisted = [&](u32 who, std::string_view with_item, std::string_view without) {
            ItemStack held;
            if (holds_named(who, held))
                return tr(with_item).arg(victim).arg(display_name(who)).arg(item_display_name(held, item::kHeavyPatchBytes));
            return tr(without).arg(victim).arg(display_name(who));
        };
        if (attacker != kNone && attacker != killer) return assisted(attacker, "death.fell.assist.item", "death.fell.assist");
        if (killer != kNone) return assisted(killer, "death.fell.finish.item", "death.fell.finish");
        return tr("death.fell.killer").arg(victim);
    }
    if (type.death_message == dmg::kMessageIntentionalGameDesign) {
        std::string key = "death.attack.";
        key += type.message_id;
        Text link = tr("chat.square_brackets").arg(tr(key + ".link"));
        link.open_url("https://bugs.mojang.com/browse/MCPE-28723").hover_text(Text::literal("MCPE-28723"));
        return tr(key + ".message").arg(victim).arg(std::move(link));
    }
    return attack_message(row, killing);
}

// What `who` holds in its hand, if that has a name of its own.
bool Game::holds_named(u32 who, ItemStack& held) const {
    if (who == kNone || !living(who)) return false;
    if (who < players_.size()) {
        held = players_[who].menu.inv.selected_item();
    } else if (const entity::Cold* c = ents_.cold(who)) {
        held = c->worn[item::equip::kMainhand];
    }
    return !held.empty() && held.patch() &&
           item::patches().find(held.patch(), item::component::kCustomName).state == item::Patches::State::kSet;
}

// DamageSource.getLocalizedDeathMessage(victim), of the source of a hit.
Text Game::attack_message(u32 row, const Player::CombatEntry& hit) {
    const auto row_of = [&](entity::Handle h) { return h ? ents_.resolve(h) : kNone; };
    const Text victim = display_name(row);
    std::string key = "death.attack.";
    key += dmg::kTypes[hit.type].message_id;
    const u32 cause = row_of(hit.cause), direct = row_of(hit.direct);
    if (cause != kNone || direct != kNone) {
        const Text name = display_name(cause != kNone ? cause : direct);
        ItemStack held;
        if (holds_named(cause, held))
            return tr(key + ".item").arg(victim).arg(name).arg(item_display_name(held, item::kHeavyPatchBytes));
        return tr(key).arg(victim).arg(name);
    }
    // getKillCredit: the player whose hit it remembers - in whichever dimension that one is by now, and nobody else if that
    // one is nowhere -, or else what hurt it last.
    if (entity::Ref& hitter = movers_[ents_.slot[row]].vitals.by_player; hitter.some) {
        if (const u32 credit = referred(hitter); credit < players_.size())
            return tr(key + ".player").arg(victim).arg(display_name(credit));
        if (const Roster::Row* away = others_.who(hitter.id))
            return tr(key + ".player").arg(victim).arg(player_display_name(away->name, away->uuid));
    } else if (const u32 credit = last_hurt_by_mob(row); credit != kNone) {
        return tr(key + ".player").arg(victim).arg(display_name(credit));
    }
    return tr(key).arg(victim);
}

// Entity.toString, for the log - but that this names its type where vanilla names its class, and its dimension where vanilla has
// the name of the world, the same in all three.
std::string Game::log_name(u32 row) const {
    char where[128];
    std::snprintf(where, sizeof where, "x=%.2f, y=%.2f, z=%.2f]", ents_.x[row], ents_.y[row], ents_.z[row]);
    std::string out(gen::entity_type::kNames[ents_.type[row]]);
    out += "['";
    out += entity_name(row).plain();
    out += "'/";
    out += std::to_string(ents_.net_id(row));
    out += ", l='";
    out += kDimensions[dimension_].name;
    out += "', ";
    out += where;
    return out;
}

// ThrownEnderpearl.tick asks whether its owner lives, in whichever level that is: the pearls it has in the other dimensions
// are gone with their next tick, while the game rule ender_pearls_vanish_on_death holds. The others are told (Note::kOwnerDied:
// whom it leads is let go of there as well, whatever the rule says); its pearls here see it for themselves (tick_thrown).
void Game::tell_owner_died(u32 pi) {
    Note note;
    note.kind = Note::kOwnerDied;
    note.who_hi = players_[pi].uuid.hi, note.who_lo = players_[pi].uuid.lo;
    send_note(note, {});
}

// ServerPlayer.die: its client is shown the death screen with what it died of, everyone reads
// that, what it carried lies where it fell, it is seen to fall over - and from here on it waits
// for its client to ask for it back (on_client_command).
void Game::player_dies(u32 pi, const DamageSource& source) {
    tell_owner_died(pi);
    // ServerPlayer.die begins with "gameEvent(GameEvent.ENTITY_DIE)": a sculk catalyst that hears it takes the
    // experience the player would have left (server/blocks/sculk.cpp).
    game_event_of(gen::game_event::kEntityDie, pi);
    const bool consumed = vitals_of(pi).experience_taken;
    // (Without the rule show_death_messages its client is shown nothing of it - "CommonComponents.EMPTY" - and nobody else.)
    const Text message = show_death_messages_ ? death_message(pi) : Text::literal("");
    text_scratch_.clear();
    message.encode(text_scratch_);
    send(pi, cb::PlayerCombatKill{ents_.net_id(pi), {text_scratch_.data, text_scratch_.len}});
    if (show_death_messages_) Teams::tell_death(*this, pi, message);
    stop_using(pi);  // LivingEntity.die
    if (UNLIKELY(players_[pi].shouldered)) empty_shoulders(pi);
    if (forgive_dead_players_) forgive_dead_player(pi);  // tellNeutralMobsThatIDied
    if (!players_[pi].spectator()) {
        // dropAllDeathLoot: Player.dropEquipment - "if (!getGameRules().get(GameRules.KEEP_INVENTORY)) {
        // destroyVanishingCursedItems(); inventory.dropAll(); }" -...
        if (!keep_inventory_) drop_all(pi);
        // ...and dropExperience: a player always leaves some (isAlwaysExperienceDropper) - seven points a
        // level, a hundred at most, and none while keep_inventory holds (Player.getBaseExperienceReward).
        // What it had stays its own until it comes back as a new player (Game::respawn).
        if (!consumed) {
            const i32 left = Enchants::mob_experience(
                *this, source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause), pi, death_experience(pi));
            award_experience(ents_.x[pi], ents_.y[pi], ents_.z[pi], left);
        }
    }
    Scores::death(*this, pi);  // "getScoreboard().forAllObjectives(ObjectiveCriteria.DEATH_COUNT, this, ScoreAccess::increment)"
    // "LivingEntity killer = getKillCredit(); if (killer != null) { awardStat(Stats.ENTITY_KILLED_BY.get(killer.getType()));
    // killer.awardKillScore(this, source); createWitherRose(killer); }"
    if (const u32 killer = Tracks::kill_credit(*this, pi); killer != kNone) {
        award_stat(pi, stat::killed_by(ents_.type[killer]));
        Tracks::award_kill_score(*this, killer, pi, source);
        create_wither_rose(pi, killer);
    } else {
        Scores::kill_from_afar(*this, pi);
    }
    entity_event(pi, cb::EntityEvent::kDeath);
    award_stat(pi, stat::gen::kDeaths);
    reset_stat(pi, stat::gen::kTimeSinceDeath);
    reset_stat(pi, stat::gen::kTimeSinceRest);
    Player& p = players_[pi];
    // clearFire, setTicksFrozen(0), setSharedFlagOnFire(false). (What its base tick said of its fire is over too: one that
    // dies in the middle of its tick is asked again at the end of it, Game::took_fire.)
    phys::Body& body = movers_[ents_.slot[pi]].body;
    body.fire_ticks = 0, body.shows_fire = false;
    ents_.set_frozen(pi, 0);
    ents_.set_shared_flag(pi, entity::shared_flag::kOnFire, false);
    recheck_combat(pi);
    p.has_death_pos = true;
    p.death_dimension = static_cast<u8>(dimension_);
    p.death_pos = {floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])};
    p.dead = true;  // markClientUnloadedAfterDeath
}

// Entity.remove(KILLED), of a player whose death is over (LivingEntity.tickDeath): it is out of
// the level - nobody sees it, it sees nobody - and its menus go with it (Player.remove: what was
// on a cursor or in a crafting grid falls where it lay, a chest loses an opener).
void Game::player_gone(u32 pi) {
    unride(pi);  // Entity.setRemoved
    Player& p = players_[pi];
    const bool chest_open = p.menu.kind() == Menu::Kind::kChest;
    const entity::Handle merchant = p.menu.kind() == Menu::Kind::kMerchant ? p.open_entity : entity::Handle{0};
    p.menu.leave(effects_);
    apply_effects(pi);
    if (UNLIKELY(merchant != 0)) merchant_menu_closed(merchant, pi);
    if (chest_open && p.counted_down()) {
        for (const u32 chest : p.open_data)
            if (chest != kNone && chests_[chest].alive) chest_closed(chest, pi);
    }
    if (chest_open && UNLIKELY(p.open_entity != 0)) hold_closed(p.open_entity, pi);
    leave_push_grid(ents_.slot[pi]);
    tracker_.vanish(pi, out_.data());
    Locator::leaves(*this, pi);
    forget_near();                  // (players_near: it is nobody's nearest player any more)
    update_sleeping_player_list();  // ServerLevel.EntityCallbacks.onTrackingEnd
}

// A player's own tick, of its health: ServerPlayer.tick counts its cooldown down, LivingEntity's
// base tick the rest; then (doTick) its client is told its health where that is not what it was
// told last. Every loop of the server, whether or not the game stands: a player is no frozen
// entity.
void Game::tick_player_health(u32 pi) {
    Player& p = players_[pi];
    ++p.ticks;  // Entity.commonTick: before anything of the tick, which counts by it (tick_count)
    entity::Vitals& v = movers_[ents_.slot[pi]].vitals;
    if (v.cooldown > 0) --v.cooldown;
    // LivingEntity.refreshDirtyAttributes: a health that is more than it may have now is cut to that.
    if (UNLIKELY(movers_[ents_.slot[pi]].attr_update)) refresh_attributes(pi);
    // doTick -> LivingEntity.tick: its base tick, and what the blocks do to it. One that is dead and
    // out of the level has its counters alone.
    if (LIKELY(!(ents_.flags[pi] & flag::kGone))) {
        tick_player_body(pi);
        // (aiStep, behind its travel; a hit of it may be its end, and `v` is not good any more)
        if (UNLIKELY(spinning(pi)) && !(ents_.flags[pi] & flag::kGone)) tick_spin(pi);
    } else if (UNLIKELY(!v.at_rest() || dead_or_dying(pi))) {
        tick_vitals(pi);
    }
    // An impulse it is under: over once it stands, comes down in water or lava ("hasLandedInLiquid"), climbs, glides or spins
    // (handleMovePlayer: tryResetCurrentImpulseContext, after what the move's fall did), or is held by a block, a cobweb
    // (Player.makeStuckInBlock), and the grace of it has run out (LivingEntity.tick counts that down).
    if (UNLIKELY(p.impulse || p.impulse_grace)) {
        const phys::Body& body = movers_[ents_.slot[pi]].body;
        const bool landed = (body.in_water || body.lava_height > 0) && ents_.vy[pi] < 9.999999747378752E-6;
        if ((ents_.flags[pi] & flag::kOnGround) || landed || p.own.glides || body.stuck[0] != 0.0 || p.spectator() ||
            spinning(pi) || on_climbable(pi))  // (now: Player::climbed is what it climbed last, and stays until it lands)
            try_reset_impulse(pi);
        if (p.impulse_grace > 0) --p.impulse_grace;
    }
    if (UNLIKELY(p.taking_damage) && p.ticks % 20 == 0) recheck_combat(pi);  // LivingEntity.tick: "if (tickCount % 20 == 0)"
    if (UNLIKELY(!p.cooldowns.empty())) tick_cooldowns(pi);
    tick_food(pi);
    tick_stats(pi);
    // doTick: its health, its food, and whether it has any saturation left - not how much.
    const float now = health(pi);
    const bool empty = p.food.saturation == 0.0f;
    if (UNLIKELY(now != p.sent_health || p.food.level != p.sent_food || empty != p.sent_saturation_zero)) {
        send(pi, cb::SetHealth{now, static_cast<u32>(p.food.level), p.food.saturation});
        p.sent_health = now;
        p.sent_food = p.food.level;
        p.sent_saturation_zero = empty;
    }
    Scores::tick(*this, pi);  // ...what the scoreboard counts of it,
    // ...and its experience, when what it has in all is another number than it was told.
    if (UNLIKELY(p.xp.total != p.sent_xp)) send_experience(pi);
}

// MinecraftServer.setDifficulty: everyone is told - here, and by the other games, which hear it from
// the hub (Game::hear_number). (Nothing locks it. Whatever goes by it asks `difficulty_` when it comes to it.)
void Game::set_difficulty(Difficulty difficulty) {
    difficulty_ = difficulty;
    update_mob_spawning_flags();
    broadcast(cb::ChangeDifficulty{static_cast<u8>(difficulty)});
    tell_hub(Setting::kDifficulty, static_cast<i64>(difficulty));
}

// Player.causeFoodExhaustion: not of one nothing hurts (a creative player, a spectator).
void Game::cause_exhaustion(u32 pi, float amount) {
    if (UNLIKELY(!has_.hunger)) return;
    Player& p = players_[pi];
    if (p.abilities().flags & Abilities::kInvulnerable) return;
    food_exhaust(p.food, amount);
}

// A player's own tick, of its hunger: ServerPlayer.tickRegeneration (Player.aiStep's first line:
// in a peaceful world it heals and is fed by the clock), then - doTick, after the body's tick -
// FoodData.tick: what it did costs it saturation and then food, one that is full heals of it,
// one that has nothing starves.
void Game::tick_food(u32 pi) {
    Player& p = players_[pi];
    if (UNLIKELY(!has_.hunger)) {
        const float has = health(pi);
        const bool hurt = has > 0.0f && has < max_health(pi);
        const bool peace = difficulty_ == Difficulty::kPeaceful && natural_regeneration_ && p.ticks % 20 == 0;
        const FoodTick tick = fed_tick(p.food, natural_regeneration_, hurt);
        if (hurt && peace) heal(pi, 1.0f);
        if (tick.heal > 0.0f) heal(pi, tick.heal);
        return;
    }
    if (UNLIKELY(difficulty_ == Difficulty::kPeaceful) && natural_regeneration_) {
        if (food_peaceful(p.food, p.ticks) && health(pi) < max_health(pi)) heal(pi, 1.0f);
    }
    const float now = health(pi);
    const FoodTick tick = food_tick(p.food, difficulty_, natural_regeneration_, now > 0.0f && now < max_health(pi), now);
    if (UNLIKELY(tick.heal > 0.0f)) heal(pi, tick.heal);
    if (UNLIKELY(tick.starve)) hurt(pi, entity::damage_of(dmg::kStarve), 1.0f);
}

// A player's own tick, of its body (ServerPlayer.doTick -> Player.tick -> LivingEntity.tick):
// Entity.baseTick - the fluids it is in, the fire it is on, the void - LivingEntity's - a wall
// around its head, its breath, the counters of its hits - and of aiStep what the blocks it stands
// on and passed through do to it: magma, a cactus, berries, lava.
//
// Vanilla's aiStep also lets the body travel by itself, and puts it back afterwards. So does this server, for the velocity
// that leaves it - which is what its client is told by when something has hit it - and for what is heard of it
// (phys::player_tick: a step may fall in it). Between the base tick and that comes what it is using
// (LivingEntity.tick: updatingUsingItem). What else vanilla takes from that travel is done by rule:
//  - the ground under it is where its client says it is (vanilla asks its own collision as well);
//  - on something to climb its fall is over (LivingEntity.handleOnClimbable), in the air alone
//    (travelInAir);
//  - what vanilla's body runs into ahead of its client - lava, a tick sooner - is met when the
//    client gets there.
// LivingEntity.onClimbable, of the block an entity's feet are in (but for what a spectator and a
// glider are told): it is in #climbable - or an open trapdoor over a ladder that hangs on the
// wall the trapdoor is hinged to (trapdoorUsableAsLadder).
bool Game::climbable(proto::BlockPos pos) const {
    const world::BlockState in = world_.block(pos.x, pos.y, pos.z);
    if (LIKELY(in == world::kAir)) return false;
    if (gp::kTagged[in] & gp::kClimbable) return true;
    const world::BlockInfo& info = world::block_info_of(in);
    namespace props = gen::props;
    if (LIKELY(info.kind != gen::block_kind::kTrapdoor) || (in - info.first_state) / props::trapdoor::kOpenStride % 2 != 0)
        return false;
    const world::BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    return world::block_of(below) == world::block_of(static_cast<world::BlockState>(gen::block::kLadder)) &&
           (below - props::ladder::kFirst) / props::ladder::kFacingStride ==
               (in - info.first_state) / props::trapdoor::kFacingStride;
}

// ...and Player's: not of who flies or watches - nor of who glides, if it is a vine (#can_glide_through).
bool Game::on_climbable(u32 pi) const {
    const Player& p = players_[pi];
    const proto::BlockPos feet{floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])};
    if (p.flying || p.spectator() || !climbable(feet)) return false;
    return !(p.own.glides && phys::glides_through(world_.block(feet.x, feet.y, feet.z)));
}

// LivingEntity.canGlide, of what it asks of the equipment: something of it that one can glide with, and is worn where it belongs.
bool Game::has_wings(u32 pi) const {
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        if (item::can_glide_with(equipment(pi, slot), slot)) return true;
    return false;
}

void Game::tick_player_body(u32 pi) {
    Player& p = players_[pi];
    const u32 slot = ents_.slot[pi];
    const bool spectator = p.spectator();
    movers_[slot].body.no_physics = spectator;  // ServerPlayer.tick: "noPhysics = isSpectator()"
    // Player.tick: "if (isSpectator() || isPassenger()) setOnGround(false)" - and nothing holds it up
    if (UNLIKELY(spectator || (ents_.mounted(pi) && is_passenger(pi)))) {
        phys::Body& body = movers_[slot].body;
        p.own.on_ground = body.on_ground = body.has_support = body.on_ground_no_blocks = false;
        ents_.flags[pi] &= static_cast<u16>(~flag::kOnGround);
    }
    if (UNLIKELY(movers_[slot].boots)) tick_boots(pi);
    phys::Kind kind = player_kind(pi);
    phys::Motion m = motion_of(pi);
    world::BlockState in = world::kAir;  // the block its feet are in, but for who flies or watches
    // What its tick asks of it: its effects, its boots, and whether it holds on to something (LivingEntity.onClimbable).
    const auto look = [&](bool ticked) {
        phys::Body& b = movers_[slot].body;
        moving_effects(slot, b, ticked);
        b.leather_boots = equipment(pi, item::equip::kFeet).item() == gen::item::kLeatherBoots;
        const proto::BlockPos feet{floor_int(m.pos[0]), floor_int(m.pos[1]), floor_int(m.pos[2])};
        in = p.flying || spectator ? world::kAir : world_.block(feet.x, feet.y, feet.z);
        b.climbs = UNLIKELY(in != world::kAir) && climbable(feet);
    };
    look(false);
    const bool uses = p.use.remaining > 0;
    if (UNLIKELY(uses)) {
        {
            phys::World w = phys_world(slot);  // (its slot: who sits in a boat is in no water that stands lower than that)
            phys::player_base_tick(w, kind, m, movers_[slot].body);
            keep_velocity(pi, m);
        }
        Tracks::moved(*this, pi);
        phys::Body& b = movers_[slot].body;
        const Burnt burnt = took_fire(pi, b, m.pos, true);
        const u8 hurts = b.hurts;
        b.hurts = 0;
        // "super.tick(); updatingUsingItem(); ... if (!isRemoved()) aiStep()": what it uses may have thrown it or taken it
        // elsewhere, it may be under other effects - and a hit may have made entities, and moved the Movers.
        if (!tick_base_health(pi, hurts, burnt.burned, m.pos[1] + static_cast<double>(kind.eye_height))) return;
        tick_use(pi);
        if (UNLIKELY(ents_.flags[pi] & flag::kGone)) return;
        kind = player_kind(pi), m = motion_of(pi);
        look(true);
    }
    if (UNLIKELY(p.own.glides)) {
        p.own.wings = !is_passenger(pi) && has_wings(pi);  // LivingEntity.canGlide
        // LivingEntity.updateFallFlying: "int checkFallFlyTicks = fallFlyTicks + 1; if (checkFallFlyTicks % 10 == 0) { ... if
        // (freeFallInterval % 2 == 0) ... gameEvent(ELYTRA_GLIDE) }" - of one that goes on gliding (canGlide): it is heard, and
        // with every other time what it glides with wears.
        if (UNLIKELY((p.own.glided + 1) % 10 == 0) && p.own.wings && !p.own.on_ground && !kind.flies &&
            !movers_[slot].body.levitation) {
            if ((p.own.glided + 1) % 20 == 0) wear_wings(pi);
            game_event_of(events::kElytraGlide, pi);
        }
    }
    // Whether somebody wants to hear what blocks it is in (Criteria::enter_block: one block of the jar's, for whoever has been in
    // water), and whether it slid down honey.
    const bool names = Criteria::heard(*this, pi, trigger::kEnterBlock);
    bool slid = false;
    {
        phys::World w = phys_world(slot);
        phys::Body& body = movers_[slot].body;
        const std::array<double, 3> known = known_movement(pi);
        phys_scratch_.entered.clear();
        w.names_entered = names, w.names_all = names && UNLIKELY(enters_any_block_);
        if (LIKELY(!uses))
            phys::player_tick(w, kind, m, body, p.own, p.legs, p.leg_count, known.data(), ents_.yaw[pi], ents_.pitch[pi]);
        else
            phys::player_travel(w, kind, m, body, p.own, p.legs, p.leg_count, known.data(), ents_.yaw[pi], ents_.pitch[pi]);
        slid = w.slid;
        keep_velocity(pi, m);
    }
    Tracks::moved(*this, pi);  // (the water it is in, what of the blocks about it breaks a fall)
    // (updateFallFlying, and stopFallFlying at something it holds on to: what that ended, its client goes on with until it is
    // told.)
    ents_.set_shared_flag(pi, entity::shared_flag::kFallFlying, p.own.glides);
    p.own.glided =
        UNLIKELY(p.own.glides) ? p.own.glided + 1 : 0;  // LivingEntity.tick: "if (isFallFlying()) ++fallFlyTicks; else = 0"
    if (UNLIKELY(p.own.wall > 0.0f)) {
        fly_into_wall(pi, p.own.wall);
        if (UNLIKELY(ents_.flags[pi] & flag::kGone)) return;
    }
    // ServerPlayer.onInsideBlock, and HoneyBlock.maybeDoSlideAchievement: "if (entity.level().getGameTime() % 20L == 0L)". Of who
    // lives (Entity.checkInsideBlocks: "if (!isAlive()) return false", ahead of either) - behind the wall it flew into, which
    // vanilla has in its travel. (By index: what a trigger rewards may ask physics for something.)
    if ((names || UNLIKELY(slid)) && alive(pi)) {
        if (names)
            for (usize i = 0; i < phys_scratch_.entered.size(); ++i) Criteria::enter_block(*this, pi, phys_scratch_.entered[i]);
        if (slid && time_ % 20 == 0)
            Criteria::slide_down_block(*this, pi, static_cast<world::BlockState>(gen::block::kHoneyBlock));
    }
    phys::Body& body = movers_[slot].body;
    p.leg_count = 0;
    p.heard = 0;
    // LivingEntity.aiStep: "if (hasEffect(SLOW_FALLING) || hasEffect(LEVITATION)) resetFallDistance()".
    if (const u64 effects = ents_.effects.mask(slot);
        UNLIKELY(effects & ((1ull << fx::kSlowFalling) | (1ull << fx::kLevitation))))
        Tracks::reset_fall_distance(*this, pi);
    if (p.flying) {
        Tracks::reset_fall_distance(*this, pi);  // Player.aiStep: "if (abilities.flying) resetFallDistance()"
    } else if (UNLIKELY(body.climbs) && !body.in_water && !(body.lava_height > 0)) {  // (asked by travelInAir alone)
        Tracks::reset_fall_distance(*this, pi);
        const auto is = [block = world::block_of(in)](u32 state) {  // BlockBehaviour.getFellFromLocation, by its class
            return block == world::block_of(static_cast<world::BlockState>(state));
        };
        namespace gb = gen::block;
        p.climbed = is(gb::kLadder) || world::block_info_of(in).kind == gen::block_kind::kTrapdoor ? kFallLadder
                    : is(gb::kVine)                                                                ? kFallVines
                    : is(gb::kWeepingVines) || is(gb::kWeepingVinesPlant)                          ? kFallWeepingVines
                    : is(gb::kTwistingVines) || is(gb::kTwistingVinesPlant)                        ? kFallTwistingVines
                    : is(gb::kScaffolding)                                                         ? kFallScaffolding
                                                                                                   : kFallOtherClimbable;
    }
    // BlockBehaviour.entityInside of the blocks that do something about it (a plate, string) - once nothing here
    // holds on to the body any more: what a block does about it may make entities.
    const bool told = body.told != 0;
    const Burnt burnt = took_fire(pi, body, m.pos, true);
    if (UNLIKELY(body.happened)) {  // (a bounce, of its own travel: where that ended, and not where its client is)
        body.happened = 0;
        game_event(gen::game_event::kBounce, p.own.at[0], p.own.at[1], p.own.at[2], pi);
    }
    // Nothing took anything of it, nothing counts down, it has all its breath, it is where the world border hurts nobody: nearly
    // always.
    if (LIKELY(!burnt.any() && !body.hurts && !body.stepped && movers_[slot].vitals.at_rest() &&
               ents_.air(pi) == ents_.max_air(pi) && !dead_or_dying(pi) && !body.freezes && !body.melted &&
               ents_.frozen(pi) == 0 && !ents_.effects.any(slot) && border_hurts(pi) == 0.0f)) {
        if (UNLIKELY(body.heard)) play_step(pi, body);
        if (UNLIKELY(body.extinguished)) hiss(pi, body);
        if (UNLIKELY(told)) entities_told(slot);
        return;
    }
    tick_health(pi, body, burnt, m.pos[1] + static_cast<double>(kind.eye_height), p.shift, uses);
    if (UNLIKELY(told)) entities_told(slot);
}

// handleClientCommand: the death screen's button, the screen of the statistics, and that of the game rules.
void Game::on_client_command(u32 pi, const sb::ClientCommand& c) {
    acted(pi);
    if (c.action == sb::ClientCommand::kRequestStats) return send_stats(pi);
    if (c.action == sb::ClientCommand::kRequestGameRules) return send_game_rules(pi);
    if (c.action != sb::ClientCommand::kPerformRespawn) return;
    // "if (player.wonGame) { player.wonGame = false; player = playerList.respawn(player, true, CHANGED_DIMENSION); ..."
    // - the credits are over: back into a level, with all it has.
    if (players_[pi].won_game) {
        players_[pi].won_game = false;
        players_[pi].respawn_whole = true;
        return respawn(pi);
    }
    if (health(pi) > 0.0f) return;
    respawn(pi);
}

}  // namespace server
