// SPDX-License-Identifier: GPL-3.0-or-later
// Horses, donkeys, mules, the dead ones and the llamas (AbstractHorse and its classes, but a camel's own: mob_camel.cpp): not
// written yet.
#include "server/mobs/horses.hpp"

#include "server/game.hpp"

namespace server {

void Game::horse_made(u32) {}

void Game::horse_gone(u32 slot) { holds_.drop(slot); }

Game::Used Game::horse_interact(u32, u32, u32) { return Used::kPass; }

void Game::horse_ridden(u32, u32) {}

void Game::horse_boarded(u32, u32) {}

float Game::horse_stand_anim(u32) const { return 0.0f; }

bool Game::horse_jumps(u32) const { return false; }

void Game::horse_jump(u32, i32) {}

void Game::horse_jump_ends(u32) {}

void Game::open_horse_inventory(u32, u32) {}

bool Game::dispense_chest(proto::BlockPos) { return false; }

void Game::read_horse_tag(u32, nbt::Tag, EntityTag&) {}

void Game::take_horse_tag(u32, HorseTag&&) {}

void Game::write_horse_tag(u32, nbt::Writer&, bool) const {}

}  // namespace server
