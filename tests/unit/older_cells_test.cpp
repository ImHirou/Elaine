// SPDX-License-Identifier: GPL-3.0-or-later
// The biomes of a world of 26.3, which kept them by cells of four blocks and was asked for a block's: read by this version, every
// block has the one it was told to have (docs/conventions/what-is-kept-on-disk.md, "Files of an older version").
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "nbt/nbt.hpp"
#include "nbt_bytes.hpp"
#include "older_bytes.hpp"
#include "proto/registries.hpp"
#include "server/save/import.hpp"
#include "temp_dir.hpp"
#include "world/chunk_io.hpp"
#include "world/generator.hpp"
#include "world/store.hpp"
#include "worldgen/climate.hpp"

namespace {

using namespace world;
using older_bytes::Bytes;
namespace biome = proto::reg::worldgen_biome;

constexpr Layout kWorld{-64, -4, 24, true};
constexpr i64 kSeed = 0x0FEDCBA987654321ll;
// Numbers of 26.3 (its reports): badlands, jungle, plains. The last two have others now.
constexpr u32 kThen[3] = {0, 29, 41};
constexpr u16 kNow[3] = {biome::kBadlands, biome::kJungle, biome::kPlains};

// The biome of every cell there is, of the three: with no order in it at all, so that nearly every block is near several.
u32 cell_of(i32 qx, i32 qy, i32 qz) {
    const i32 y = std::clamp(qy, -16, 79);  // (under the lowest and over the highest there is that one again)
    u64 h = static_cast<u64>(static_cast<u32>(qx)) * 0x9E3779B97F4A7C15ull ^
            static_cast<u64>(static_cast<u32>(y)) * 0xC2B2AE3D27D4EB4Full ^
            static_cast<u64>(static_cast<u32>(qz)) * 0x165667B19E3779F9ull;
    h ^= h >> 29, h *= 0xBF58476D1CE4E5B9ull, h ^= h >> 32;
    return static_cast<u32>(h % 3);
}

void le16(Bytes& to, u32 v) { to.push_back(static_cast<u8>(v)), to.push_back(static_cast<u8>(v >> 8)); }
void le32(Bytes& to, u32 v) { le16(to, v & 0xFFFF), le16(to, v >> 16); }

// The chunk at (cx, cz) as 26.3 wrote it: air, and those cells.
Bytes chunk_then(i32 cx, i32 cz) {
    Bytes out{5, 4};
    le32(out, static_cast<u32>(cx)), le32(out, static_cast<u32>(cz));
    out.push_back(24), out.push_back(26);
    for (i32 si = 0; si < 24; ++si) {
        out.push_back(0), le16(out, 0);
        le16(out, kThen[0]), out.push_back(3);
        for (const u32 number : kThen) le16(out, number);
        for (i32 i = 0; i < 64; ++i)
            out.push_back(static_cast<u8>(cell_of(cx * 4 + (i & 3), si * 4 - 16 + (i >> 4), cz * 4 + (i >> 2 & 3))));
    }
    for (u32 i = 0; i < 26 * 2; ++i) out.push_back(0);
    for (u32 part = 0; part < 7; ++part) le32(out, 0);
    return out;
}

// How many blocks of a chunk have another biome than 26.3 told of them; `cell`: what the cells are.
template <class Cell>
u32 told_otherwise(const Chunk& c, Cell&& cell) {
    u32 other = 0;
    for (i32 y = 0; y < 24 * 16; ++y)
        for (i32 z = 0; z < 16; ++z)
            for (i32 x = 0; x < 16; ++x) {
                const worldgen::QuartCell q = worldgen::zoom_cell(kSeed, c.x * 16 + x, y - 64, c.z * 16 + z);
                other +=
                    c.biome_at(static_cast<u32>(y) >> 4, static_cast<u32>((y & 15) << 8 | z << 4 | x)) != cell(q.x, q.y, q.z);
            }
    return other;
}

struct Store {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), biome::kDesert};
    base::Workers workers{2};
    ChunkStore store;
    explicit Store(const std::string& dir) : store(workers, kWorld, gen, dir, false) { gen.seed_of_zoom = kSeed; }
    std::unique_ptr<LoadedChunk> load(i32 cx, i32 cz) {
        store.load(cx, cz);
        for (u32 i = 0; i < 20 && store.loaded().empty(); ++i) workers.drain();
        if (store.loaded().empty()) return nullptr;
        std::unique_ptr<LoadedChunk> lc(store.loaded().back());
        store.loaded().clear();
        return lc;
    }
};

