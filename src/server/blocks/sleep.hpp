// SPDX-License-Identifier: GPL-3.0-or-later
// How many must sleep for a night to pass: net.minecraft.server.players.SleepStatus, as pure
// functions over its two counts. The game counts (Game::update_sleeping_player_list) and asks
// (Game::tick_sleep_status); the arithmetic is here, vanilla's as it is written - an int product
// that may wrap, a float division, Mth.ceil.
#pragma once

#include <algorithm>

#include "base/types.hpp"

namespace server::sleep {

struct Status {
    i32 active = 0;    // activePlayers: who is in the level and no spectator
    i32 sleeping = 0;  // sleepingPlayers: who of them lies in a bed
};

// sleepersNeeded: "Math.max(1, Mth.ceil((float) (activePlayers * percentage) / 100.0f))"
constexpr i32 sleepers_needed(const Status& s, i32 percentage) {
    const float share = static_cast<float>(static_cast<i32>(static_cast<u32>(s.active) * static_cast<u32>(percentage))) / 100.0f;
    const i32 whole = static_cast<i32>(share);  // Mth.ceil
    return std::max(1, share > static_cast<float>(whole) ? whole + 1 : whole);
}

// areEnoughSleeping
constexpr bool enough_sleeping(const Status& s, i32 percentage) { return s.sleeping >= sleepers_needed(s, percentage); }

// areEnoughDeepSleeping: `deep` is how many sleep long enough (Player.isSleepingLongEnough).
constexpr bool enough_deep_sleeping(const Status& s, i32 percentage, i32 deep) { return deep >= sleepers_needed(s, percentage); }

// update: the counts as they are now. True: somebody sleeps or slept, and a count is another
// than it was - which is when everyone is told.
constexpr bool update(Status& s, i32 active, i32 sleeping) {
    const Status old = s;
    s = {active, sleeping};
    return (old.sleeping > 0 || s.sleeping > 0) && (old.active != s.active || old.sleeping != s.sleeping);
}

// ServerLevel.canSleepThroughNights: a rule of more than everyone lets no night pass.
constexpr bool can_sleep_through_nights(i32 percentage) { return percentage <= 100; }

}  // namespace server::sleep
