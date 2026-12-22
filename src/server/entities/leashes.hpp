// SPDX-License-Identifier: GPL-3.0-or-later
// Leads: what the game keeps of them beside entity/leads.hpp. The rules are docs/conventions/leashes.md's, the code
// server/entities/leashes.cpp's.
#pragma once

#include "base/types.hpp"
#include "proto/wire.hpp"

namespace server {

// A knot, and the pass over the entities in which it looks whether its fence is there still.
struct KnotCheck {
    u64 who = 0;  // an entity handle
    u64 due = 0;
};

namespace leash {

// BlockAttachedEntity.tick, "if (this.ticksSinceLastCheck++ < 100) return; this.ticksSinceLastCheck = 0": one tick in a
// hundred and one.
inline constexpr u64 kKnotLooks = 101;
inline constexpr double kKnotUp = 0.375;      // LeashFenceKnotEntity.OFFSET_Y
inline constexpr double kArea = 32.0;         // Leashable.leashableInArea: "AABB.ofSize(pos, 32.0, 32.0, 32.0)"
inline constexpr u64 kWaits = 100;            // restoreLeashFromSave: "if (entity.tickCount > 100)"
inline constexpr u64 kFlagsEvery = 5;         // Mob.tick: "if (this.tickCount % 5 == 0) this.updateControlFlags()"
inline constexpr double kMomentBelow = -0.5;  // Entity.checkFallDistanceAccumulation

// Where the knot of the fence at `pos` is (recalculateBoundingBox).
inline void knot_place(proto::BlockPos pos, double at[3]) {
    at[0] = static_cast<double>(pos.x) + 0.5, at[1] = static_cast<double>(pos.y) + kKnotUp,
    at[2] = static_cast<double>(pos.z) + 0.5;
}

}  // namespace leash

}  // namespace server
