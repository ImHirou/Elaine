// SPDX-License-Identifier: GPL-3.0-or-later
// What the rest of the game asks of piglins (server/mobs/mob_piglins.cpp).
#pragma once

#include "base/types.hpp"

namespace server {

class Game;

namespace piglins {

// PiglinAi.angerNearbyPiglins(level, player, onlyIfTheySeeThePlayer): every idle piglin within sixteen blocks of who has taken
// what is theirs - or, `only_if_they_see`, looked into it - is angry at them. Asked where vanilla asks, behind the opening:
// a chest of any kind, a barrel, a shulker box, an ender chest, a boat or a cart with a chest. (A hopper, a dispenser, a
// furnace is nobody's gold.)
void anger_nearby(Game& g, u32 pi, bool only_if_they_see);
// BlockTags.GUARDED_BY_PIGLINS: what no player breaks unpunished, seen or not (Block.playerWillDestroy).
bool guarded(u32 block);

}  // namespace piglins
}  // namespace server
