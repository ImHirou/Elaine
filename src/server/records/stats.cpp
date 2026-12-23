// SPDX-License-Identifier: GPL-3.0-or-later
// Statistics (docs/conventions/records.md, "Statistics").
#include "server/records/stats.hpp"

#include "server/game.hpp"

namespace server {

i32 Stats::get(stat::Id) const { return 0; }
void Stats::set(stat::Id, i32) {}
i32 Stats::add(stat::Id, i32) { return 0; }
void Stats::save(base::ByteBuf&) const {}
bool Stats::load(std::span<const u8>) { return true; }

void Game::award_stat(u32, stat::Id, i32) {}
void Game::reset_stat(u32, stat::Id) {}
void Game::send_stats(u32) {}

}  // namespace server
