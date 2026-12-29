// SPDX-License-Identifier: GPL-3.0-or-later
// A hit by hand, as arithmetic: what Player.attack, CombatRules and MaceItem compute, kept as
// vanilla (26.3) writes it - in float where it has float, in its order - and free of the game, so
// that it can be held to numbers (tests/unit/combat_test.cpp). And what a difficulty makes of a hit.
#pragma once

#include <algorithm>
#include <cmath>

#include "base/types.hpp"
#include "proto/entity_codec.hpp"
#include "server/game_mode.hpp"

namespace server::hit {

// Math.clamp of floats, but a -0.0 at a least of nought stays one, which no damage made with it shows.
inline float clamp(float v, float lo, float hi) { return v < lo ? lo : std::min(v, hi); }

// Player.getCurrentItemAttackStrengthDelay: "(float) (1.0 / getAttributeValue(ATTACK_SPEED) * 20.0)" -
// the ticks an arm takes to be at full strength again.
inline float strength_delay(double attack_speed) { return static_cast<float>(1.0 / attack_speed * 20.0); }

// Player.getAttackStrengthScale(a): "Math.clamp(((float) attackStrengthTicker + a) / delay, 0.0f, 1.0f)".
inline float strength_scale(u32 ticker, float a, float delay) {
    return clamp((static_cast<float>(ticker) + a) / delay, 0.0f, 1.0f);
}

// Player.baseDamageScaleFactor: "0.2f + scale * scale * 0.8f".
inline float damage_scale(float scale) { return 0.2f + scale * scale * 0.8f; }

// Player.cannotAttackWithItem: "(float) (attackStrengthTicker + tolerance) / delay" short of what
// the stack's MINIMUM_ATTACK_CHARGE asks.
inline bool charge_short(float required, u32 ticker, i32 tolerance, float delay) {
    const float optimistic = static_cast<float>(static_cast<i32>(ticker) + tolerance) / delay;
    return required > 0.0f && optimistic < required;
}

// MaceItem.getAttackDamageBonus, before what density adds: what a mace's blow is harder by for the
// blocks its holder fell - four a block for the first three, two a block up to eight, one from there.
inline double smash_damage(double fall) {
    return fall <= 3.0 ? 4.0 * fall : fall <= 8.0 ? 12.0 + 2.0 * (fall - 3.0) : 22.0 + fall - 8.0;
}

// IceBall.getDamage: "pow = (float) getDeltaMovement().length(); return Mth.ceil(Math.clamp(pow * 1.3f, 0.0f, 2.1474836E9f))",
// and "(float) damage": what a ball of ice does that is this fast.
inline float ice_ball_damage(double x, double y, double z) {
    const float pow = static_cast<float>(std::sqrt(x * x + y * y + z * z));
    return static_cast<float>(static_cast<i64>(std::ceil(clamp(pow * 1.3f, 0.0f, 2.1474836E9f))));
}

// Player.hurtServer, of a hit that scales with the difficulty (Game::scales_with_difficulty): "PEACEFUL: damage =
// 0.0f", "EASY: damage = Math.min(damage / 2.0f + 1.0f, damage)" - one of two or less is what it was -, "HARD:
// damage = damage * 3.0f / 2.0f"; on normal it is what it is.
inline float by_difficulty(float damage, Difficulty difficulty) {
    switch (difficulty) {
        case Difficulty::kPeaceful: return 0.0f;
        case Difficulty::kEasy: return std::min(damage / 2.0f + 1.0f, damage);
        case Difficulty::kNormal: break;
        case Difficulty::kHard: return damage * 3.0f / 2.0f;
    }
    return damage;
}

// CombatRules.getDamageAfterAbsorb, up to what the weapon's enchantments make of it: the share of
// a hit that armor keeps off - a twenty-fifth a point, less what the hit is hard for the armor's
// toughness, and never less than a fifth of the armor.
inline float armor_fraction(float damage, float armor, float toughness) {
    const float tough = 2.0f + toughness / 4.0f;
    const float real = clamp(armor - damage / tough, armor * 0.2f, 20.0f);
    return real / 25.0f;
}
// ...and from there: "damage * (1.0f - Math.clamp(fraction, 0.0f, 1.0f))" where a weapon had a say
// (EnchantmentHelper.modifyArmorEffectiveness: breach), "damage * (1.0f - fraction)" where none did.
inline float after_armor(float damage, float fraction) { return damage * (1.0f - fraction); }

// CombatRules.getDamageAfterMagicAbsorb: a twenty-fifth off for each point the enchantments of
// what is worn keep off, of at most twenty.
inline float after_protection(float damage, float protection) { return damage * (1.0f - clamp(protection, 0.0f, 20.0f) / 25.0f); }

// LivingEntity.doHurtEquipment: "(int) Math.max(1.0f, damage / 4.0f)" - what a hit wears off each piece of armor.
inline i32 armor_wear(float damage) { return proto::java_int(static_cast<double>(std::max(1.0f, damage / 4.0f))); }

}  // namespace server::hit
