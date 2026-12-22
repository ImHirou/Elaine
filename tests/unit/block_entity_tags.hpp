// SPDX-License-Identifier: GPL-3.0-or-later
// Block entities with tags of a size, for the tests of what a chunk's packet does with too many of them; and a block out of such
// a packet, as its client reads it.
#pragma once

#include <gtest/gtest.h>

#include <random>
#include <span>
#include <vector>

#include "proto/frame.hpp"
#include "proto/wire.hpp"
#include "world/dimension.hpp"

namespace world {

// {t:[B; ...]} in the network form, `n` bytes long, ten of which are not the array: of one value all over, or noise.
inline std::vector<u8> tag_of(u32 n, std::mt19937* noise = nullptr) {
    const u32 values = n - 10;
    std::vector<u8> tag{0x0A, 0x07, 0x00, 0x01, 't'};
    for (u32 shift = 32; shift;) tag.push_back(static_cast<u8>(values >> (shift -= 8)));
    for (u32 i = 0; i < values; ++i) tag.push_back(noise ? static_cast<u8>((*noise)()) : u8{7});
    tag.push_back(0);
    return tag;
}

// Where the `i`th block entity of chunk 0, 0 stands: row by row, from y = -60 up.
struct Spot {
    i32 x, y, z;
};
inline Spot spot_of(u32 i) { return {static_cast<i32>(i & 15), -60 + static_cast<i32>(i >> 8), static_cast<i32>(i >> 4 & 15)}; }

// `count` block entities in chunk 0, 0 with a tag of `n` bytes each, the first of them at place `from`.
inline void add_tagged(Dimension& dim, u32 from, u32 count, u32 n, std::mt19937* noise = nullptr) {
    for (u32 i = from; i < from + count; ++i) {
        const Spot at = spot_of(i);
        dim.add_block_entity(at.x, at.y, at.z, 7, i);
        dim.set_block_entity_tag(at.x, at.y, at.z, tag_of(n, noise));
    }
}

// The state at x, z of the chunk and at height y (its sections begin at -64), read out of level_chunk_with_light:
// ClientboundLevelChunkPacketData, LevelChunkSection.read, PalettedContainer.read.
inline u32 block_in(std::span<const u8> frame, i32 threshold, u32 x, i32 y, u32 z) {
    std::span<const u8> body;
    u32 used = 0;
    EXPECT_EQ(proto::frame_split(frame.data(), frame.data() + frame.size(), proto::kMaxFrame, body, used),
              proto::FrameStatus::Ok);
    if (threshold >= 0) {
        EXPECT_TRUE(proto::frame_inflate(body, threshold, body, proto::kMaxBody));
    }
    proto::Reader r(body);
    r.varint(), r.be32(), r.be32();  // the packet's id, the chunk's place
    for (u32 maps = r.varint(); maps && r.ok; --maps) {
        r.varint();  // which heightmap it is
        r.bytes(8ull * r.varint());
    }
    r.varint();  // the bytes of the sections
    // What the cell `at` holds: of so many bits each, through a palette of up to 2^`through` entries, from a long's low end up
    // and none in two longs.
    const auto cell = [&r](u32 cells, u32 through, u32 at) {
        const u32 bits = r.u8v();
        if (bits == 0) return r.varint();
        std::vector<u32> palette;
        if (bits <= through)
            for (u32 n = r.varint(); n && r.ok; --n) palette.push_back(r.varint());
        const u32 each = 64 / bits;
        u32 value = 0;
        for (u32 k = 0; k < (cells + each - 1) / each; ++k) {
            const u64 word = r.be64();
            if (k == at / each) value = static_cast<u32>(word >> (at % each * bits) & ((1ull << bits) - 1));
        }
        return palette.empty() ? value : value < palette.size() ? palette[value] : ~0u;
    };
    const u32 up = static_cast<u32>(y + 64);
    u32 state = 0;
    for (u32 section = 0; section <= up >> 4; ++section) {
        r.be32();  // how many blocks are not air, and how many are fluids
        state = cell(4096, 8, (up & 15) << 8 | z << 4 | x);
        cell(64, 3, 0);  // its biomes
    }
    EXPECT_TRUE(r.ok);
    return state;
}

}  // namespace world
