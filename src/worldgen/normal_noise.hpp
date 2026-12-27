// SPDX-License-Identifier: GPL-3.0-or-later
// NormalNoise as a file describes it (net.minecraft.world.level.levelgen.synth.NormalNoise and its Parameters, 26.3): the layers
// it is made of, for a source of random numbers. (Those of the jar's own files are generated: which layers, their frequencies and
// their amplitudes - noise.hpp, Noises.)
#pragma once

#include <vector>

#include "base/types.hpp"
#include "worldgen/noise.hpp"
#include "worldgen/random.hpp"

namespace worldgen {

struct NoiseParameters {  // NormalNoise.Parameters
    static constexpr i32 kMostOctaves = 32;
    enum Normalize : u8 { kDisabled, kEnabled, kLegacy };
    double base_amplitude = 1.0;
    i32 base_octave = 0, octave_count = 1;
    Normalize normalize = kEnabled;
    std::vector<double> amplitudes;  // amplitude_modifiers: none, or one an octave
};

// NormalNoise.create(new WorldgenRandom(new LegacyRandomSource(seed))): two for each octave that there is.
std::vector<Layer> noise_layers(const NoiseParameters& of, i64 seed);

}  // namespace worldgen
