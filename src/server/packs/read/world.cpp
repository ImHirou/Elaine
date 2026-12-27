// SPDX-License-Identifier: GPL-3.0-or-later
// What the reader of a kind of worldgen/ makes of an entry that is written out in another's file - of those kinds that have no
// reader here yet. Whoever writes one takes its function from here.
#include "server/packs/read/world.hpp"

namespace server::packs {

u32 written_out_placed_feature(const Reading&, Record& its, Once&) {
    its.no("This server does not read placed features that are written out in a biome yet");
    return Numbers::kNone;
}

u32 written_out_carver(const Reading&, Record& its, Once&) {
    its.no("This server does not read carvers that are written out in a biome yet");
    return Numbers::kNone;
}

}  // namespace server::packs
