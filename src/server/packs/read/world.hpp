// SPDX-License-Identifier: GPL-3.0-or-later
// What a reader of worldgen/ has of another's kind: the row of a table that an entry stands for where a biome names it - by its
// name, or written out in its place (RegistryCodecs.holder with a codec, holderSet), which is a row more each time. Each is the
// kind's own reader's to answer: a biome asks nothing else of it, and does not look into its tables.
//
// Of a list of them vanilla keeps what of an element could be read (Codec.promotePartial over ListCodec's partial result): one
// that is written out with a mistake in one of its placements is placed without that. Here it is right as a whole or none, and
// the log says which: `written_out_...` owes nothing of what it could read.
#pragma once

#include <span>
#include <string>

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

// The row of ft::kPlaced of an entry of worldgen/placed_feature, by its number. Numbers::kNone: there is none, and `why` says so.
u32 row_of_placed_feature(const Reading& r, Once& made, u32 number, std::string& why);
// PlacedFeature.DIRECT_CODEC, of a record that stands where a placed feature is named: its row of ft::kPlaced, a new one each
// time - with it its row of ft::kPlacedMeal, and in ft::kPlacedNames "". Numbers::kNone, and the record says what is wrong.
// (Whose it is: the reader of worldgen/placed_feature. An entry of that registry has the row ft::kPlacedOf says.)
u32 written_out_placed_feature(const Reading& r, Record& its, Once& made);
// The row of wg::kCarvers of an entry of worldgen/carver; and WorldCarver.DIRECT_CODEC, likewise: a row of wg::kCarvers. (The
// reader of worldgen/carver; an entry's row: wg::kCarverOf.)
u32 row_of_carver(const Reading& r, Once& made, u32 number, std::string& why);
u32 written_out_carver(const Reading& r, Record& its, Once& made);

}  // namespace server::packs
