// SPDX-License-Identifier: GPL-3.0-or-later
// How far a player has gone in what it is in the middle of, and who is credited with a death (docs/conventions/records.md, "What
// a body, a fight and a death say"): what of ServerPlayer keeps a place until a trigger asks how far off it is -
// trackStartFallingPosition, trackEnteredOrExitedLavaOnVehicle, resetFallDistance, triggerDimensionChangeTriggers, the levitation
// of onEffectAdded -, and LivingEntity.getKillCredit with Entity.awardKillScore. The places are the player's: Player::deeds
// (server/records/deeds.hpp).
#pragma once

#include "server/game.hpp"

namespace server {

struct Game::Tracks {
    // ServerPlayer.tick, of a player that is in the level: the triggers of who levitates, begins to fall, rides through lava.
    static void tick(Game& g, u32 pi);

    // Entity.resetFallDistance, of anybody whose fall the game ends: of a player ServerPlayer's, which tells how far it fell.
    // (What the physics ends it says itself - phys::Body::fall_over -, and `moved` below takes that.)
    static void reset_fall_distance(Game& g, u32 row) {
        g.movers_[g.ents_.slot[row]].body.fall_distance = 0;
        if (row < g.players_.size() && UNLIKELY(g.players_[row].deeds.falls_from.set)) fall_over(g, row);
    }
    // Behind whatever physics a player's body went through: has a fall ended in it? `from`: where that way began, of a packet's.
    static void moved(Game& g, u32 pi, const double* from = nullptr) {
        const u8 over = std::exchange(g.movers_[g.ents_.slot[pi]].body.fall_over, u8{0});
        if (UNLIKELY(g.players_[pi].deeds.falls_from.set) && over) fall_over(g, pi, over & phys::kFallOverAhead ? from : nullptr);
    }

    // ServerPlayer.onExplosionHit: thrown by what is in the slot `by` (kNone: "explosionCausedBy == null").
    static void thrown(Game& g, u32 pi, u32 by);
    // ServerPlayer.onEffectAdded and onEffectsRemoved, of levitation.
    static void levitates(Game& g, u32 pi, bool begins);
    // ServerPlayer.teleport's "enteredNetherPosition = position()", and triggerDimensionChangeTriggers: it is here now, and was
    // at `left` in the dimension `from`.
    static void changed_dimension(Game& g, u32 pi, u32 from, const double (&left)[3]);

    // LivingEntity.getKillCredit: the player whose hit it remembers, or else who hurt it last - dying itself or not. kNone:
    // nobody
    // - or a player who is in another dimension by now, whom vanilla would find there.
    static u32 kill_credit(Game& g, u32 row);
    // "killer.awardKillScore(victim, killingBlow)": Entity's, and ServerPlayer's around it.
    static void award_kill_score(Game& g, u32 killer, u32 victim, const DamageSource& blow);

  private:
    static void fall_over(Game& g, u32 pi, const double* at = nullptr);
};

}  // namespace server
