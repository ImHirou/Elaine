// SPDX-License-Identifier: GPL-3.0-or-later
// A trident that is thrown (ThrownTrident, TridentItem): not written yet. What every shot has is
// server/entities/projectiles.cpp's.
#include "server/game.hpp"

namespace server {

Game::Used Game::use_trident(u32, const ItemStack&, u32) { return Used::kPass; }

void Game::release_trident(u32, u32, i32) {}

void Game::tick_trident(u32 slot, u32) { remove_shot(slot); }

bool Game::trident_hit_entity(u32 slot, entity::Handle, const double[3]) {
    remove_shot(slot);
    return false;
}

}  // namespace server
