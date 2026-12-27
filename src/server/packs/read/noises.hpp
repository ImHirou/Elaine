// SPDX-License-Identifier: GPL-3.0-or-later
// The noises of a world out of the files (worldgen/noise: net.minecraft.world.level.levelgen.synth.NormalNoise, 26.3).
#pragma once

#include <string>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/record.hpp"
#include "worldgen/interval.hpp"
#include "worldgen/normal_noise.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

// NormalNoise.Parameters.CODEC. False: `its` has what is wrong.
bool read_noise_parameters(Record& its, worldgen::NoiseParameters& out);

// Every file of worldgen/noise, as rows of the generated tables: the layers a world makes a noise of (worldgen::Noises), and what
// each noise can come to (NormalNoise.range), which the density functions are compiled by.
struct NoiseRows {
    std::vector<proto::gen::worldgen::Noise> noises;
    std::vector<proto::gen::worldgen::NoiseLayer> layers;
    std::vector<worldgen::Interval> ranges;
    // Of the nether's two what is wrong with the layers a density function samples (createForLegacyNetherBiome): vanilla finds it
    // when one is compiled that asks for it. "": nothing.
    std::string nether_wrong[2];
};
NoiseRows read_noises(const Reading& r, base::LiveRows& hold);

}  // namespace server::packs
