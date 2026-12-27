// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/generation.hpp"

#include <algorithm>
#include <utility>

#include "worldgen/biomes.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;

Generation::Generation(u32 of, std::shared_ptr<const FeatureOrder> own)
    : preset(wg::kPresets[of]),
      surface(make_surface_rules(preset)),
      flowers(make_flower_noises()),
      features(own ? std::move(own) : make_feature_order(preset)) {
    const std::span<const u16> biomes = possible_biomes(preset);
    if (!biomes.empty()) carvers = carvers_of(biomes[0]);
    for (const u16 biome : biomes) carvers_alike &= std::ranges::equal(carvers_of(biome), carvers);
}

const ClimateIndex& Generation::first_climate() const {
    DCHECK(preset.biome_source == wg::BiomeSource::kMultiNoise);
    std::call_once(once_, [&] {
        held_ = make_climate_index(preset.climate_root);
        climate_.store(held_.get(), std::memory_order_release);
    });
    return *held_;
}

}  // namespace worldgen
