// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/place.hpp"

#include <algorithm>

#include "worldgen/template_view.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

u32 named_feature_count() { return std::size(ft::kNamedFeatures); }
std::string_view named_feature(u32 i) { return ft::kNamedFeatures[i].name; }
u32 find_feature(std::string_view name) {
    for (const ft::NamedFeature& row : ft::kNamedFeatures)
        if (is_named(row.name, name)) return row.feature;
    return ~0u;
}

u32 find_pool(std::string_view name) {
    for (u32 pool = 0; pool < pool_count(); ++pool)
        if (is_named(pool_name(pool), name)) return pool;
    return ~0u;
}

bool starts_of_templates(u32 structure) {
    namespace st = proto::gen::worldgen::structure;
    return pack_templates && st::kStructures[structure].type == st::Type::kJigsaw;
}

bool start_anywhere(const PlaceWorld& in, u32 structure, i32 cx, i32 cz, OwnStart& out) {
    Sampler climate_sampler(in.world.noises()), column(in.world.noises());
    StartClimate climate{climate_sampler, in.world.generation()};
    if (in.ground) climate.only = in.biome;
    const StructurePlacements none(in.world, 0);
    StartsBuilder made;
    StartContext ctx{in.world, none, climate, column, cx, cz, made, false, true, in.ground};
    if (!make_start(ctx, structure) || made.empty()) return false;
    const u32 pieces = made.starts().front().pieces;
    if (pieces == 0) return false;  // StructurePiecesBuilder.build
    world::GenStarts square{cx >> world::kStartsShift, cz >> world::kStartsShift, made.finish()};
    const Starts read(square);
    out.start = {read.first, read.base};
    out.box = read.first->box;
    out.bytes = std::move(square.bytes);  // (what `start` points into: the same bytes)
    return true;
}

}  // namespace worldgen
