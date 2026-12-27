// SPDX-License-Identifier: GPL-3.0-or-later
// What is worked out of the rows of world generation ahead of the first chunk, and asked with every one: the boxes of a climate
// laid into a grid (climate.cpp), the rule of a surface taken apart by biome (material.cpp), the noises by which the flowers of a
// field grow (feature.cpp), the order in which all that its biomes bring is placed (biomes.cpp).
//
// It is a preset's, and a world of that preset has it from its first day to its last (NoiseWorld::generation): rows are in their
// place before a world is made, and nobody changes them while there is one (docs/conventions/data-packs.md, "Who may read what").
// So none of this is a `static`, which would be made of the rows that held when somebody first asked - with data packs, of
// whichever run of a test's.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <span>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace worldgen {

class ClimateIndex;   // climate.cpp
struct SurfaceRules;  // material.cpp
struct FlowerNoises;  // feature.cpp
class FeatureOrder;   // biomes.hpp

struct Generation {
    // `own`: the order of what is placed there, where that is not all that its biomes bring (make_flat_order).
    explicit Generation(u32 preset, std::shared_ptr<const FeatureOrder> own = nullptr);
    Generation(const Generation&) = delete;
    Generation& operator=(const Generation&) = delete;

    const proto::gen::worldgen::Preset& preset;   // proto::gen::worldgen::kPresets[...]
    std::shared_ptr<const SurfaceRules> surface;  // (each handed over by whoever knows what is in it: make_* below)
    std::shared_ptr<const FlowerNoises> flowers;
    std::shared_ptr<const FeatureOrder> features;
    // Whether every biome it can have has the same carvers in the same order: these.
    bool carvers_alike = true;
    std::span<const u16> carvers;
    // Of a preset whose biomes a climate picks. Made as it is first asked for, by whichever thread that is: it is some
    // milliseconds, which a server need not start with - nor a tick stand still for, where a flat world has a tree grow by this.
    const ClimateIndex& climate() const {
        const ClimateIndex* const made = climate_.load(std::memory_order_acquire);
        return LIKELY(made != nullptr) ? *made : first_climate();
    }

  private:
    const ClimateIndex& first_climate() const;

    mutable std::once_flag once_;
    mutable std::shared_ptr<const ClimateIndex> held_;
    mutable std::atomic<const ClimateIndex*> climate_{nullptr};  // held_, once it is whole
};

std::shared_ptr<const ClimateIndex> make_climate_index(u32 root);
std::shared_ptr<const SurfaceRules> make_surface_rules(const proto::gen::worldgen::Preset& preset);
// Whether they have a list of their own for each biome: else there is only the one of all (a data pack's may be too many).
bool lists_by_biome(const SurfaceRules& rules);
std::shared_ptr<const FlowerNoises> make_flower_noises();
std::shared_ptr<const FeatureOrder> make_feature_order(const proto::gen::worldgen::Preset& preset);
// FlatLevelGeneratorSettings.adjustGenerationSettings, as far as it is about features: what a world of layers in that biome
// places - its lakes (rows of ft::kPlaced), if it is to have any, and, if anything grows there, what the biome brings, but for
// the steps of the structures and with lakes that of the lakes. (The layers that it takes out of the ground and has a feature lay
// are NoiseGenerator::Plain's.)
std::shared_ptr<const FeatureOrder> make_flat_order(u16 biome, std::span<const u16> lakes, bool grows);

}  // namespace worldgen
