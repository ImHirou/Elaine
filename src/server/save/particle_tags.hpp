// SPDX-License-Identifier: GPL-3.0-or-later
// A particle with its options (ParticleOptions), as a tag has it (ParticleTypes.CODEC) and as a packet has it
// (ParticleTypes.STREAM_CODEC): what a cloud is made of (AreaEffectCloud's `custom_particle`), and what
// `/particle` shows.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "item/components.hpp"
#include "nbt/nbt.hpp"

namespace server {

struct Particle {
    std::vector<u8> wire;  // the type and its options; empty: there is none
    std::vector<u8> tag;   // a compound - type and payload - as the codec writes it
    bool none() const { return wire.empty(); }
};

// `tag`, which the world has kept, read by the codec into `out`: none, where it answers with an error and has no part of one -
// the stack of an `item` is read in part (item/codec.hpp: `partial`). False: a particle of a stack with components that this
// server does not read, or of more water than it lets a client make (kMostWater).
bool read_particle(nbt::Tag tag, Particle& out);
// The options of a particle of the type `type` (ParticleType.codec): the entries of `options` beside the type, or none of them
// where it is no compound. kOk: `out` is that particle; else it is none, and `why` says what is wrong in words of our own.
item::Verdict read_particle_options(u32 type, nbt::Tag options, Particle& out, std::string& why, bool partial = false);
// The types there are (minecraft:particle_type), by their ids; the id of one by its name in full, or kNoParticle.
std::span<const std::string_view> particle_names();
inline constexpr u32 kNoParticle = ~0u;
u32 find_particle(std::string_view id);
// ColorParticleOption.create(type, argb), PowerParticleOption.create(type, power) - and of any other type the particle alone.
Particle particle_with(u32 type, u32 argb, float power);

}  // namespace server
