// SPDX-License-Identifier: GPL-3.0-or-later
// A hit by hand, as arithmetic: what Player.attack, CombatRules and MaceItem compute, kept as
// vanilla (26.3) writes it - in float where it has float, in its order - and free of the game, so
// that it can be held to numbers (tests/unit/combat_test.cpp).
#pragma once

#include <algorithm>
#include <cmath>

#include "base/types.hpp"

namespace server::hit {

// Mth.clamp(float, float, float): "value < min ? min : Math.min(value, max)".
inline float clamp(float v, float lo, float hi) { return v < lo ? lo : std::min(v, hi); }

// Player.getCurrentItemAttackStrengthDelay: "(float) (1.0 / getAttributeValue(ATTACK_SPEED) * 20.0)" -
// the ticks an arm takes to be at full strength again.
inline float strength_delay(double attack_speed) { return static_cast<float>(1.0 / attack_speed * 20.0); }

// Player.getAttackStrengthScale(a): "Mth.clamp(((float) attackStrengthTicker + a) / delay, 0.0f, 1.0f)".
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

}  // namespace server::hit
