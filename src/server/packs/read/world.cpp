// SPDX-License-Identifier: GPL-3.0-or-later
// What a biome has of the reader of placed features. (What it has of that of carvers: read/carvers.cpp.)
#include "server/packs/read/world.hpp"

#include "proto/gen/current.hpp"
#include "server/packs/read/feature_rows.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server::packs {

u32 row_of_placed_feature(const Reading& r, Once& made, u32 number, std::string& why) {
    namespace ft = proto::gen::worldgen::feature;
    if (number < std::size(ft::jar::kPlacedOf)) return ft::jar::kPlacedOf[number];  // (whatever a pack says in it)
    const std::string name(r.numbers.of("worldgen/placed_feature").name(number));
    const u32 row = features_of(r, made).placed_named(name);
    if (row != FeatureRows::kNone) return row;
    why = "Failed to get element " + name + " from registry minecraft:worldgen/placed_feature";
    return Numbers::kNone;
}

u32 written_out_placed_feature(const Reading& r, Record& its, Once& made) {
    const u32 row = features_of(r, made).written_out(its);
    return row != FeatureRows::kNone ? row : Numbers::kNone;
}

}  // namespace server::packs
