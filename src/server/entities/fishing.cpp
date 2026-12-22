// SPDX-License-Identifier: GPL-3.0-or-later
// Fishing (FishingRodItem, FishingHook): not written yet.
#include "server/game.hpp"

namespace server {

Game::Used Game::use_fishing_rod(u32, const ItemStack&, u32) { return Used::kPass; }

void Game::tick_fishing_hook(u32 slot, u32) { remove_shot(slot); }

void Game::fishing_hook_gone(u32) {}

}  // namespace server
