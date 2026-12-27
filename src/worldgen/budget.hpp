// SPDX-License-Identifier: GPL-3.0-or-later
// How long a chunk of a world may take, and how long it takes to find where that world begins: reckoned as the server starts,
// ahead of any chunk.
//
// A data pack is a stranger's, and vanilla has no end to what it may ask for: a surface of ten thousand conditions, each a noise
// of its own; two hundred caves a chunk that are wider than the world; a hundred thousand points that a world might begin at.
// Each part of a chunk pays into one sum here, whatever it is of, and a world over it is refused by the name of what is dearest.
//
// The numbers are nanoseconds of one core, about, and they are the most: as if every block were stone to the rules and open to
// the aquifers, and of two branches both were taken. (What a feature and a structure cost is counted where those are read.)
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "worldgen/cost.hpp"

namespace worldgen {

struct Budget {
    // Of a chunk, all of it together; and of what is found once, as the server starts.
    static constexpr u64 kMostOfAChunk = Costs::kMostOfAChunk, kMostOfTheStart = 5'000'000'000;

    u64 density = 0, climate = 0, level = 0, aquifers = 0, veins = 0, rules = 0;
    u64 beginning = 0;

    u64 chunk() const { return density + climate + level + aquifers + veins + rules; }
    // What of a chunk is dearest, as a file calls it.
    std::string_view dearest() const;
};

// The rows of a world that is reckoned with, wherever they lie.
struct Rows {
    std::span<const proto::gen::worldgen::MaterialRule> rules;
    std::span<const u16> children;
    std::span<const proto::gen::worldgen::MaterialCondition> conditions;
    std::span<const u16> condition_biomes;
    std::span<const proto::gen::worldgen::OreVein> veins;
    std::span<const proto::gen::worldgen::SpawnParameter> spawns;  // its own
    std::span<const u16> biomes;                                   // that its source has
    std::span<const u32> layers;                                   // of each noise of the registry, how many
};

// False, with `why`: a function of the preset has no end, or all of them together are more than there is time or room for.
bool reckon(const proto::gen::worldgen::Preset& preset, const Rows& rows, Costs& costs, Budget& out, std::string& why);

// So many nanoseconds, for people.
std::string in_ms(u64 nanoseconds);

}  // namespace worldgen
