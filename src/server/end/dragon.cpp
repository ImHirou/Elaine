// SPDX-License-Identifier: GPL-3.0-or-later
// The dragon of the end: EnderDragon, its parts and its phases. (Not built yet.)
#include "server/game.hpp"

namespace server {

u32 Game::spawn_dragon(double, double, double, float, u8) { return kNone; }
bool Game::hurt_dragon(u32, u32, const DamageSource&, float) { return false; }
void Game::dragon_lost_crystal(u32, entity::Handle, proto::BlockPos, const DamageSource&) {}

}  // namespace server
