// SPDX-License-Identifier: GPL-3.0-or-later
// What is lit and put out where it stands - a candle, a cake with one, a campfire: by its tags and the properties it has, as
// whoever comes to it from outside asks (a lighter, a bottle that breaks, a dispenser). What the three do of themselves goes by
// their class (candles.cpp, campfires.cpp).
#pragma once

#include "world/block.hpp"

namespace server::lit {

using world::BlockState;

// BlockStateProperties.LIT, WATERLOGGED: true, false. kNoId: it has none.
inline bool has(BlockState s, std::string_view property) { return world::property_value(s, property) != world::kNoId; }
inline bool says(BlockState s, std::string_view property) { return world::property_value(s, property) == 0; }

// CandleBlock.canLight, CampfireBlock.canLight: of a tag, with both properties, neither lit nor wet.
inline bool dry_and_dark(BlockState s, world::tag::Block of) {
    return world::is(s, of) && has(s, "lit") && has(s, "waterlogged") && !says(s, "lit") && !says(s, "waterlogged");
}
// CandleBlock.canLight(state) || CandleCakeBlock.canLight(state)
inline bool candle_can_be(BlockState s) {
    return dry_and_dark(s, world::tag::block::kCandles) ||
           (world::is(s, world::tag::block::kCandleCakes) && has(s, "lit") && !says(s, "lit"));
}
inline bool campfire_can_be(BlockState s) { return dry_and_dark(s, world::tag::block::kCampfires); }
// AbstractCandleBlock.isLit, CampfireBlock.isLitCampfire
inline bool candle_is(BlockState s) {
    return (world::is(s, world::tag::block::kCandles) || world::is(s, world::tag::block::kCandleCakes)) && says(s, "lit");
}
inline bool campfire_is(BlockState s) { return world::is(s, world::tag::block::kCampfires) && says(s, "lit"); }

inline BlockState with(BlockState s, bool lit) { return world::with_property(s, "lit", lit ? 0 : 1); }

}  // namespace server::lit
