// SPDX-License-Identifier: GPL-3.0-or-later
// The fight with the dragon of the end: EnderDragonFight. (Not built yet: there is none, and all of this answers so.)
#include "server/game.hpp"

namespace server {

bool Game::has_dragon_fight() const { return false; }
bool Game::fights_with(u32) const { return false; }
i32 Game::alive_crystals() const { return 0; }
bool Game::dragon_was_killed_before() const { return false; }
void Game::fight_sees_dragon(u32) {}
void Game::fight_dragon_killed(u32) {}
void Game::crystal_destroyed(u32, const DamageSource&) {}
void Game::try_respawn_dragon() {}

}  // namespace server
