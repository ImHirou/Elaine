// SPDX-License-Identifier: GPL-3.0-or-later
// Hunger: FoodData (26.3), as pure arithmetic over the four numbers it keeps. The expressions are
// vanilla's, in float where it has float; what a tick asks of the player - to heal, to starve -
// it says, and the game does (Game::tick_food: heal, hurt).
//
//   FoodData.add / eat / addExhaustion / tick, FoodConstants   ->  food_add, food_eat, food_exhaust, food_tick
//   ServerPlayer.tickRegeneration (a peaceful world)            ->  food_peaceful
#pragma once

#include <algorithm>
#include <cmath>

#include "base/clamp.hpp"
#include "base/types.hpp"
#include "server/game_mode.hpp"

namespace server {

struct Food {
    i32 level = 20;           // foodLevel
    float saturation = 5.0f;  // saturationLevel (FoodConstants.START_SATURATION)
    float exhaustion = 0.0f;  // exhaustionLevel
    i32 timer = 0;            // tickTimer
    bool needs_food() const { return level < 20; }
};

namespace food {
inline constexpr float kExhaustionJump = 0.05f, kExhaustionSprintJump = 0.2f, kExhaustionMine = 0.005f, kExhaustionSprint = 0.1f,
                       kExhaustionSwim = 0.01f;  // FoodConstants.EXHAUSTION_*
}  // namespace food

// FoodData.add: "foodLevel = Math.clamp(food + foodLevel, 0, 20); saturationLevel =
// Math.clamp(saturation + saturationLevel, 0.0f, (float) foodLevel)".
// (A stack may say any of both: what feeds by two thousand million is a sum that wraps, and leaves nothing. A saturation that is
// no number would stay with the player for good - Math.clamp hands a NaN on -, in every packet and in its file: here it is
// nought.)
inline void food_add(Food& f, i32 nutrition, float saturation) {
    f.level = std::clamp(java_add(nutrition, f.level), 0, 20);
    if (UNLIKELY(std::isnan(saturation))) saturation = 0.0f;
    f.saturation = base::java_clamp(saturation + f.saturation, 0.0f, static_cast<float>(f.level));
}

// FoodData.eat(food, modifier): FoodConstants.saturationByModifier - "(float) food * modifier * 2.0f".
inline void food_eat(Food& f, i32 nutrition, float modifier) {
    food_add(f, nutrition, static_cast<float>(nutrition) * modifier * 2.0f);
}

// FoodData.addExhaustion.
inline void food_exhaust(Food& f, float amount) { f.exhaustion = std::min(f.exhaustion + amount, 40.0f); }

// What a tick asks of the player: Player.heal(heal) where that is more than nothing, and a hit
// of starvation (1.0f).
struct FoodTick {
    float heal = 0.0f;
    bool starve = false;
};

// FoodData.tick. `hurt`: LivingEntity.canHealNaturally - alive, and with less health than it may have.
inline FoodTick food_tick(Food& f, Difficulty difficulty, bool natural_regeneration, bool hurt, float health) {
    FoodTick out;
    if (f.exhaustion > 4.0f) {
        f.exhaustion -= 4.0f;
        if (f.saturation > 0.0f)
            f.saturation = std::max(f.saturation - 1.0f, 0.0f);
        else if (difficulty != Difficulty::kPeaceful)
            f.level = std::max(f.level - 1, 0);
    }
    if (natural_regeneration && f.saturation > 0.0f && hurt && f.level >= 20) {
        if (++f.timer >= 10) {
            const float spent = std::min(f.saturation, 6.0f);
            out.heal = spent / 6.0f;
            food_exhaust(f, spent);
            f.timer = 0;
        }
    } else if (natural_regeneration && f.level >= 18 && hurt) {
        if (++f.timer >= 80) {
            out.heal = 1.0f;
            food_exhaust(f, 6.0f);
            f.timer = 0;
        }
    } else if (f.level <= 0) {
        if (++f.timer >= 80) {
            out.starve =
                health > 10.0f || difficulty == Difficulty::kHard || (health > 1.0f && difficulty == Difficulty::kNormal);
            f.timer = 0;
        }
    } else {
        f.timer = 0;
    }
    return out;
}

// Where nobody gets hungry (the option players.hunger): everybody is as full as who is new, and stays so, for no tick and no
// meal changes any of it. Health comes back as it does to who is full and has nothing left over from a meal - a point in eighty
// ticks: what vanilla heals quicker is paid for in saturation, and nobody pays here.
inline FoodTick fed_tick(Food& f, bool natural_regeneration, bool hurt) {
    if (!(natural_regeneration && hurt)) return f.timer = 0, FoodTick{};
    if (++f.timer < 80) return {};
    f.timer = 0;
    return {.heal = 1.0f};
}

// ServerPlayer.tickRegeneration, of a peaceful world where health comes back by itself, at the
// player's tick `tick_count`: what it says of the food. True: and a point of health, if it has
// less than it may have ("tickCount % 20 == 0").
inline bool food_peaceful(Food& f, u32 tick_count) {
    const bool heal = tick_count % 20 == 0;
    if (heal && f.saturation < 20.0f) f.saturation = f.saturation + 1.0f;
    if (tick_count % 10 == 0 && f.needs_food()) f.level = f.level + 1;
    return heal;
}

}  // namespace server
