// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk that a world of 1.17 had finished - with somebody's house in it, it may be - and that a newer vanilla upgraded and
// nobody was in since: it says that it is not finished, for the world has gone below y 0 and there is nothing beneath it yet
// (ChunkHeightAndBiomeFix, RetroGen). An import takes it as it lies, and the generator's goes beneath (server/save/import.hpp,
// world/chunk_io.cpp).
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "nbt/nbt.hpp"
#include "nbt_bytes.hpp"
#include "proto/registries.hpp"
#include "server/save/import.hpp"
#include "temp_dir.hpp"
#include "world/block.hpp"
#include "world/chunk_io.hpp"
#include "world/gen_chunk.hpp"
#include "world/generator.hpp"
#include "world/store.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace world;
using namespace nbt_bytes;
namespace blk = proto::gen::block;
namespace biome = proto::reg::worldgen_biome;

constexpr Layout kWorld{-64, -4, 24, true};
constexpr i32 kX = 3, kZ = -2;

// A generator that works in stages and makes one thing everywhere: stone from the bottom of the world up to y 63, of dark forest,
// and in it below y 0 and above a chest, a spider that is to be made, water that is to flow and gold in the middle of each
// section.
class Deep final : public ChunkGenerator {
  public:
    bool staged() const override { return true; }
    void make_base(i32 cx, i32 cz, const GenAround&, GenChunk& g) override {
        g.x = cx, g.z = cz;
        g.sections_count = 24;
        g.one_biome(biome::kDarkForest);
        for (u32 si = 0; si < 8; ++si) {
            g.sections[si].fill(g.alloc, static_cast<BlockState>(blk::kStone));
            g.sections[si].set(g.alloc, 0x888, static_cast<BlockState>(blk::kGoldBlock));
        }
        for (const u32 y : {20u, 100u}) {  // y -44 and 36
            g.sections[y >> 4].set(g.alloc, (y & 15) << 8 | 0x33, static_cast<BlockState>(blk::kChest));
            g.sections[y >> 4].set(g.alloc, (y & 15) << 8 | 0x35, static_cast<BlockState>(blk::kWater));
            g.block_entities.push_back({y << 8 | 0x33, 0, 0});
            g.fluid_ticks.push_back({proto::gen::fluid::kWater, 5, 3, y, 0, 0});
            g.marks.push_back(y >> 4 << 12 | (y & 15) << 4 | 3 << 8 | 6);
            const Bytes tag =
                root(10, compound({s("id", "minecraft:spider"),
                                   l("Pos", 6,
                                     {be64(0x4049000000000000ull), be64(y == 20 ? 0xC046000000000000ull : 0x4042000000000000ull),
                                      be64(0xC03F000000000000ull)})}));
            const u32 len = static_cast<u32>(tag.size());
            for (u32 i = 0; i < 4; ++i) g.entities.push_back(static_cast<u8>(len >> 8 * i));
            g.entities.insert(g.entities.end(), tag.begin(), tag.end());
            ++g.entity_count;
        }
        g.structure_boxes = {{1, true, 0xF0, 0xF0, -50, -20}, {2, true, 0xF0, 0xF0, -10, 30}, {3, true, 0xF0, 0xF0, 10, 30}};
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }
};

Bytes longs(std::string_view name, const std::vector<u64>& v) {
    Bytes out = be32(static_cast<u32>(v.size()));
    for (const u64 x : v) out = out + be64(x);
    return entry(12, name, out);
}

// The chunk: the old world's bottom at y 0 to 4 - bedrock at y 0 but in two columns, and all of bedrock at y 4 -, planks at y 5,
// a chest at y 9, and air. `says`: how it is said that it is not finished. `more`: other sections.
Bytes chunk_of_1_17(u32 version, std::initializer_list<Bytes> says, const Bytes& more = {}) {
    std::vector<u64> data(256, 0x2222222222222222ull);  // [2]: air
    for (u32 w = 0; w < 16; ++w) data[w] = 0, data[4 * 16 + w] = 0, data[5 * 16 + w] = 0x1111111111111111ull;
    data[0] = 0x20ull;                         // x 1, z 0
    data[2 * 1] = 0x2ull << 20;                // x 5, z 2 (sixteen to a long: a row)
    data[9 * 16 + 7] = 0x2222222232222222ull;  // a chest: x 7, z 7
    const Bytes section =
        compound({b("Y", 0),
                  c("block_states", {l("palette", 10,
                                       {compound({s("id", "minecraft:bedrock")}), compound({s("id", "minecraft:oak_planks")}),
                                        compound({s("id", "minecraft:air")}), compound({s("id", "minecraft:chest")})}),
                                     longs("data", data)}),
                  c(version == 5023 ? "biomes" : "noise_biomes", {l("palette", 8, {str("minecraft:jungle")})})});
    Bytes entries;
    for (const Bytes& e : says) entries = entries + e;
    const Bytes sections = more.empty() ? list(10, {section}) : list(10, {section, more});
    return Bytes{10} + str("") +
           compound(
               {i("DataVersion", version), i("xPos", kX), i("zPos", static_cast<u32>(kZ)), entries, b("isLightOn", 1),
                entry(9, "sections", sections),
                entry(9, "block_entities",
                      list(10, {compound({s("id", "minecraft:chest"), i("x", kX * 16 + 7), i("y", 9), i("z", kZ * 16 + 7)})})),
                entry(9, "entities",
                      list(10, {compound({s("id", "minecraft:armor_stand"), s("CustomName", "Bert"),
                                          l("Pos", 6,
                                            {be64(0x4049000000000000ull), be64(0x4018000000000000ull),
                                             be64(0xC03F000000000000ull)})})}))});
}
// Bit 1 and bit 2 * 16 + 5.
const std::vector<u64> kHoles{1ull << 1 | 1ull << 37};
const Bytes kOf26_3 = s("Status", "minecraft:empty") +
                      c("below_zero_retrogen", {s("target_status", "minecraft:spawn"), longs("missing_bedrock", kHoles)});
