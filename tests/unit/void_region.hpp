// SPDX-License-Identifier: GPL-3.0-or-later
// Nine chunks with nothing in them, the middle one at 0, 0, open to whatever is placed in them - and what lies there then.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/region.hpp"

struct VoidRegion {
    std::vector<std::unique_ptr<world::GenChunk>> owned;
    world::GenChunk* nine[9];
    std::unique_ptr<worldgen::RegionWork> work = std::make_unique<worldgen::RegionWork>();
    std::unique_ptr<worldgen::Region> region;

    explicit VoidRegion(const worldgen::NoiseWorld& world) {
        for (i32 i = 0; i < 9; ++i) {
            owned.push_back(std::make_unique<world::GenChunk>());
            owned.back()->x = i % 3 - 1, owned.back()->z = i / 3 - 1;
            owned.back()->sections_count = 24;
            nine[i] = owned.back().get();
        }
        region = std::make_unique<worldgen::Region>(*work, world, nine, -1, -1, 3, 3);
        region->begin(0, 0);
    }
    ~VoidRegion() { region->discard(); }

    // The tag of a block entity as text, "" where nothing is known of it.
    std::string tag(i32 x, i32 y, i32 z) const {
        const std::span<const u8> bytes = region->block_entity_tag(x, y, z);
        nbt::Doc doc;
        if (bytes.empty() || doc.parse(bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return {};
        std::string text;
        nbt::print_snbt(doc.root(), text);
        return text;
    }
};
