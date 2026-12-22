// SPDX-License-Identifier: GPL-3.0-or-later
// Carts (AbstractMinecart, OldMinecartBehavior, the seven kinds, MinecartItem, MinecartDispenseItemBehavior): not written yet -
// one is there and stays where it was put.
#include "server/entities/minecarts.hpp"

#include "server/game.hpp"

namespace server {

void Game::cart_made(u32 slot) { carts_.make(slot); }

void Game::cart_gone(u32 slot) { carts_.drop(slot); }

void Game::tick_minecart(u32, u32) {}

Game::Used Game::cart_interact(u32, u32, u32) { return Used::kPass; }

void Game::cart_pushed(u32, u32) {}

u32 Game::cart_direction(u32 row) const { return horizontal_direction(ents_.yaw[row]); }

bool Game::cart_breaks_of(u32, const entity::DamageSource&) { return false; }

bool Game::cart_destroyed(u32, const entity::DamageSource&) { return false; }

Game::Used Game::use_minecart_on(u32, const proto::sb::UseItemOn&, const ItemStack&) { return Used::kPass; }

bool Game::dispense_minecart(proto::BlockPos, u32, const ItemStack&) { return false; }

void Game::read_cart_tag(u32, nbt::Tag, EntityTag&) {}

void Game::take_cart_tag(u32, CartTag&&) {}

void Game::write_cart_tag(u32, nbt::Writer&, bool) const {}

}  // namespace server
