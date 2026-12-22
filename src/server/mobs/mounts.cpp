// SPDX-License-Identifier: GPL-3.0-or-later
// What is ridden and is no horse with a mind of its own (Pig, Strider and their ItemBasedSteering, FoodOnAStickItem; Camel's
// dash): not written yet.
#include "server/mobs/mounts.hpp"

#include "server/game.hpp"

namespace server {

Game::Used Game::mount_interact(u32, u32, u32) { return Used::kPass; }

void Game::mount_ridden(u32, u32) {}

void Game::mount_step(u32, u32) {}

void Game::mount_gone(u32 slot) { steering_.drop(slot), dashes_.drop(slot); }

bool Game::mount_jumps(u32) const { return false; }

void Game::mount_jump(u32, i32) {}

void Game::mount_jump_ends(u32) {}

Game::Used Game::use_food_on_stick(u32, const ItemStack&, u32) { return Used::kPass; }

}  // namespace server
