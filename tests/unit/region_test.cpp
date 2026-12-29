// SPDX-License-Identifier: GPL-3.0-or-later
// worldgen::Region - what a feature reads and writes through - held to what ProtoChunk and
// WorldGenRegion do (the 26.3 jar), on chunks that are written out here by hand.
#include <gtest/gtest.h>

#include <array>
#include <map>
#include <memory>
#include <random>
#include <vector>

#include "base/live.hpp"
#include "world/biomes.hpp"
#include "worldgen/region.hpp"

using namespace worldgen;
namespace wg = proto::gen::worldgen;
namespace hm = world::heightmap;
namespace block = proto::gen::block;

namespace {

constexpr i32 kMinY = settings::jar::kPresets[settings::preset::kOverworld].level_min_y;
constexpr i32 kHeight = settings::jar::kPresets[settings::preset::kOverworld].level_height;
constexpr u32 kSections = static_cast<u32>(kHeight) / 16;

// A chunk of stone up to `ground`, water from there to y 62, and a pocket of cave air low down.
std::unique_ptr<world::GenChunk> chunk_at(i32 cx, i32 cz, i32 ground) {
    auto c = std::make_unique<world::GenChunk>();
    c->x = cx;
    c->z = cz;
    c->sections_count = static_cast<u8>(kSections);
    std::vector<u16> states(4096);
    for (u32 si = 0; si < kSections; ++si) {
        for (u32 i = 0; i < 4096; ++i) {
            const i32 y = kMinY + static_cast<i32>(si * 16 + (i >> 8));
            states[i] = static_cast<u16>(y < ground ? block::kStone : y <= 62 ? block::kWater : world::kAir);
            if (y >= 200 && y < 216 && (i & 255) == 0) states[i] = block::kCaveAir;  // a section of nothing but air of two kinds
        }
        c->sections[si].assign(c->alloc, states.data());
    }
    c->one_biome(3);
    prime_heightmaps(*c, (1u << hm::kCount) - 1);
    return c;
}

struct Nine {
    std::vector<std::unique_ptr<world::GenChunk>> owned;
    world::GenChunk* chunks[16];
    u32 width;

    explicit Nine(u32 w = 3) : width(w) {
        for (u32 i = 0; i < w * w; ++i) {
            owned.push_back(chunk_at(10 + static_cast<i32>(i % w), -7 + static_cast<i32>(i / w), 40 + static_cast<i32>(i)));
            chunks[i] = owned.back().get();
        }
    }
};

i32 counted(Region& r, u32 type, i32 x, i32 z) {
    i32 y = kMinY + kHeight - 1;
    while (y >= kMinY && !(wg::kHeightmaps[r.block(x, y, z)] >> type & 1)) --y;
    return y + 1;
}

}  // namespace

TEST(WorldgenRegion, ReadsWhatAProtoChunkAnswers) {
    const NoiseWorld world(1);
    RegionWork work;
    Nine nine;
    Region r(work, world, nine.chunks, 10, -7, 3, 3);
    r.begin(11, -6);
    EXPECT_EQ(r.block(11 * 16 + 3, 39, -6 * 16 + 5), block::kStone);
    EXPECT_EQ(r.block(11 * 16 + 3, 60, -6 * 16 + 5), block::kWater);
    EXPECT_EQ(r.block(11 * 16 + 3, 100, -6 * 16 + 5), world::kAir);
    // Beyond the world's height: void air. In a section of air and cave air: air, whichever it is.
    EXPECT_EQ(r.block(11 * 16, kMinY - 1, -6 * 16), block::kVoidAir);
    EXPECT_EQ(r.block(11 * 16, kMinY + kHeight, -6 * 16), block::kVoidAir);
    EXPECT_EQ(r.block(11 * 16, 200, -6 * 16), world::kAir);
    // The heightmaps are those of the blocks.
    EXPECT_EQ(r.height(hm::kOceanFloor, 11 * 16 + 3, -6 * 16 + 5), 44);      // (the fifth chunk: stone below 44)
    EXPECT_EQ(r.height(hm::kMotionBlocking, 11 * 16 + 3, -6 * 16 + 5), 63);  // water counts
    EXPECT_EQ(r.height(hm::kWorldSurface, 11 * 16 + 3, -6 * 16 + 5), 63);
    // A chunk that is none of the nine has nothing in it, and is not written to.
    EXPECT_EQ(r.counts().far_reads, 0u);
    EXPECT_EQ(r.block(13 * 16, 10, -6 * 16), world::kAir);
    EXPECT_EQ(r.height(hm::kWorldSurface, 9 * 16 + 15, -6 * 16), kMinY);
    EXPECT_EQ(r.counts().far_reads, 2u);
    EXPECT_FALSE(r.set_block(13 * 16, 10, -6 * 16, block::kStone));
    EXPECT_EQ(r.counts().refused_writes, 1u);
    base::Bits biomes;
    r.possible_biomes(biomes);
    EXPECT_TRUE(biomes == base::Bits(1u << 3));
    EXPECT_EQ(r.biome(11 * 16 + 8, 64, -6 * 16 + 8), 3);
    r.commit();
}