const Bytes kOf26_4 =
    s("status", "minecraft:noise_biomes") +
    c("retrogen", {s("target_status", "minecraft:spawn"), b("has_below_zero_retrogen", 1), longs("missing_bedrock", kHoles),
                   entry(9, "statuses_to_rerun", list(8, {str("minecraft:biomes"), str("minecraft:terrain")}))});

struct Imported {
    base::ByteBuf out;
    server::ImportStats stats;
    std::string err;
    explicit Imported(const Bytes& of) {
        nbt::Doc doc, none;
        EXPECT_EQ(doc.parse(of, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
        EXPECT_TRUE(server::import_chunk(doc, none, kX, kZ, kWorld, out, stats, err)) << err;
    }
};

// The chunk as a world with that generator reads it, out of its file.
std::unique_ptr<LoadedChunk> read(ChunkStore& store, base::Workers& workers) {
    store.load(kX, kZ);
    for (u32 n = 0; n < 2000 && store.loaded().empty(); ++n) store.tick(n), workers.drain();
    if (store.loaded().empty()) return nullptr;
    std::unique_ptr<LoadedChunk> lc(store.loaded().back());
    store.loaded().clear();
    return lc;
}

TEST(ImportBeneath, AHouseOf1_17StandsAndTheGeneratorsIsBeneathIt) {
    for (const auto& [version, says] : {std::pair{5023u, kOf26_3}, std::pair{5136u, kOf26_4}}) {
        const Imported in(chunk_of_1_17(version, {says}));
        EXPECT_EQ(in.stats.chunks, 1u);
        EXPECT_EQ(in.stats.of_1_17, 1u);
        EXPECT_EQ(in.stats.unfinished, 0u);
        EXPECT_EQ(in.stats.block_entities, 1u);
        TempDir dir;
        Deep gen;
        base::Workers workers(2);
        base::ByteBuf again;
        {
            ChunkStore store(workers, kWorld, gen, dir.path, false);
            store.save(kX, kZ, {in.out.data, in.out.len});
            store.finish();
            const auto lc = read(store, workers);
            ASSERT_NE(lc, nullptr);
            const Chunk& c = lc->chunk;
            EXPECT_TRUE(c.dirty);
            EXPECT_FALSE(lc->fresh);
            // Above: what it was, but for the old world's bottom.
            const Section& first = c.sections[4];
            EXPECT_EQ(first.get(8, 5, 8), blk::kOakPlanks);
            EXPECT_EQ(first.get(8, 6, 8), kAir);
            EXPECT_EQ(first.get(8, 0, 8), blk::kDeepslate);
            EXPECT_EQ(first.get(8, 4, 8), blk::kDeepslate);
            EXPECT_EQ(first.get(1, 0, 0), kAir);
            EXPECT_EQ(first.get(5, 0, 2), kAir);
            for (u32 si = 5; si < 24; ++si) EXPECT_TRUE(c.sections[si].uniform() && c.sections[si].get(0) == kAir) << si;
            EXPECT_EQ(c.biome_at(4, 0xF88), biome::kJungle);
            // Beneath: the generator's, and nothing where the bottom had a hole.
            for (u32 si = 0; si < 4; ++si) {
                EXPECT_EQ(c.sections[si].get(8, 8, 8), blk::kGoldBlock) << si;
                EXPECT_EQ(c.sections[si].get(9, 3, 9), blk::kStone) << si;
                EXPECT_EQ(c.sections[si].get(1, 7, 0), kAir) << si;
                EXPECT_EQ(c.sections[si].get(5, 7, 2), kAir) << si;
                EXPECT_EQ(c.biome_at(si, 0x888), biome::kDarkForest) << si;
            }
            EXPECT_EQ(c.sections[1].get(3, 4, 3), blk::kChest);
            // What is in it, of what lies there alone.
            ASSERT_EQ(lc->parts.made_block_entities.size(), 8u);
            EXPECT_EQ(load_le<u32>(lc->parts.made_block_entities.data()), 20u << 8 | 0x33);
            ASSERT_EQ(lc->parts.fluid_ticks.size(), 5u + 9);
            EXPECT_EQ(load_le<u32>(lc->parts.fluid_ticks.data() + 1), 1u);
            ASSERT_EQ(c.post_process.len, 4u);
            EXPECT_EQ(load_le<u32>(c.post_process.bytes), 1u << 12 | 4 << 4 | 3 << 8 | 6);
            ASSERT_EQ(c.structure_boxes.len, sizeof(StructureBox));
            EXPECT_EQ(reinterpret_cast<const StructureBox*>(c.structure_boxes.bytes)->y0, -50);
            const std::string_view made(reinterpret_cast<const char*>(c.made_entities.bytes), c.made_entities.len);
            const auto spider = made.find("minecraft:spider"), stand = made.find("Bert");
            EXPECT_TRUE(spider != made.npos && made.find("minecraft:spider", spider + 1) == made.npos) << "the one beneath";
            EXPECT_NE(stand, made.npos) << "who stood in the house";
            EXPECT_FALSE(lc->parts.block_entities.empty());
            // It is dark in the stone and light over the planks.
            EXPECT_EQ(c.sky[1 + 2].get(0x399), 0);
            EXPECT_EQ(c.sky[1 + 4].get(0x688), 15);
            encode_chunk(c, lc->parts, again, -4);
            store.save(kX, kZ, {again.data, again.len});
            store.finish();
        }
        // Once: the next time it is a chunk as any other.
        ChunkStore store(workers, kWorld, gen, dir.path, false);
        const auto lc = read(store, workers);
        ASSERT_NE(lc, nullptr);
        EXPECT_FALSE(lc->chunk.dirty);
        EXPECT_EQ(lc->chunk.sections[4].get(8, 5, 8), blk::kOakPlanks);
        EXPECT_EQ(lc->chunk.sections[0].get(8, 8, 8), blk::kGoldBlock);
        EXPECT_TRUE(lc->parts.made_block_entities.empty());
    }
}

// Where nothing makes what is beneath - a flat world, one whose generator is not here -, it stays as it is, bottom and all.
TEST(ImportBeneath, WithoutAGeneratorItIsAsItWas) {
    const Imported in(chunk_of_1_17(5023, {kOf26_3}));
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), biome::kPlains);
    LoadedChunk lc;
    std::string err;
    ASSERT_TRUE(load_chunk({in.out.data, in.out.len}, kX, kZ, kWorld, gen, lc, err)) << err;
    EXPECT_FALSE(lc.unmade);
    EXPECT_EQ(lc.chunk.sections[4].get(8, 0, 8), blk::kBedrock);
    EXPECT_EQ(lc.chunk.sections[4].get(8, 5, 8), blk::kOakPlanks);
    for (u32 si = 0; si < 4; ++si) EXPECT_TRUE(lc.chunk.sections[si].uniform() && lc.chunk.sections[si].get(0) == kAir) << si;
    EXPECT_NE(lc.chunk.made_entities.len, 0u);
}

