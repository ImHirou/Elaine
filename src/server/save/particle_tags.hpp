// SPDX-License-Identifier: GPL-3.0-or-later
// A particle with its options (ParticleOptions), as a tag has it (ParticleTypes.CODEC) and as a packet has it
// (ParticleTypes.STREAM_CODEC): what a cloud is made of (AreaEffectCloud's `custom_particle`).
#pragma once

#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"

namespace server {

struct Particle {
    std::vector<u8> wire;  // the type and its options; empty: there is none
    std::vector<u8> tag;   // a compound - type and payload - as the codec writes it
    bool none() const { return wire.empty(); }
};

// `tag` read by the codec into `out`: none, where it answers with an error. False: a particle with options that this server
// does not read (an item, a vibration, a trail, a geyser).
bool read_particle(nbt::Tag tag, Particle& out);
// ColorParticleOption.create(type, argb), PowerParticleOption.create(type, power) - and of any other type the particle alone.
Particle particle_with(u32 type, u32 argb, float power);

}  // namespace server
