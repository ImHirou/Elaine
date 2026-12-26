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
//   kSeesCredits  a player is shown the credits: out of every level, and another ServerPlayer when it is back - whom it
//               leads in the other dimensions is let go of (server/entities/leashes.cpp). Its pearls fly on.
//   kMapWatch   the players of game `from` that carry map `map`, which is not that game's to draw: a MapData::Said
//               (server/items/maps.hpp) for each follows (none: nobody there carries it any more), and for who has just
//               taken it on to a third dimension. The game whose map it is sends all of it (`whole`: that game has nothing
//               of it yet), and from then on what changes on it: it is told to all the others until that one has
//               answered, and to that one from there on.
//   kMapPart    ...which is this: a MapPart and its bytes (server/items/maps.hpp), for the game that watches.
//   kMapBanner  a map that is not game `from`'s was used on a banner there (MapItem.useOn): a MapBannerSaid and its name
//               (server/items/maps.hpp), for the game whose map it is - for every other, while `from` does not know whose.
//   kSays       something for the player `who`, who is elsewhere to read. `whole`: a system message, its text encoded
//               (ServerPlayer.sendSystemMessage; TamableAnimal.die: what an animal of its died of - server/mobs/tame.cpp), or a
//               chat message (sendChatMessage; `/msg`): the frame of one that is nobody's, or, of a player's, what
//               MailKind::kChat has.
//   kSeeks      a spectator, `who`, wants to be where the entity is whose UUID follows (teleport_to_entity), and that is not in
//               its dimension: to the game that has it, if it is a player, or to every other.
//   kSeen       ...here it is: `x`, `y`, `z`, and its yaw and its pitch behind the note. To the game that asked.
//   kHookGone   the fishing hook `hook` is no more (server/entities/fishing.cpp). To the game that has it: its player, who is
//               elsewhere, has drawn it in from there. To the game that has its player `who`: it went by itself.
//   kPlaceFree  who held a point of interest of dimension `to` gives it back from another one: a villager whose bed or workplace
//               is there died here, or is somebody else now (Villager.releasePoi: "server.getLevel(memory.dimension())"). `x`,
//               `y`, `z`: its block; `map`: what has to be there still for it (world::poi::Types). (server/mobs/villages.cpp)
#include "base/types.hpp"

namespace server {

struct Note {
    enum Kind : u8 {
        kPull,
        kOwnerDied,
        kMapWatch,
        kMapPart,
        kMapBanner,
        kHookGone,
        kSeesCredits,
        kSays,
        kPlaceFree,
        kSeeks,
        kSeen,
    };
    enum Says : u8 { kText, kFrame, kWords };             // kSays, `whole`
    enum To : u8 { kEveryOther = 0xFF, kWhoHas = 0xFE };  // ...or a dimension's index
    u8 kind = 0;
    u8 from = 0;  // the dimension that wrote it
    u8 to = kEveryOther;
    u8 hops = 0;  // kPull, kHookGone, kSays: how often a game handed it back (a player that is nowhere is not asked for for ever)
    u32 map = 0;
    u64 who_hi = 0, who_lo = 0;
    // kPull: where the pearl was as its last tick began, in dimension `home`; whether an endermite is left where
    // its owner stood (one time in twenty: drawn where the pearl landed), and whether the pearl had come through
    // a portal a moment ago (Entity.isOnPortalCooldown: its owner is then not taken by the portal it lands in).
    double x = 0, y = 0, z = 0;
    u8 home = 0;
    u8 mite = 0, cooldown = 0;
    u8 whole = 0;  // kMapWatch, kSays
    u8 pad[4] = {};
    u64 hook = 0;  // kHookGone: an entity::Handle, which names the dimension it is one of
};

}  // namespace server
