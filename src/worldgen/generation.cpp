// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/generation.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;

Generation::Generation(u32 of)
    : preset(wg::kPresets[of]),
      climate(preset.biome_source == wg::BiomeSource::kMultiNoise ? make_climate_index(preset.climate_root) : nullptr),
      surface(make_surface_rules(preset)),
      flowers(make_flower_noises()) {}

}  // namespace worldgen
