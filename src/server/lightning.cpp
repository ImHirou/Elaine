// SPDX-License-Identifier: GPL-3.0-or-later
// Lightning (LightningBolt, ServerLevel.tickThunder), and what it does to whom it strikes (Entity.thunderHit): not written yet.
#include "server/game.hpp"

namespace server {

u32 Game::strike_lightning(double, double, double, u32, bool) { return kNone; }

void Game::struck_by_lightning(u32, u32) {}

void Game::tick_lightning(u32, u32) {}

}  // namespace server
