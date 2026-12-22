// SPDX-License-Identifier: GPL-3.0-or-later
// Boats and rafts, with a chest or without (AbstractBoat, BoatItem, BoatDispenseItemBehavior): not written yet - one is there, is
// a wall and stays where it was put.
#include "server/entities/boats.hpp"

#include "server/game.hpp"

namespace server {

void Game::boat_made(u32 slot) { boats_.make(slot); }

void Game::boat_gone(u32 slot) { boats_.drop(slot); }

void Game::tick_boat(u32, u32) {}

Game::Used Game::boat_interact(u32, u32, u32) { return Used::kPass; }

void Game::boat_paddles(u32, u32, bool, bool) {}

void Game::boat_pushed(u32, u32) {}

void Game::boat_turns_rider(u32, u32) {}

bool Game::boat_eyes_in_water(u32) const { return false; }

void Game::boat_moved(u32, double, bool) {}

Game::Used Game::use_boat(u32, const ItemStack&, u32) { return Used::kPass; }

bool Game::dispense_boat(proto::BlockPos, u32, const ItemStack&) { return false; }

void Game::read_boat_tag(u32, nbt::Tag, EntityTag&) {}

void Game::take_boat_tag(u32, BoatTag&&) {}

void Game::write_boat_tag(u32, nbt::Writer&, bool) const {}

}  // namespace server
