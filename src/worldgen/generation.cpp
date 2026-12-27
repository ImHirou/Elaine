// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/generation.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;

Generation::Generation(u32 of)
    : preset(wg::kPresets[of]),
      surface(make_surface_rules(preset)),
      flowers(make_flower_noises()),
      features(make_feature_order(preset)) {}

const ClimateIndex& Generation::first_climate() const {
    DCHECK(preset.biome_source == wg::BiomeSource::kMultiNoise);
    std::call_once(once_, [&] {
        held_ = make_climate_index(preset.climate_root);
        climate_.store(held_.get(), std::memory_order_release);
    });
    return *held_;
}

}  // namespace worldgen
