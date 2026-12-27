// SPDX-License-Identifier: GPL-3.0-or-later
// How many of a mob come at a time (MobSpawnSettings.SpawnerData.count, an IntProvider): of nearly all lists a number or one
// drawn between two, which the row says (proto::gen::spawning::Entry); else what a data pack has written there, whole.
#pragma once

#include <algorithm>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/int_provider.hpp"

#include PROTO_GEN_SPAWNING_HPP

namespace server {

// By Entry::count, from 1 on. Null: every row says it itself, as without packs. (Put in place as the server starts, with the
// rows.)
using SpawnCounts = std::vector<packs::IntProvider>;
extern constinit const SpawnCounts* spawn_counts;

// No more than this at a time, whatever a file says. Vanilla walks and tries as long as the number is, with the level standing
// still, and has no end: of a thousand none finds a place that a hundred did not.
inline constexpr i32 kMostAtATime = 1024;

// "spawnerData.count().sample(random)".
inline i32 spawn_count(const proto::gen::spawning::Entry& entry, const packs::Draws& draws) {
    i32 drawn = entry.min;
    if (UNLIKELY(entry.count != 0)) {
        drawn = (*spawn_counts)[entry.count - 1u].sample(draws);
        if (draws.threw) return 0;
    } else if (entry.min != entry.max) {
        drawn += draws.next_int(draws.user, entry.max - entry.min + 1);
    }
    return std::min(drawn, kMostAtATime);
}

}  // namespace server
