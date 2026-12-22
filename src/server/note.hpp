// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What one game tells another of something that is neither a player's travel nor a command (docs/conventions/
// dimensions.md, step 8). MailKind::kNote begins with a Note; what follows is its kind's own. It goes through
// the hub, which reads the header alone and hands the bytes on - to the game `to` names, to every other game, or
// to the game that has the player `who` (the roster is the hub's: a player that has gone on since is where the
// hub says).
//
//   kPull       a pearl landed in dimension `home`, and who threw it is not there: "send me this one, to arrive
//               so" (ThrownEnderpearl.onHit, of an owner in another level). The game that has the player sends it
//               (a kExact arrival with what a pearl does to it once it stands), or - if it has left that game in
//               the meantime - hands the note back to the hub, which knows where it went.
//   kOwnerDied  a player died: its pearls in the other dimensions are gone (ThrownEnderpearl.tick, the game rule
//               ender_pearls_vanish_on_death - which asks whether the owner lives, wherever it is).
//   kMapWatch   the players of game `from` that carry map `map`, which is not that game's to draw: their names
//               follow, each ended by a 0 (none: nobody there carries it any more) - and of who has just taken it on
//               to a third dimension, that (MapData::take_word, hear_word). The game whose map it is sends all of
//               it (`whole`: that game has nothing of it yet), and from then on what changes on it: it is told to all
//               the others until that one has answered, and to that one from there on.
//   kMapPart    ...which is this: a MapPart and its bytes (server/items/maps.hpp), for the game that watches.
#include "base/types.hpp"

namespace server {

struct Note {
    enum Kind : u8 { kPull, kOwnerDied, kMapWatch, kMapPart };
    enum To : u8 { kEveryOther = 0xFF, kWhoHas = 0xFE };  // ...or a dimension's index
    u8 kind = 0;
    u8 from = 0;  // the dimension that wrote it
    u8 to = kEveryOther;
    u8 hops = 0;  // kPull: how often a game handed it back (a player that is nowhere is not asked for for ever)
    u32 map = 0;
    u64 who_hi = 0, who_lo = 0;
    // kPull: where the pearl was as its last tick began, in dimension `home`; whether an endermite is left where
    // its owner stood (one time in twenty: drawn where the pearl landed), and whether the pearl had come through
    // a portal a moment ago (Entity.isOnPortalCooldown: its owner is then not taken by the portal it lands in).
    double x = 0, y = 0, z = 0;
    u8 home = 0;
    u8 mite = 0, cooldown = 0;
    u8 whole = 0;  // kMapWatch
    u8 pad[4] = {};
};

}  // namespace server
