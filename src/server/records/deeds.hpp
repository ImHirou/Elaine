// SPDX-License-Identifier: GPL-3.0-or-later
// What a player is in the middle of, for the triggers that ask how far it went: ServerPlayer's startingToFallPosition,
// levitationStartPos, enteredNetherPosition, enteredLavaOnVehiclePosition, currentExplosionImpactPos and what goes with them
// (docs/conventions/records.md, "What a body, a fight and a death say").
//
// A few places and one count of the player's own ticks (Player::ticks): no row, no handle and no tick of a game, so it goes
// along to another dimension as it is. Written and asked by Game::Tracks alone (server/records/tracks.hpp).
#pragma once

#include <cmath>

#include "base/types.hpp"
#include "proto/entity_codec.hpp"

namespace server {

struct Deeds {
    // A Vec3 that may be null.
    struct Place {
        bool set = false;
        double at[3] = {0, 0, 0};
        void put(double x, double y, double z) { set = true, at[0] = x, at[1] = y, at[2] = z; }
    };
    Place falls_from;         // startingToFallPosition: where it was as its tick first found that it falls
    Place levitates_from;     // levitationStartPos...
    i32 levitates_since = 0;  // ...and levitationStartTime, of its own ticks
    Place rides_from;         // enteredLavaOnVehiclePosition: where what it rides came into the lava it is in
    // enteredNetherPosition: where in the overworld it left for the nether - in its file, and kept through a death.
    Place left_for_nether;
    // currentExplosionImpactPos: where it was as a blast threw it, until it begins to fall - in its file, and kept through a
    // death. ...and currentExplosionCause: what blew up, or who called the blast - as what it was, kNothing: null, and by its
    // handle (entity::Handle) for as long as it is there. Vanilla holds it as it was, though it be gone.
    static constexpr u32 kNothing = ~0u;
    Place thrown_at;
    u32 thrown_by = kNothing;
    u64 thrown_by_whom = 0;

    // Who has died is another ServerPlayer: restoreFrom hands on what the nether and a blast left, and nothing else.
    void next_life() { falls_from.set = levitates_from.set = rides_from.set = false; }
};

// "Math.round(damage * 10.0f)": a statistic counts a hit in tenths of a point.
inline i32 tenths(float damage) { return proto::floor_int(static_cast<double>(damage * 10.0f) + 0.5); }

}  // namespace server
