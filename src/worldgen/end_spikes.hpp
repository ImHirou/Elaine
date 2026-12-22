// SPDX-License-Identifier: GPL-3.0-or-later
// The ten pillars of the end (EndSpikeFeature.EndSpike of the 26.3 jar): where they stand, how large each is and whether
// bars guard its crystal follow from the world's seed. The generator places them (worldgen/end_feature.cpp), and the
// dragon's fight asks for them by the same function: it counts their crystals and makes them anew (server/end/fight.cpp).
#pragma once

#include "base/types.hpp"

namespace worldgen {

struct EndSpike {
    i32 x, z, radius, height;
    bool guarded;
};

inline constexpr u32 kEndSpikes = 10;  // EndSpikeFeature.NUMBER_OF_SPIKES

// EndSpikeFeature.getSpikesForLevel, in its order.
void end_spikes_of(i64 seed, EndSpike (&out)[kEndSpikes]);

}  // namespace worldgen
