// SPDX-License-Identifier: GPL-3.0-or-later
// What a merchant comes to sell: a TradeSet of the jar (gen::trades, tools/mcgen/gen_trades.py) drawn from - AbstractVillager.
// addOffersFromTradeSet, VillagerTrade.getOffer. A function of what it is given, so that it can be asked without a game; whose
// offers they are, and the maps some of them are (which have to be looked for), is server/mobs/merchants.cpp's.
#pragma once

#include <string_view>

#include "base/types.hpp"
#include "item/trading.hpp"
#include "server/items/loot.hpp"

namespace server::trades {

inline constexpr u32 kNoSet = ~0u;
inline constexpr u8 kNoKind = 0xFF;

// VillagerProfession.getTrades(level): what a profession comes to sell on this level, 1 to 5; kNoSet: nothing, as on any other.
u32 set_of(u32 profession, i32 level);
inline constexpr u32 kWanderingSets = 3;
u32 wandering_set(u32 i);                 // WanderingTrader.updateTrades' three, in their order
std::string_view set_name(u32 set);       // "minecraft:trade_set/armorer/level_1": the random sequence it is drawn by
u32 find_set(std::string_view sequence);  // ...and the set of that name, kNoSet: there is none
u32 set_count();

// Draws the set's offers onto the end of `out`. `ctx`: the source of its sequence, an ORIGIN (`biome`, `make_map`) - and nothing
// of the rest, but that it says `priced` itself. `kind`: the villager_type of who sells (VILLAGER_VARIANT; kNoKind: it is no
// villager), which some trades ask for.
void add_offers(const loot::Context& ctx, u32 set, u8 kind, item::Offers& out);

}  // namespace server::trades
