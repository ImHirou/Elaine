// SPDX-License-Identifier: GPL-3.0-or-later
// The locator bar, the game's side of it: who of a dimension is transmitted and who receives, and since when; the icon of each;
// the rule `locator_bar`; `/waypoint`. What anybody is told of whom is worked out by `Waypoints` (server/waypoints.hpp), once a
// tick
// (`tick`). docs/conventions/waypoints.md.
#pragma once

#include "server/commands/command.hpp"
#include "server/game.hpp"

namespace server {

struct Game::Locator {
    // ---- a player's row in the table, and the level
    static void seated(Game& g, bool body) {  // the last of the players is a new one; `body`: it is in the level
        g.waypoints_.seat();
        if (body) enters(g, g.waypoints_.receivers() - 1);
    }
    static void unseated(Game& g, u32 pi) {  // ...and `pi` is none any more: the last one has its row
        leaves(g, pi);
        g.waypoints_.unseat(pi);
    }
    // ServerLevel.EntityCallbacks.onTrackingStart, of a player - looked at as this tick ends, when it is all it is to be.
    static void enters(Game& g, u32 pi) { g.waypoints_.set_enters(pi, true); }
    // ...onTrackingEnd: "getWaypointManager().removePlayer(player)". What it is told is behind what else leaving tells it.
    static void leaves(Game& g, u32 pi);
    // LivingEntity.onRemoval, of what is no player.
    static void gone(Game& g, u32 slot) {
        if (UNLIKELY(slot < g.waypoint_of_.size() && g.waypoint_of_[slot] != 0)) untrack(g, slot);
    }

    // ---- what changes of anybody
    // One of its two ranges is another (Game::attribute_changed): whoever asks how far it is goes by that at once...
    static void range_written(Game& g, u32 row, u32 attribute);
    // ...and with the end of its tick it is transmitted, or receives, from then on or no more (onAttributeUpdated).
    static void changed(Game& g, u32 row);
    // Somebody joined a team, or left one, or a team is another (Game::follow_teams).
    static void teams_changed(Game& g);
    static void switched(Game& g, bool on);  // the rule `locator_bar`: MinecraftServer.onGameRuleChanged

    // Behind everything a tick does to anybody: where everybody is now, and what is news of that.
    static void tick(Game& g);

    // ---- LivingEntity.locatorBarIcon: `locator_bar_icon` in a tag (Waypoint.Icon.CODEC)
    static void read_icon(nbt::Tag tag, entity::WaypointIcon& out);
    static void write_icon(const Game& g, u32 row, nbt::Writer& w);  // nothing, of whom has none of its own
    static void take_icon(Game& g, u32 row, const entity::WaypointIcon& icon);

    // ---- /waypoint (server/commands/waypoint.cpp)
    static i32 list(cmd::Invocation& in);
    static i32 modify(cmd::Invocation& in, u32 slot);  // of the entity in that slot

  private:
    static u32 column(const Game& g, u32 slot) {
        return slot < g.waypoint_of_.size() ? g.waypoint_of_[slot] - 1 : Waypoints::kNone;  // (0 - 1: none)
    }
    static void track(Game& g, u32 row);
    static void untrack(Game& g, u32 slot);
    static void dress(Game& g, u32 s, u32 row);
    static void admit(Game& g, u32 pi);
};

}  // namespace server