// Six by six chunks about the corner of four regions, each written by 26.3. Those in the middle are read one after the other, and
// written anew: whatever version those around one are of by then - in their files, or waiting to be written -, its blocks are
// what they were, at its edges as well.
TEST(OlderCells, EveryBlockHasTheBiomeItWasToldToHave) {
    TempDir dir;
    {
        Store s(dir.path);
        for (i32 cz = -3; cz < 3; ++cz)
            for (i32 cx = 29; cx < 35; ++cx) s.store.save(cx, cz, chunk_then(cx, cz));
        s.store.finish();
        ASSERT_EQ(s.store.failures(), 0u);
    }
    const auto now = [](i32 qx, i32 qy, i32 qz) { return kNow[cell_of(qx, qy, qz)]; };
    {
        Store s(dir.path);
        for (u32 n = 0; n < 16; ++n) {
            const u32 at = n * 7 % 16;  // (in no order)
            const i32 cx = 30 + static_cast<i32>(at & 3), cz = -2 + static_cast<i32>(at >> 2);
            const auto lc = s.load(cx, cz);
            ASSERT_NE(lc, nullptr);
            EXPECT_EQ(told_otherwise(lc->chunk, now), 0u) << cx << ", " << cz << ", the " << n << "th";
            EXPECT_TRUE(lc->chunk.dirty);
            base::ByteBuf out;
            encode_chunk(lc->chunk, lc->parts, out, -4);
            EXPECT_FALSE(has_cells({out.data, out.len}));
            s.store.save(cx, cz, {out.data, out.len});
            if (n == 7) s.store.finish();
        }
        s.store.finish();
    }
    Store s(dir.path);
    const auto again = s.load(31, -1);
    ASSERT_NE(again, nullptr);
    EXPECT_EQ(told_otherwise(again->chunk, now), 0u);
    EXPECT_FALSE(again->chunk.dirty);
    // At the end of what there is: beyond it lies what the generator makes.
    const auto last = s.load(29, -3);
    ASSERT_NE(last, nullptr);
    EXPECT_EQ(
        told_otherwise(last->chunk, [&](i32 qx, i32 qy,
                                        i32 qz) { return qx < 29 * 4 || qz < -3 * 4 ? u16{biome::kDesert} : now(qx, qy, qz); }),
        0u);
}

// One that is wanted no more while the files around it are looked into, and one beside a file that is none.
TEST(OlderCells, AChunkOfThemCanBeForgotten) {
    TempDir dir;
    {
        Store s(dir.path);
        for (i32 cx = 30; cx < 34; ++cx) s.store.save(cx, 5, chunk_then(cx, 5));
        s.store.save(32, 6, Bytes(40, 9));
        s.store.finish();
    }
    Store s(dir.path);
    s.store.load(31, 5);
    s.store.load(30, 5);
    EXPECT_TRUE(s.store.forget(31, 5));
    for (u32 i = 0; i < 20 && s.store.loaded().empty(); ++i) s.workers.drain();
    ASSERT_EQ(s.store.loaded().size(), 1u);
    EXPECT_EQ(s.store.loaded()[0]->chunk.x, 30);
    delete s.store.loaded()[0];
    s.store.loaded().clear();
    const auto lc = s.load(31, 5);
    ASSERT_NE(lc, nullptr);
    EXPECT_EQ(told_otherwise(lc->chunk, [](i32 qx, i32 qy,
                                           i32 qz) { return qz >> 2 != 5 ? u16{biome::kDesert} : kNow[cell_of(qx, qy, qz)]; }),
              0u);
}

