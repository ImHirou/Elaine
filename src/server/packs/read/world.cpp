// SPDX-License-Identifier: GPL-3.0-or-later
// What the reader of a kind of worldgen/ makes of an entry that is written out in another's file - of those kinds that have no
// reader here yet. Whoever writes one takes its function from here.
#include "server/packs/read/world.hpp"

#include "proto/gen/current.hpp"
#include "server/packs/read/feature_rows.hpp"

#include PROTO_GEN_WORLDGEN_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server::packs {

namespace {

u32 row_of(std::span<const u16> rows, u32 number, std::string& why) {
    if (number < rows.size()) return rows[number];
    why = "This server does not read what a data pack has there yet";
    return Numbers::kNone;
}

}  // namespace

u32 row_of_placed_feature(const Reading& r, Once& made, u32 number, std::string& why) {
    namespace ft = proto::gen::worldgen::feature;
    if (number < std::size(ft::jar::kPlacedOf)) return ft::jar::kPlacedOf[number];  // (whatever a pack says in it)
    const std::string name(r.numbers.of("worldgen/placed_feature").name(number));
    const u32 row = features_of(r, made).placed_named(name);
    if (row != FeatureRows::kNone) return row;
    why = "Failed to get element " + name + " from registry minecraft:worldgen/placed_feature";
    return Numbers::kNone;
}
u32 row_of_carver(const Reading&, Once& made, u32 number, std::string& why) {
    return row_of(so_far(made, proto::gen::worldgen::kCarverOf), number, why);
}

u32 written_out_placed_feature(const Reading& r, Record& its, Once& made) {
    const u32 row = features_of(r, made).written_out(its);
    return row != FeatureRows::kNone ? row : Numbers::kNone;
}

u32 written_out_carver(const Reading&, Record& its, Once&) {
    its.no("This server does not read carvers that are written out in a biome yet");
    return Numbers::kNone;
}

}  // namespace server::packs
