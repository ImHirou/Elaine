// SPDX-License-Identifier: GPL-3.0-or-later
// Wind charges (AbstractWindCharge, WindCharge, BreezeWindCharge, WindChargeItem): not written yet.
#include "server/game.hpp"

namespace server {

Game::Used Game::use_wind_charge(u32, const ItemStack&, u32) { return Used::kPass; }

void Game::tick_wind_charge(u32 slot, u32) { remove_shot(slot); }

void Game::wind_charge_hit(u32 slot, entity::Handle, const double[3], const world::ClipHit*) { remove_shot(slot); }

}  // namespace server
