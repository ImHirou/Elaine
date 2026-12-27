// SPDX-License-Identifier: GPL-3.0-or-later
// The tree in which the biomes of a list are looked for by climate (net.minecraft.world.level.biome.Climate.RTree of the 26.3
// jar), built as vanilla builds it: of two boxes a place is equally far from the one is taken that the search comes to first, so
// where each stands is part of the answer. (Those of the jar's own lists are generated, node by node as vanilla built them; this
// makes the same of the same lists - tests/unit/packs/sources_test.cpp.)
#pragma once

#include <array>
#include <span>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_WORLDGEN_CLIMATE_HPP

namespace worldgen {

// Climate.ParameterPoint and what stands for it: a box in the seven parameters, in ten-thousandths (Climate.quantizeCoord).
struct ClimatePoint {
    std::array<i64, 7> min, max;  // temperature, humidity, continentalness, erosion, depth, weirdness, offset
    u16 biome;
};

// Climate.RTree.create: the tree's nodes behind those there are. Its root; ~0u, with `why`: there are more than a table holds.
u32 append_climate_tree(std::span<const ClimatePoint> points, std::vector<proto::gen::worldgen::ClimateNode>& nodes,
                        std::string& why);

}  // namespace worldgen
