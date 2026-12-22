// SPDX-License-Identifier: GPL-3.0-or-later
// The eye of ender that is thrown (EnderEyeItem.use, EyeOfEnder): not written yet. The one that goes into a frame is
// server/blocks/portal_blocks.cpp's.
#include "server/game.hpp"

namespace server {

Game::Used Game::throw_ender_eye(u32, const ItemStack&, u32) { return Used::kPass; }

void Game::tick_ender_eye(u32 slot, u32) { remove_shot(slot); }

}  // namespace server
