// SPDX-License-Identifier: GPL-3.0-or-later
// Being hurt, the arithmetic: what a hit takes of a living entity's health, by the rules of
// vanilla 26.3 (LivingEntity.hurtServer, calculateFallDamage, ServerExplosion's damage), as pure
// functions over what LivingEntity keeps about its hits - no entity table, no packets. Whose
// health it is, who is told and what dies is the game's (server/entities/damage.cpp), which is the only
// caller; a unit test holds these to what a vanilla server recorded (tests/unit/damage_test.cpp,
// and physics_test.cpp for everything that comes of a tick).
//
// Vanilla's expressions are kept as they are: a float where it has a float, the comparison it
// makes and not its complement (a NaN goes the way vanilla's goes).
#pragma once

#include <cmath>
#include <limits>

#include "base/types.hpp"
#include "entity/identity.hpp"
#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace entity {

namespace dmg = proto::gen::damage;

// DamageSource: what kind of damage, who it is put down to (getEntity), what hit (getDirectEntity)
// - entity slots, kNoEntity for nobody - and where it came from, where it came from a place.
inline constexpr u32 kNoEntity = ~0u;
struct DamageSource {
    u32 type = dmg::kGeneric;
    u32 cause = kNoEntity;
    u32 direct = kNoEntity;
    bool has_position = false;  // damageSourcePosition (sourcePositionRaw)
    double pos[3] = {0, 0, 0};
    // What hit is out of the level by now, and stood at `pos`: from there its victim is thrown, and nobody is told of a place
    // (a crystal of the end, which is gone before its dragon is hurt for it).
    bool direct_gone = false;
    bool is(u64 tag) const { return (dmg::kTypes[type].tags & tag) != 0; }  // DamageSource.is(TagKey)
    const dmg::Type& kind() const { return dmg::kTypes[type]; }
};
constexpr DamageSource damage_of(u32 type) { return DamageSource{type}; }

inline constexpr u8 kDamageCooldown = 20;  // LivingEntity.DAMAGE_COOLDOWN_DURATION
inline constexpr u8 kHurtDuration = 10;    // HURT_DURATION_TICKS
inline constexpr u8 kDeathDuration = 20;   // DEATH_DURATION: the ticks something dies for
inline constexpr u8 kPlayerMemory = 100;   // how long a hit is a player's (resolvePlayerResponsibleForDamage)

// What LivingEntity keeps about being hit, beside its health. All of it at rest - nothing to
// count down - for nearly every entity nearly always.
struct Vitals {
    float last_hurt = 0.0f;  // lastHurt: the damage of the hit its cooldown began with
    u8 cooldown = 0;         // damageCooldownTime
    u8 hurt_time = 0;        // hurtTime
    u8 death_time = 0;       // deathTime
    bool dead = false;       // LivingEntity.dead: die() ran
    i32 by_player_time = 0;  // lastHurtByPlayerMemoryTime: kPlayerMemory at the most, but for what a tag says; never below 0
    // The arrows that stick in it (LivingEntity.DATA_ARROW_COUNT_ID: whoever sees it is told - Cold::arrows - and
    // this is the same number), and how long until the next of them falls out (removeArrowTime).
    u8 arrows = 0;
    u8 stingers = 0;  // ...and the stings of bees (DATA_STINGER_COUNT_ID, Cold::stingers), which go as arrows do (stinger_time)
    i16 arrow_time = 0;
    Ref by_player;                  // lastHurtByPlayer (the last at_rest() reads: all of that is within 48 bytes)
    i64 last_hit = 0;               // ArmorStand.lastHit: the game time it was last shaken at
    i16 stinger_time = 0;           // removeStingerTime
    bool experience_taken = false;  // skipDropExperience: a sculk catalyst has what it would have left (no part of at_rest())
    // LivingEntity.lastDamageSource - its damage type - and lastDamageStamp, the game time of it: what a
    // PanicGoal asks for forty ticks (getLastDamageSource). Nothing counts them down: no part of at_rest().
    bool has_last_damage = false;
    u32 last_damage_type = 0;
    u64 last_damage_stamp = 0;
    u64 last_damage_by = 0;  // ...and the entity behind it (DamageSource.getEntity), a handle: what a brain's HurtBySensor asks
    // LivingEntity.lastHurtByMob and lastHurtByMobTimestamp - the count of its own ticks it was set at: what hurt it,
    // for a hundred of its ticks and for as long as that lives (Game::last_hurt_by_mob asks, and nothing counts:
    // no part of at_rest()).
    Ref by_mob;
    i32 by_mob_tick = 0;
    // LivingEntity.lastHurtMob - an entity handle, 0 for none - and lastHurtMobTimestamp: whom it hurt last, and the count of its
    // own ticks it did at (Game::last_hurt_mob asks, Game::hurt_somebody sets: what is tame minds whom its owner is at).
    i32 hurt_mob_tick = 0;
    u64 hurt_mob = 0;
    bool at_rest() const {
        return (cooldown | hurt_time | death_time | by_player_time | arrows | stingers) == 0 && !dead && !by_player.some;
    }
};

// What a hit came to (LivingEntity.hurtServer, from "if (damageCooldownTime > 10 ...").
enum class Hit : u8 {
    kNone,  // within ten ticks of a hit that was no weaker: nothing
    kPart,  // within ten ticks of a weaker one: what this one adds is taken, and nobody is told
    kFull,  // a hit: the cooldown begins, the entity flinches, its viewers hear of it
};
struct Taken {
    Hit hit;
    float amount;  // what actuallyHurt is given
};
// "if (Float.isNaN(damage) || Float.isInfinite(damage)) damage = Float.MAX_VALUE"
inline float finite_damage(float damage) {
    return std::isnan(damage) || std::isinf(damage) ? std::numeric_limits<float>::max() : damage;
}
inline Taken take_hit(Vitals& v, float damage, bool bypasses_cooldown) {
    if (static_cast<float>(v.cooldown) > 10.0f && !bypasses_cooldown) {
        if (damage <= v.last_hurt) return {Hit::kNone, 0.0f};
        const float amount = damage - v.last_hurt;
        v.last_hurt = damage;
        return {Hit::kPart, amount};
    }
    v.last_hurt = damage;
    v.cooldown = kDamageCooldown;
    v.hurt_time = kHurtDuration;
    return {Hit::kFull, damage};
}

// LivingEntity.calculateFallDamage: "Mth.floor(calculateFallPower(fallDistance) * (double)
// damageModifier * getAttributeValue(FALL_DAMAGE_MULTIPLIER))", the power being "fallDistance +
// 1.0E-6 - getAttributeValue(SAFE_FALL_DISTANCE)". (Not asked of what is #fall_damage_immune.)
inline i32 fall_damage(double fall_distance, float modifier, double safe_fall_distance, double fall_damage_multiplier) {
    const double power = fall_distance + 1.0E-6 - safe_fall_distance;
    return proto::floor_int(power * static_cast<double>(modifier) * fall_damage_multiplier);
}

}  // namespace entity
