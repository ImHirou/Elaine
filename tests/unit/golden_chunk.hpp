// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk in the making against what a script of the jar's classes says of it
// (WorldgenFeatures.chunkState): for the tests of features and of structures.
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/region.hpp"

// A chunk as the script has it (WorldgenFeatures.chunkState): its blocks, the four heightmaps it
// keeps, its marks section by section - each as one number - and how many ticks and block entities.
// `min_y`: the lowest block of the chunk's dimension (the overworld's, where nothing is said).
template <class In>
void expect_chunk(In& in, const world::GenChunk& c, const std::string& name,
                  i32 min_y = worldgen::settings::kPresets[worldgen::settings::preset::kOverworld].level_min_y) {
    namespace hm = world::heightmap;
    constexpr u64 kFnv = 0xcbf29ce484222325ull;
    const auto fnv = [](u64 h, u32 v) {
        for (u32 i = 0; i < 4; ++i) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 0x100000001b3ull;
        return h;
    };
    // WORLDGEN_BLOCKS=<chunk x>:<chunk z>:<file>: the chunk's blocks, as WorldgenFeatures.chunkState writes them
    // with the same word - to be compared line by line. (Here "*:<file>" is every chunk: what a golden covers.)
    if (const char* dump = std::getenv("WORLDGEN_BLOCKS")) {
        const std::string at = std::to_string(c.x) + ":" + std::to_string(c.z) + ":";
        const bool all = std::string_view(dump).starts_with("*:");
        if (all || std::string_view(dump).starts_with(at)) {
            if (std::FILE* file = std::fopen(dump + (all ? 2 : at.size()), "a")) {
                std::fputs("chunk\n", file);
                for (u32 si = 0; si < c.sections_count; ++si)
                    for (u32 b = 0; b < 4096; ++b)
                        if (const u32 state = c.sections[si].get(b))
                            std::fprintf(file, "%u %d %u %u\n", b & 15, min_y + static_cast<i32>(si * 16 + (b >> 8)), b >> 4 & 15,
                                         state);
                std::fclose(file);
            }
        }
    }
    u64 blocks = kFnv;
    for (u32 si = 0; si < c.sections_count; ++si)
        for (u32 b = 0; b < 4096; ++b) blocks = fnv(blocks, c.sections[si].get(b));
    EXPECT_EQ(blocks, in.template num<u64>()) << name << ": the blocks of chunk " << c.x << ", " << c.z;
    u64 heights = kFnv;
    for (const u32 map : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
        for (u32 column = 0; column < 256; ++column) heights = fnv(heights, static_cast<u32>(c.height[map][column] + min_y));
    EXPECT_EQ(heights, in.template num<u64>()) << name << ": the heightmaps of chunk " << c.x << ", " << c.z;
    std::vector<u32> marks = c.marks;
    std::stable_sort(marks.begin(), marks.end(), [](u32 a, u32 b) { return a >> 12 < b >> 12; });
    u64 marked = kFnv;
    for (const u32 mark : marks) marked = fnv(marked, mark);
    EXPECT_EQ(marks.size(), in.template num<u32>()) << name << ": the marks of chunk " << c.x << ", " << c.z;
    EXPECT_EQ(marked, in.template num<u64>()) << name << ": the marks of chunk " << c.x << ", " << c.z;
    EXPECT_EQ(c.block_ticks.size(), in.template num<u32>()) << name << ": the block ticks of chunk " << c.x << ", " << c.z;
    EXPECT_EQ(c.fluid_ticks.size(), in.template num<u32>()) << name << ": the fluid ticks of chunk " << c.x << ", " << c.z;
    EXPECT_EQ(c.block_entities.size(), in.template num<u32>()) << name << ": the block entities of chunk " << c.x << ", " << c.z;
    // The block entities from the bottom up: where each is and its tag as text - of a placeholder, vanilla's.
    std::vector<world::GenBlockEntity> entities = c.block_entities;
    std::sort(entities.begin(), entities.end(),
              [](const world::GenBlockEntity& a, const world::GenBlockEntity& b) { return a.at < b.at; });
    u64 tags = kFnv;
    std::string said;
    for (const world::GenBlockEntity& e : entities) {
        tags = fnv(tags, e.at);
        std::string text;
        if (e.len == 0) {
            text = "{id:\"DUMMY\",x:" + std::to_string(c.x * 16 + static_cast<i32>(e.at & 15)) +
                   ",y:" + std::to_string(static_cast<i32>(e.at >> 8) + min_y) +
                   ",z:" + std::to_string(c.z * 16 + static_cast<i32>(e.at >> 4 & 15)) + "}";
        } else {
            nbt::Doc doc;
            ASSERT_EQ(doc.parse({c.tags.data() + e.tag, e.len}), nbt::Error::kNone);
            nbt::print_snbt(doc.root(), text);
        }
        for (const char ch : text) tags = fnv(tags, static_cast<u32>(static_cast<unsigned char>(ch)));
        said += text + "\n";
    }
    EXPECT_EQ(tags, in.template num<u64>()) << name << ": the tags of the block entities of chunk " << c.x << ", " << c.z << ":\n"
                                            << said;
}
