// SPDX-License-Identifier: GPL-3.0-or-later
// Boss bars: ServerBossEvent, and the packet its setters send (ClientboundBossEventPacket). (Not built yet: nobody is told.)
#include "server/game.hpp"

namespace server {

void Game::bar_add(BossBar&, u32) {}
void Game::bar_remove(BossBar&, u32) {}
void Game::bar_remove_all(BossBar&) {}
void Game::bar_progress(BossBar&, float) {}
void Game::bar_name(BossBar&, std::span<const u8>) {}
void Game::bar_style(BossBar&, u8, u8) {}
void Game::bar_properties(BossBar&, bool, bool, bool) {}
void Game::bar_visible(BossBar&, bool) {}

}  // namespace server
