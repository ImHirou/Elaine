// SPDX-License-Identifier: GPL-3.0-or-later
// Experience: what a player has of it (26.3), as pure arithmetic over the three numbers Player
// keeps - and what an orb is worth. The expressions are vanilla's, in float where it has float;
// who is told, and what is heard, is the game's (server/entities/experience.cpp).
//
//   Player.getXpNeededForNextLevel, giveExperiencePoints, giveExperienceLevels   ->  xp_needed, xp_give_points, xp_give_levels
//   ServerPlayer.setExperiencePoints, setExperienceLevels                         ->  xp_set_points, xp_set_levels
//   ExperienceCommand.Type.POINTS (query)                                         ->  xp_points
//   Player.getBaseExperienceReward                                                ->  xp_death_reward
//   ExperienceOrb.getExperienceValue                                              ->  orb_value
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/types.hpp"
#include "proto/entity_codec.hpp"

namespace server {

struct Experience {
    i32 level = 0;          // experienceLevel
    float progress = 0;     // experienceProgress: how far into the level, 0 to 1
    i32 total = 0;          // totalExperience: what was ever given, less what was taken - what a client is told last
    i32 last_level_up = 0;  // lastLevelUpTime: the tick of its own (Entity.tickCount) it was last heard to level up in
    bool operator==(const Experience&) const = default;
};

// Player.giveExperienceLevels plays PLAYER_LEVELUP: at this volume, if `play`.
struct LevelUp {
    bool play = false;
    float volume = 0;
};

// Player.getXpNeededForNextLevel
constexpr i32 xp_needed(i32 level) {
    // (Java's int arithmetic: it wraps for a level no player comes to by points.)
    const u32 l = static_cast<u32>(level);
    if (level >= 30) return static_cast<i32>(112u + (l - 30u) * 9u);
    if (level >= 15) return static_cast<i32>(37u + (l - 15u) * 5u);
    return static_cast<i32>(7u + l * 2u);
}

// Player.giveExperienceLevels: "experienceLevel = IntMath.saturatedAdd(experienceLevel, amount)" - below
// nought everything is gone - and every fifth level is heard, if the last one was more than a
// hundred ticks ago ("(float) lastLevelUpTime < (float) tickCount - 100.0f"). `tick_count`: the player's.
inline void xp_give_levels(Experience& e, i32 amount, i32 tick_count, LevelUp& heard) {
    const i64 sum = static_cast<i64>(e.level) + amount;
    e.level = static_cast<i32>(std::clamp<i64>(sum, std::numeric_limits<i32>::min(), std::numeric_limits<i32>::max()));
    if (e.level < 0) {
        e.level = 0;
        e.progress = 0.0f;
        e.total = 0;
    }
    if (amount > 0 && e.level % 5 == 0 && static_cast<float>(e.last_level_up) < static_cast<float>(tick_count) - 100.0f) {
        heard.play = true;
        heard.volume = (e.level > 30 ? 1.0f : static_cast<float>(e.level) / 30.0f) * 0.75f;
        e.last_level_up = tick_count;
    }
}

// Player.giveExperiencePoints, but for the score (which is the entity's data: the game's).
inline void xp_give_points(Experience& e, i32 points, i32 tick_count, LevelUp& heard) {
    e.progress += static_cast<float>(points) / static_cast<float>(xp_needed(e.level));
    // "Math.clamp(totalExperience + i, 0, Integer.MAX_VALUE)": the sum is an int's, and wraps before it is held.
    const i32 sum = java_add(e.total, points);
    e.total = sum < 0 ? 0 : sum;
    while (e.progress < 0.0f) {
        const float remaining = e.progress * static_cast<float>(xp_needed(e.level));
        if (e.level > 0) {
            xp_give_levels(e, -1, tick_count, heard);
            e.progress = 1.0f + remaining / static_cast<float>(xp_needed(e.level));
        } else {
            xp_give_levels(e, -1, tick_count, heard);
            e.progress = 0.0f;
        }
    }
    while (e.progress >= 1.0f) {
        e.progress = (e.progress - 1.0f) * static_cast<float>(xp_needed(e.level));
        xp_give_levels(e, 1, tick_count, heard);
        e.progress /= static_cast<float>(xp_needed(e.level));
    }
}

// ServerPlayer.setExperiencePoints: so far into the level it has, never all the way. False: nothing changed
// (and its client is not told).
inline bool xp_set_points(Experience& e, i32 amount) {
    const float limit = static_cast<float>(xp_needed(e.level));
    const float max = (limit - 1.0f) / limit;
    const float asked = static_cast<float>(amount) / limit;
    const float to = asked < 0.0f ? 0.0f : std::fmin(asked, max);  // Math.clamp(value, 0, max)
    if (to == e.progress) return false;
    e.progress = to;
    return true;
}

// ServerPlayer.setExperienceLevels. False: it has that level already.
inline bool xp_set_levels(Experience& e, i32 amount) {
    if (amount == e.level) return false;
    e.level = amount;
    return true;
}

// What `/experience query ... points` answers: "Mth.floor(experienceProgress * (float) getXpNeededForNextLevel())".
// (Of the levels a command may give there is one that needs nothing for the next, 477218606: what is then given is no number.)
inline i32 xp_points(const Experience& e) {
    return proto::floor_int(static_cast<double>(e.progress * static_cast<float>(xp_needed(e.level))));
}

// Player.getBaseExperienceReward: what one that dies leaves - seven points a level, a hundred at most.
// (Not where the rule keep_inventory holds, nor of a spectator: the caller's to say.)
constexpr i32 xp_death_reward(i32 level) {
    const i32 reward = java_mul(level, 7);
    return reward < 100 ? reward : 100;
}

// ExperienceOrb.getExperienceValue: the largest orb that `amount` points still make.
constexpr i32 orb_value(i32 amount) {
    constexpr i32 kValues[] = {2477, 1237, 617, 307, 149, 73, 37, 17, 7, 3};
    for (const i32 v : kValues)
        if (amount >= v) return v;
    return 1;
}
inline constexpr i32 kLargestOrb = orb_value(2147483647);
// How many orbs ExperienceOrb.award makes of `amount` points: of the largest as many as go into them, of the rest eleven at
// the most.
constexpr u32 orbs_in(i32 amount) {
    if (amount <= 0) return 0;
    u32 n = static_cast<u32>(amount / kLargestOrb);
    for (i32 left = amount % kLargestOrb; left > 0; ++n) left -= orb_value(left);
    return n;
}

}  // namespace server
