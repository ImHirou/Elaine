// SPDX-License-Identifier: GPL-3.0-or-later
// The crystals of the end: EndCrystal, and the item that puts one down (EndCrystalItem). (Not built yet.)
#include "server/game.hpp"

namespace server {

u32 Game::spawn_crystal(double, double, double, float, bool, const proto::BlockPos*, bool) { return kNone; }
void Game::set_beam_target(u32, const proto::BlockPos*) {}
void Game::crystals_in(const world::Aabb&, std::vector<u32>& rows) const { rows.clear(); }

}  // namespace server
