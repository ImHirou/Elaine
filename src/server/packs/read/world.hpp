// SPDX-License-Identifier: GPL-3.0-or-later
// What the readers of worldgen/ have of one another. They run one behind the other, in the order of their kinds' rows
// (server/packs/kinds.cpp: features, placed features and carvers, then biomes), and each hands its tables to Once::rows as it
// is through: whoever comes later finds them there. So a biome names a placed feature by its number, and gets its row.
//
// What is written out where another file names it (RegistryCodecs.holder with a codec, holderSet) is read by whoever reads the
// kind, into a row more: the `written_out_...` here, each its reader's own. They may be called when that reader has long handed
// its tables on, by any reader behind it: what they make goes behind what is there, and there it is found.
#pragma once

#include <span>
#include <vector>

#include "base/live.hpp"
#include "base/types.hpp"
#include "server/packs/once.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

// A table as it will be, as far as the readers have come: what one of them made for it, or the program's own.
template <class T>
std::span<const T> so_far(const Once& made, const base::Rows<T>& table) {
    const std::span<const T> its = made.rows.made_for(table);
    return its.empty() ? std::span<const T>(table.data(), table.size()) : its;
}

// PlacedFeature.DIRECT_CODEC, of a record that stands where a placed feature is named: its row of ft::kPlaced, a new one each
// time - with it its row of ft::kPlacedMeal, and in ft::kPlacedNames "". Numbers::kNone, and the record says what is wrong.
// (Whose it is: the reader of worldgen/placed_feature. An entry of that registry has the row ft::kPlacedOf says.)
u32 written_out_placed_feature(const Reading& r, Record& its, Once& made);
// WorldCarver.DIRECT_CODEC, likewise: a row of wg::kCarvers. (The reader of worldgen/carver; an entry's row: wg::kCarverOf.)
u32 written_out_carver(const Reading& r, Record& its, Once& made);

}  // namespace server::packs
