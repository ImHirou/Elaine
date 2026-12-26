// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/place.hpp"

#include <algorithm>

namespace worldgen {

u32 named_feature_count() { return static_cast<u32>(std::size(ft::kNamedFeatures)); }
std::string_view named_feature(u32 i) { return ft::kNamedFeatures[i].name; }
u32 find_feature(std::string_view name) {
    const auto* const end = std::end(ft::kNamedFeatures);
    const auto* const at = std::lower_bound(std::begin(ft::kNamedFeatures), end, name,
                                            [](const ft::NamedFeature& row, std::string_view n) { return row.name < n; });
    return at != end && at->name == name ? at->feature : ~0u;
}

u32 find_pool(std::string_view name) {
    for (u32 pool = 0; pool < pool_count(); ++pool)
        if (pool_name(pool) == name) return pool;
    return ~0u;
}

bool start_anywhere(const PlaceWorld& in, u32 structure, i32 cx, i32 cz, OwnStart& out) {
    Sampler climate_sampler(in.world.noises()), column(in.world.noises());
    StartClimate climate{climate_sampler, in.world.preset()};
    if (in.ground) climate.only = in.biome;
    const StructurePlacements none(in.world, 0);
    StartsBuilder made;
    StartContext ctx{in.world, none, climate, column, cx, cz, made, false, true, in.ground};
    if (!make_start(ctx, structure) || made.empty()) return false;
    const u32 pieces = made.starts().front().pieces;
    if (pieces == 0) return false;  // StructureStart.isValid
    world::GenStarts square{cx >> world::kStartsShift, cz >> world::kStartsShift, made.finish()};
    const Starts read(square);
    out.start = {read.first, read.base};
    out.box = read.first->box;
    out.bytes = std::move(square.bytes);  // (what `start` points into: the same bytes)
    return true;
}

}  // namespace worldgen
