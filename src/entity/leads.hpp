// SPDX-License-Identifier: GPL-3.0-or-later
// Who is on a lead, and at whose end (Leashable.LeashData), and what a mob may not stray from (Mob.homePosition, homeRadius),
// by entity slot beside the entity table. docs/conventions/leashes.md.
//
// Few entities have either, so neither is a column nor in what a tag says of one (Cold): who has none pays a test of `none()`
// for all there are. Read them freely (Store::leads, Store::homes); what changes one is the game's
// (server/entities/leashes.cpp), where what follows from it follows - who is told, a knot that nothing holds to any more.
// Tick thread only.
#pragma once

#include "base/types.hpp"

namespace entity {

struct Lead {
    // Where the other end is.
    //   kHeld    in the level (leashHolder): `holder`. One that is not to be found is gone, and the lead falls with the next
    //            tick of who is on it.
    //   kAway    a player's who is in another dimension: vanilla's ServerPlayer is one object wherever it is, so the lead
    //            stays as it is until that one is back - or is no more.
    //   kSaid    a tag says whose it is, by a UUID, and who that is has not been found yet (delayedLeashInfo, left)
    //   kFence   ...or which block it is tied to, whose knot is not made yet (right)
    enum At : u8 { kHeld, kAway, kSaid, kFence };
    At at = kHeld;
    bool player = false;  // the holder is a player ("getLeashHolder() instanceof Player"), here or away
    bool knot = false;    // ...or a knot (LeashFenceKnotEntity): it is saved as the block that is at
    i32 net_id = 0;       // the holder's network id: what whoever comes to see who is led is told
    u64 holder = 0;       // ...and its handle
    Uuid who{};           // its UUID - or the one that was said
    i32 block[3] = {0, 0, 0};
    double angular_momentum = 0;  // LeashData.angularMomentum: how fast it is being turned, in degrees a tick
    bool held() const { return at == kHeld || at == kAway; }  // Leashable.isLeashed
};

// Mob.homePosition and homeRadius (which is any int but -1: hasHome).
struct Home {
    i32 at[3] = {0, 0, 0};
    i32 radius = 0;
};

}  // namespace entity
