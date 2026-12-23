// SPDX-License-Identifier: GPL-3.0-or-later
// Advancements (docs/conventions/records.md, "Advancements").
#include "server/records/advancements.hpp"

#include "server/game.hpp"

namespace server {

bool Advancements::listening(u32) const { return false; }
bool Advancements::done(u32) const { return false; }
void Advancements::save(base::ByteBuf&) const {}
bool Advancements::load(std::span<const u8>) { return true; }

void Game::begin_advancements(u32) {}
bool Game::award_criterion(u32, u32) { return false; }
bool Game::revoke_criterion(u32, u32) { return false; }
void Game::flush_advancements(u32, bool) {}

}  // namespace server