// A cell is found again in what was made of it: a block that went by it.
TEST(OlderCells, ACellHasABlockThatWentByIt) {
    u32 none = 0;
    for (i32 n = 0; n < 20000; ++n) {
        const i32 x = n * 7919 % 4001 - 2000, y = n % 96 - 16, z = n * 104729 % 4003 - 2000;
        const u32 at = block_of_cell(kSeed, x, y, z);
        ASSERT_LT(at, 64u);
        const worldgen::QuartCell q = worldgen::zoom_cell(
            kSeed, x * 4 + static_cast<i32>(at & 3), y * 4 + static_cast<i32>(at >> 4), z * 4 + static_cast<i32>(at >> 2 & 3));
        none += q.x != x || q.y != y || q.z != z;
    }
    EXPECT_EQ(none, 0u);
}

// ---- a world of vanilla's

using namespace nbt_bytes;

Bytes chunk_of_vanilla(u32 version, std::string_view status_is, std::string_view status, std::string_view biomes,
                       const Bytes& more = {}) {
    // Two biomes, a bit a cell: the western half of each layer of cells the one, the eastern the other.
    return Bytes{10} + str("") +
           compound({i("DataVersion", version), s(status_is, status), more,
                     entry(9, "sections",
                           list(10, {compound({b("Y", 1), c("block_states", {l("palette", 8, {str("minecraft:stone")})}),
                                               c(biomes, {l("palette", 8, {str("minecraft:jungle"), str("minecraft:desert")}),
                                                          entry(12, "data", be32(1) + be64(0xCCCCCCCCCCCCCCCCull))})})}))});
}

TEST(OlderCells, AChunkOfVanillasIsKeptWithThem) {
    const Bytes retrogen =
        c("retrogen", {s("target_status", "minecraft:full"), entry(9, "statuses_to_rerun", list(8, {str("minecraft:biomes")}))});
    for (const Bytes& of : {chunk_of_vanilla(5023, "Status", "minecraft:full", "biomes"),
                            chunk_of_vanilla(5136, "status", "minecraft:noise_biomes", "noise_biomes", retrogen)}) {
        nbt::Doc doc, none;
        ASSERT_EQ(doc.parse(of, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
        base::ByteBuf out;
        server::ImportStats stats;
        std::string err;
        ASSERT_TRUE(server::import_chunk(doc, none, 3, -2, kWorld, out, stats, err)) << err;
        EXPECT_EQ(stats.chunks, 1u);
        ASSERT_TRUE(has_cells({out.data, out.len}));
        FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), biome::kDesert);
        gen.seed_of_zoom = kSeed;
        LoadedChunk lc;
        ASSERT_TRUE(load_chunk({out.data, out.len}, 3, -2, kWorld, gen, lc, err)) << err;
        EXPECT_EQ(told_otherwise(lc.chunk,
                                 [](i32 qx, i32 qy, i32 qz) -> u16 {
                                     if (qx >> 2 != 3 || qz >> 2 != -2) return biome::kDesert;
                                     if (qy >> 2 != 1) return biome::kPlains;  // (of a section that says none)
                                     return qx & 2 ? biome::kDesert : biome::kJungle;
                                 }),
                  0u);
    }
    // Of one that vanilla was still making, nothing is anybody's.
    for (const Bytes& of : {chunk_of_vanilla(5023, "Status", "minecraft:features", "biomes"),
                            chunk_of_vanilla(5136, "status", "minecraft:noise_biomes", "noise_biomes")}) {
        nbt::Doc doc, none;
        ASSERT_EQ(doc.parse(of, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
        base::ByteBuf out;
        server::ImportStats stats;
        std::string err;
        ASSERT_TRUE(server::import_chunk(doc, none, 3, -2, kWorld, out, stats, err)) << err;
        EXPECT_EQ(stats.unfinished, 1u);
    }
}

}  // namespace