// One that vanilla had begun to put something beneath has that and no more; one that the old world had not finished is nobody's.
TEST(ImportBeneath, WhatIsBegunStaysAndWhatWasNeverFinishedIsTheGenerators) {
    const Bytes stone =
        compound({b("Y", static_cast<u8>(-2)), c("block_states", {l("palette", 10, {compound({s("id", "minecraft:stone")})})})});
    const Imported begun(chunk_of_1_17(5023, {kOf26_3}, stone));
    EXPECT_EQ(begun.stats.of_1_17, 1u);
    Deep gen;
    LoadedChunk lc;
    std::string err;
    ASSERT_TRUE(load_chunk({begun.out.data, begun.out.len}, kX, kZ, kWorld, gen, lc, err)) << err;
    EXPECT_FALSE(lc.unmade);
    EXPECT_EQ(lc.chunk.sections[2].get(8, 8, 8), blk::kStone);
    EXPECT_EQ(lc.chunk.sections[4].get(8, 0, 8), blk::kBedrock);
    for (const std::string_view target : {"minecraft:features", "minecraft:biomes"}) {
        const Imported never(
            chunk_of_1_17(5023, {s("Status", "minecraft:empty") + c("below_zero_retrogen", {s("target_status", target)})}));
        EXPECT_EQ(never.stats.unfinished, 1u);
        EXPECT_EQ(never.stats.chunks, 0u);
        EXPECT_EQ(never.stats.of_1_17, 0u);
    }
}

}  // namespace