TEST(WorldgenRegion, WritesMoveTheHeightmapsAChunkKeeps) {
    const NoiseWorld world(1);
    RegionWork work;
    Nine nine;
    Region r(work, world, nine.chunks, 10, -7, 3, 3);
    r.begin(11, -6);
    const u16 kinds[] = {world::kAir,     block::kStone, block::kWater, block::kOakLeaves,
                         block::kCaveAir, block::kSnow,  block::kOakLog};
    std::mt19937 rng(7);
    i16 wg_before[2][256];
    std::copy_n(nine.chunks[4]->height[hm::kWorldSurfaceWg], 256, wg_before[0]);
    std::copy_n(nine.chunks[4]->height[hm::kOceanFloorWg], 256, wg_before[1]);
    for (u32 n = 0; n < 60000; ++n) {
        // Many of them along a few columns and near their tops, where a heightmap has something to do.
        const i32 x = 10 * 16 + static_cast<i32>(rng() % 48), z = -7 * 16 + static_cast<i32>(rng() % 48);
        const i32 top = r.height(hm::kWorldSurface, x, z);
        const i32 y = rng() % 4 ? std::clamp(top - 3 + static_cast<i32>(rng() % 6), kMinY, kMinY + kHeight - 1)
                                : kMinY + static_cast<i32>(rng() % static_cast<u32>(kHeight));
        const u16 state = kinds[rng() % std::size(kinds)];
        ASSERT_TRUE(r.set_block(x, y, z, state));
        if (n % 97 == 0) {
            for (const u32 type : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
                ASSERT_EQ(r.height(type, x, z), counted(r, type, x, z)) << "write " << n << ", heightmap " << type;
        }
    }
    for (i32 x = 10 * 16; x < 13 * 16; ++x)
        for (i32 z = -7 * 16; z < -4 * 16; ++z)
            for (const u32 type : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
                ASSERT_EQ(r.height(type, x, z), counted(r, type, x, z)) << x << ", " << z << ", heightmap " << type;
    // The two the terrain was made by are no feature's to move.
    EXPECT_TRUE(std::equal(wg_before[0], wg_before[0] + 256, nine.chunks[4]->height[hm::kWorldSurfaceWg]));
    EXPECT_TRUE(std::equal(wg_before[1], wg_before[1] + 256, nine.chunks[4]->height[hm::kOceanFloorWg]));

    // Packed, the chunks hold what was read through the region - and a second region reads it again.
    std::vector<u16> seen;
    for (i32 x = 10 * 16; x < 13 * 16; x += 5)
        for (i32 z = -7 * 16; z < -4 * 16; z += 3)
            for (i32 y = kMinY; y < kMinY + kHeight; ++y) seen.push_back(r.block(x, y, z));
    r.commit();
    Region again(work, world, nine.chunks, 10, -7, 3, 3);
    again.begin(11, -6);
    usize at = 0;
    for (i32 x = 10 * 16; x < 13 * 16; x += 5)
        for (i32 z = -7 * 16; z < -4 * 16; z += 3)
            for (i32 y = kMinY; y < kMinY + kHeight; ++y) ASSERT_EQ(again.block(x, y, z), seen[at++]);
    // A chunk's heightmaps, counted anew from its packed sections, are the ones that were kept.
    for (u32 slot = 0; slot < 9; ++slot) {
        world::GenChunk& c = *nine.chunks[slot];
        i16 kept[hm::kCount][256];
        std::memcpy(kept, c.height, sizeof kept);
        prime_heightmaps(
            c, 1u << hm::kWorldSurface | 1u << hm::kOceanFloor | 1u << hm::kMotionBlocking | 1u << hm::kMotionBlockingNoLeaves);
        EXPECT_EQ(std::memcmp(kept, c.height, sizeof kept), 0) << "chunk " << slot;
    }
    again.commit();
}

TEST(WorldgenRegion, AirIntoNothingButAirIsNotSet) {
    const NoiseWorld world(1);
    RegionWork work;
    Nine nine;
    Region r(work, world, nine.chunks, 10, -7, 3, 3);
    r.begin(11, -6);
    const i32 x = 11 * 16, z = -6 * 16;
    // The section at y 200 holds cave air where x and z are 0: air set there changes nothing
    // (ProtoChunk.setBlockState returns before it sets), and cave air stays what the chunk holds.
    EXPECT_TRUE(r.set_block(x, 201, z, world::kAir));
    r.commit();
    EXPECT_EQ(nine.chunks[4]->sections[(201 - kMinY) >> 4].get(0, (201 - kMinY) & 15, 0), block::kCaveAir);
    // Stone beside it makes the section one that is read: now the cave air is there to see, and air replaces it.
    Region second(work, world, nine.chunks, 10, -7, 3, 3);
    second.begin(11, -6);
    EXPECT_TRUE(second.set_block(x + 1, 201, z, block::kStone));
    EXPECT_EQ(second.block(x, 201, z), block::kCaveAir);
    EXPECT_TRUE(second.set_block(x, 201, z, world::kAir));
    EXPECT_EQ(second.block(x, 201, z), world::kAir);
    second.commit();
}

TEST(WorldgenRegion, MarksTicksAndBlockEntities) {
    const NoiseWorld world(1);
    RegionWork work;
    Nine nine;
    Region r(work, world, nine.chunks, 10, -7, 3, 3);
    r.begin(11, -6);
    const i32 x = 11 * 16 + 4, z = -6 * 16 + 9;
    world::GenChunk& c = *nine.chunks[4];
    // A mushroom marks itself, a magma block the block above (BlockBehaviour.Properties.postProcess) - unless the flags say no.
    r.set_block(x, 70, z, block::kBrownMushroom);
    r.set_block(x, 20, z, block::kMagmaBlock);
    r.set_block(x, 30, z, block::kMagmaBlock, 3 | 16);
    r.set_block(x, 71, z, block::kStone);
    const auto mark = [&](i32 y) {
        return static_cast<u32>((y - kMinY) >> 4) << 12 | 4u | static_cast<u32>((y - kMinY) & 15) << 4 | 9u << 8;
    };
    ASSERT_EQ(c.marks.size(), 2u);
    EXPECT_EQ(c.marks[0], mark(70));
    EXPECT_EQ(c.marks[1], mark(21));
    r.mark_post_process(x, 71, z);
    r.mark_post_process(x, 71, z);  // (a list, not a set)
    EXPECT_EQ(c.marks.size(), 4u);
    r.mark_post_process(x, kMinY - 1, z);
    r.mark_post_process(13 * 16, 5, z);
    EXPECT_EQ(c.marks.size(), 4u);
    EXPECT_EQ(r.counts().far_marks, 1u);
    // What would lie under the floor of the world is not set, and the block over it is marked all the same (a ruined portal over
    // a void); over its top there is none.
    const u16 lowest = r.block(x, kMinY, z);
    r.set_block(x, kMinY - 1, z, block::kMagmaBlock);
    r.set_block(x, kMinY - 1, z, block::kMagmaBlock, 3 | 16);
    r.set_block(x, kMinY - 2, z, block::kMagmaBlock);
    r.set_block(x, kMinY + 384, z, block::kMagmaBlock);
    ASSERT_EQ(c.marks.size(), 5u);
    EXPECT_EQ(c.marks[4], mark(kMinY));
    EXPECT_EQ(r.block(x, kMinY, z), lowest);

    // One tick a block and type; a fluid's is another list.
    r.schedule_tick(x, 70, z, 111, false);
    r.schedule_tick(x, 70, z, 111, false, -1);
    r.schedule_tick(x, 70, z, 112, false);
    r.schedule_tick(x, 70, z, 111, true);
    r.schedule_tick(x - 16, 70, z, 111, false);
    ASSERT_EQ(c.block_ticks.size(), 2u);
    EXPECT_EQ(c.block_ticks[0].type, 111u);
    EXPECT_EQ(c.block_ticks[0].delay, 0);
    EXPECT_EQ(c.block_ticks[0].x, 4);
    EXPECT_EQ(c.block_ticks[0].z, 9);
    EXPECT_EQ(c.block_ticks[0].y, static_cast<u32>(70 - kMinY));
    EXPECT_EQ(c.fluid_ticks.size(), 1u);
    EXPECT_EQ(nine.chunks[3]->block_ticks.size(), 1u);
    for (i32 y = 80; y < 80 + 3000 / 16; ++y)  // enough of them for the set to grow
        for (i32 dx = 0; dx < 16; ++dx) r.schedule_tick(11 * 16 + dx, y, z, 5, false);
    const usize many = c.block_ticks.size();
    for (i32 y = 80; y < 80 + 3000 / 16; ++y)
        for (i32 dx = 0; dx < 16; ++dx) r.schedule_tick(11 * 16 + dx, y, z, 5, false);
    EXPECT_EQ(c.block_ticks.size(), many);

    // A block that has a block entity leaves a placeholder; a tag may be put in its place, and stays
    // when the block is set again (ProtoChunk asks for the entity that was made before the
    // placeholder); a block that has none takes it away.
    EXPECT_EQ(r.block_entity(x, 90, z), nullptr);
    r.set_block(x, 90, z, block::kChest);
    ASSERT_NE(r.block_entity(x, 90, z), nullptr);
    EXPECT_TRUE(r.block_entity_tag(x, 90, z).empty());
    const u8 tag[] = {10, 0};
    EXPECT_TRUE(r.set_block_entity_tag(x, 90, z, tag));
    EXPECT_EQ(r.block_entity_tag(x, 90, z).size(), 2u);
    EXPECT_FALSE(r.set_block_entity_tag(x, 91, z, tag));
    r.set_block(x, 90, z, block::kChest);
    EXPECT_EQ(r.block_entity_tag(x, 90, z).size(), 2u);
    r.set_block(x, 90, z, block::kStone);
    EXPECT_EQ(r.block_entity(x, 90, z), nullptr);
    EXPECT_TRUE(c.block_entities.empty());
    r.commit();

    // A second region over the same chunks knows the ticks they came with.
    Region again(work, world, nine.chunks, 10, -7, 3, 3);
    again.begin(11, -6);
    again.schedule_tick(x, 70, z, 111, false);
    again.schedule_tick(x, 70, z, 111, true);
    EXPECT_EQ(c.block_ticks.size(), many);
    EXPECT_EQ(c.fluid_ticks.size(), 1u);
    again.commit();
}

TEST(WorldgenRegion, AChunkIsDecoratedTheSameInAnyRectangle) {
    // The nine of a chunk inside an area of sixteen: what lies outside the nine is not there to
    // the chunk that is decorated, though the region holds it.
    const NoiseWorld world(1);
    RegionWork work;
    Nine area(4);
    Region r(work, world, area.chunks, 10, -7, 4, 4);
    r.begin(11, -6);
    EXPECT_EQ(r.block(13 * 16, 10, -6 * 16), world::kAir);
    EXPECT_FALSE(r.set_block(13 * 16, 10, -6 * 16, block::kOakLog));
    EXPECT_FALSE(r.can_write(11 * 16, -4 * 16));
    r.begin(12, -5);
    EXPECT_EQ(r.block(13 * 16, 10, -6 * 16), block::kStone);
    EXPECT_TRUE(r.set_block(13 * 16, 10, -6 * 16, block::kOakLog));
    EXPECT_EQ(r.block(10 * 16, 10, -6 * 16), world::kAir);  // (and now this one is too far)
    r.commit();
    EXPECT_EQ(area.chunks[1 * 4 + 3]->sections[(10 - kMinY) >> 4].get(0, (10 - kMinY) & 15, 0), block::kOakLog);
}

// The biome of a block is that of the nearest of the cells around it, at the bottom, at the top and in between, however high the
// world is: bone meal asks for it, and so does what freezes.
TEST(WorldgenRegion, ABiomeIsFoundAtEveryHeight) {
    for (const u32 sections : {24u, 25u, 62u, 63u, world::kMostSections}) {
        const i32 lowest = sections == 24 ? -64 : -static_cast<i32>(sections / 2) * 16;
        std::vector<wg::Preset> rows(wg::kPresets.begin(), wg::kPresets.end());
        rows.push_back(rows[settings::preset::kOverworld]);
        rows.back().level_min_y = lowest, rows.back().level_height = static_cast<i32>(sections) * 16;
        base::LiveRows made;
        base::LiveTables tables;
        made.take(wg::kPresets, std::move(rows));
        tables.apply(made.patches());
        const NoiseWorld world(1, wg::kPresets.size() - 1);
        const auto work = std::make_unique<RegionWork>();
        std::mt19937 rng(sections);
        std::vector<std::unique_ptr<world::GenChunk>> owned;
        world::GenChunk* chunks[9];
        std::vector<u16> is[9];  // the biome of every block
        for (u32 i = 0; i < 9; ++i) {
            owned.emplace_back(world::GenChunk::make(sections));
            world::GenChunk& c = *(chunks[i] = owned.back().get());
            c.x = static_cast<i32>(i % 3), c.z = static_cast<i32>(i / 3), c.sections_count = static_cast<u8>(sections);
            // (Every fourth section of one biome; the others of forty, and one of more than a palette holds.)
            for (u32 si = 0; si < sections; ++si) {
                const u32 kinds = si % 4 == 0 ? 1 : si == 1 ? 400 : 40;
                for (u32 at = 0; at < 4096; ++at) is[i].push_back(static_cast<u16>(1 + si % 7 + rng() % kinds));
                const world::BiomeSection packed =
                    world::pack_biomes(&is[i][si * 4096], c.biome[si], [&](usize bytes) { return c.arena.alloc(bytes); });
                if (packed.bits == 0) continue;
                if (!c.several) c.several = world::biome_row_in(c.arena, sections);
                c.several[si] = packed;
            }
            prime_heightmaps(c, (1u << hm::kCount) - 1);
        }
        Region r(*work, world, chunks, 0, 0, 3, 3);
        r.begin(1, 1);
        const auto expected = [&](i32 x, i32 y, i32 z) {
            const i32 up = std::clamp(y - lowest, 0, static_cast<i32>(sections) * 16 - 1);
            return is[(x >> 4) + (z >> 4) * 3][static_cast<usize>(up << 8 | (z & 15) << 4 | (x & 15))];
        };
        for (i32 up = 0; up <= static_cast<i32>(sections) * 16; ++up)  // (a block above the world is asked for too)
            for (u32 n = 0; n < 24; ++n) {
                const i32 x = 16 + static_cast<i32>(rng() % 16), z = 16 + static_cast<i32>(rng() % 16), y = lowest + up;
                ASSERT_EQ(r.biome(x, y, z), expected(x, y, z)) << sections << " sections, at " << x << ", " << y << ", " << z;
            }
        for (const i32 y : {lowest, lowest + static_cast<i32>(sections) * 16 - 1})  // (of a chunk beside it)
            ASSERT_EQ(r.biome(20, y, 34), expected(20, y, 34)) << sections;
        r.commit();
    }
}

// A world as tall as one can be (4064 blocks, 254 sections): what is written at any height is there when the chunks are packed,
// in its own section and in none that is 32 sections off; a tick over the 512th block is one of its own; and the same memory
// serves an ordinary world behind it.
TEST(WorldgenRegion, AWorldMayBeAsTallAsThereAre) {
    constexpr i32 kLowest = -2032;
    constexpr u32 kAll = world::kMostSections;
    std::vector<wg::Preset> rows(wg::kPresets.begin(), wg::kPresets.end());
    rows.push_back(rows[settings::preset::kOverworld]);
    rows.back().level_min_y = kLowest, rows.back().level_height = static_cast<i32>(kAll) * 16;
    base::LiveRows made;
    base::LiveTables tables;
    made.take(wg::kPresets, std::move(rows));
    tables.apply(made.patches());
    RegionWork work;
    {
        const NoiseWorld world(1, wg::kPresets.size() - 1);
        std::vector<std::unique_ptr<world::GenChunk>> owned;
        world::GenChunk* chunks[16];
        for (u32 i = 0; i < 16; ++i) {
            owned.emplace_back(world::GenChunk::make(kAll));
            world::GenChunk& c = *owned.back();
            c.x = static_cast<i32>(i % 4), c.z = static_cast<i32>(i / 4), c.sections_count = static_cast<u8>(kAll);
            // Every third section is of stone.
            for (u32 si = 0; si < kAll; ++si) c.sections[si].fill(c.alloc, si % 3 == 0 ? u16{block::kStone} : world::kAir);
            c.one_biome(3);
            c.biome[kAll - 1] = 5;
            prime_heightmaps(c, (1u << hm::kCount) - 1);
            chunks[i] = &c;
        }
        Region r(work, world, chunks, 0, 0, 4, 4);
        r.begin(1, 1);
        EXPECT_EQ(r.height(hm::kWorldSurface, 20, 20), kLowest + 253 * 16);  // (the 253rd section is the last of stone)
        std::mt19937 rng(3);
        std::map<std::array<i32, 3>, u16> put;
        for (u32 n = 0; n < 4000; ++n) {
            const i32 x = static_cast<i32>(rng() % 48), z = static_cast<i32>(rng() % 48);
            const i32 y = kLowest + static_cast<i32>(rng() % (kAll * 16));
            const u16 state = rng() % 2 ? u16{block::kGoldBlock} : rng() % 2 ? u16{block::kStone} : world::kAir;
            ASSERT_TRUE(rng() % 2 ? r.set_block(x, y, z, state) : r.put_raw(x, y, z, state));
            put[{x, y, z}] = state;
            (void)r.block(x, kLowest + static_cast<i32>(rng() % (kAll * 16)),
                          z);  // (sections that are looked at and not written)
        }
        for (const i32 y : {kLowest, kLowest + 511, kLowest + 512, kLowest + 4063}) {
            r.schedule_tick(20, y, 21, 7, false, 0), r.schedule_tick(20, y, 21, 7, false, 0);  // (one a block and type)
            EXPECT_TRUE(r.has_block_tick(20, y, 21, 7));
        }
        EXPECT_FALSE(r.has_block_tick(20, kLowest + 1024, 21, 7) || r.has_block_tick(20, kLowest, 21, 7 + 1));
        EXPECT_EQ(chunks[5]->block_ticks.size(), 4u);
        r.commit();
        const auto of = [&](i32 x, i32 y, i32 z) {
            const auto at = put.find({x, y, z});
            return at != put.end() ? at->second : (y - kLowest) / 16 % 3 == 0 ? u16{block::kStone} : world::kAir;
        };
        for (u32 i = 0; i < 16; i += 5)
            for (i32 y = kLowest; y < -kLowest; ++y)
                for (i32 k = 0; k < 256; k += 3) {
                    const i32 x = chunks[i]->x * 16 + (k & 15), z = chunks[i]->z * 16 + (k >> 4);
                    const u32 up = static_cast<u32>(y - kLowest);
                    ASSERT_EQ(chunks[i]->sections[up / 16].get(static_cast<u32>(k & 15), up % 16, static_cast<u32>(k >> 4)),
                              of(x, y, z))
                        << x << ", " << y << ", " << z;
                }
        EXPECT_EQ(chunks[0]->biome[kAll - 1], 5);
        EXPECT_EQ(chunks[0]->biome[kAll - 2], 3);
    }
    tables.undo();
    const NoiseWorld world(1);
    Nine nine;
    Region r(work, world, nine.chunks, 10, -7, 3, 3);
    r.begin(11, -6);
    EXPECT_EQ(r.block(11 * 16 + 3, 39, -6 * 16 + 5), block::kStone);
    EXPECT_EQ(r.block(11 * 16 + 3, 100, -6 * 16 + 5), world::kAir);
    r.commit();
}
