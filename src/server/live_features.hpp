// SPDX-License-Identifier: GPL-3.0-or-later
// Anything of world generation placed in the live world (Game::live_run_whole, server/blocks/trees.cpp): what the one that places
// is handed, and what it may keep from one place to the next. For server/commands/place.cpp.
#pragma once

#include <unordered_map>
#include <vector>

#include "world/gen_chunk.hpp"
#include "worldgen/feature.hpp"

namespace server {

// The chunks about the place as a decoration has them, a copy: what is set in it is set in the world when the placing is over.
struct LiveWork {
    worldgen::Region& region;
    worldgen::FeatureWork& work;
    worldgen::FeatureRandom& random;  // (for the level's own source: which it is, is nobody's to foretell)
};

// What the pieces of a structure have learnt in the chunks they were placed in before, by chunk (world::GenNote).
struct LiveNotes {
    std::unordered_map<u64, std::vector<world::GenNote>> of;
    static u64 key(i32 cx, i32 cz) { return static_cast<u64>(static_cast<u32>(cx)) << 32 | static_cast<u32>(cz); }
};

}  // namespace server
