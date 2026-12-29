// SPDX-License-Identifier: GPL-3.0-or-later
// The life of a chunk outside the game: workers, region files, a chunk as bytes, a dimension that
// saves, forgets and reads back - and the import of a vanilla chunk.
//
// The vanilla chunk is written out by hand from the layouts in the jar (nbt_bytes.hpp), never by
// the code under test.
#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>

#include "base/clock.hpp"
#include "base/workers.hpp"
#include "block_entity_tags.hpp"
#include "nbt/nbt.hpp"
#include "nbt_bytes.hpp"
#include "older_bytes.hpp"
#include "proto/frame.hpp"
#include "proto/wire.hpp"
#include "server/save/import.hpp"
#include "server/save/import_structures.hpp"
#include "server/save/persist.hpp"
#include "temp_dir.hpp"
#include "world/biomes.hpp"
#include "world/chunk_codec.hpp"
#include "world/chunk_io.hpp"
#include "world/dimension.hpp"
#include "world/gen_pipeline.hpp"
#include "world/region.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

using namespace world;
namespace blk = proto::gen::block;

namespace {

constexpr Layout kOverworld{-64, -4, 24, true};

// What a loop that pumps until something is there does between two ticks: it sleeps until a worker has finished with something
// (base::Workers::wait). A loop that only gives its turn away has turned a hundred thousand times before a worker gets one, on a
// machine that has other work.
void wait_for(base::Workers& workers) {
    if (workers.threads() != 0) workers.wait(base::now_ns() + 1'000'000);
}

std::vector<u8> bytes_of(std::mt19937& rng, usize n, bool compressible) {
    std::vector<u8> v(n);
    for (u8& b : v) b = compressible ? static_cast<u8>(rng() % 3) : static_cast<u8>(rng());
    return v;
}

// Hills of stone with glowstone in them and overhangs: light that crosses chunk borders, sections
// that store light only because of the chunk next door.
struct Hills final : ChunkGenerator {
    static u32 hash(i32 x, i32 z) {
        u32 h = static_cast<u32>(x) * 0x9E3779B1u ^ static_cast<u32>(z) * 0x85EBCA77u;
        h ^= h >> 15;
        h *= 0x2C1B3C6Du;
        return h ^ (h >> 12);
    }
    static i32 height(i32 x, i32 z) {  // a tower every few columns, low ground between
        const u32 h = hash(x >> 2, z >> 2);
        return (h % 7 == 0) ? 10 + static_cast<i32>(h % 40) : 3 + static_cast<i32>(h % 5);
    }
    void generate(Chunk& c, SectionAllocator& a) override {
        std::vector<BlockState> states(Section::kVolume);
        for (u32 si = 0; si < c.sections_count; ++si) {
            c.biome[si] = 0;
            bool any = false;
            for (u32 i = 0; i < Section::kVolume; ++i) {
                const i32 x = c.x * 16 + static_cast<i32>(i & 15), z = c.z * 16 + static_cast<i32>((i >> 4) & 15);
                const i32 y = static_cast<i32>(si * 16 + (i >> 8));
                const i32 top = height(x, z);
                BlockState s = kAir;
                if (y < top) s = static_cast<BlockState>(hash(x * 31 + y, z) % 97 == 0 ? blk::kGlowstone : blk::kStone);
                if (y == top + 6 && hash(x, z) % 11 == 0) s = static_cast<BlockState>(blk::kGlass);  // something in the air
                states[i] = s;
                any |= s != kAir;
            }
            if (any) c.sections[si].assign(a, states.data());
        }
    }
    i32 sea_level() const override { return 0; }
    i32 spawn_height() const override { return 0; }
    bool is_flat() const override { return false; }
};

std::vector<u8> frame_of(Dimension& dim, i32 x, i32 z) {
    const std::span<const u8> f = dim.frame(x, z);
    return {f.begin(), f.end()};
}

}  // namespace

// ---------------------------------------------------------------------------- workers

TEST(Workers, TasksRunOnWorkersAndComeBackToTheOwner) {
    for (const u32 threads : {0u, 1u, 3u}) {
        base::Workers workers(threads);
        struct State {
            std::atomic<u32> worked{0};
            u32 done = 0;
            u64 sum = 0;
            std::thread::id owner = std::this_thread::get_id();
            bool on_owner = true;
        } state;
        for (u64 i = 1; i <= 500; ++i) {
            base::Task t;
            t.work = [](base::Task& task) {
                static_cast<State*>(task.ctx)->worked.fetch_add(1);
                task.b = task.a * task.a;
            };
            t.done = [](base::Task& task) {
                auto* s = static_cast<State*>(task.ctx);
                ++s->done;
                s->sum += task.b;
                s->on_owner &= std::this_thread::get_id() == s->owner;
            };
            t.ctx = &state;
            t.a = i;
            workers.submit(t, 1 + static_cast<u32>(i % 3));
        }
        EXPECT_EQ(workers.in_flight(), 500u);
        workers.drain();
        EXPECT_EQ(workers.in_flight(), 0u);
        EXPECT_EQ(state.worked.load(), 500u);
        EXPECT_EQ(state.done, 500u);
        EXPECT_EQ(state.sum, 500ull * 501 * 1001 / 6);
        EXPECT_TRUE(state.on_owner) << threads << " threads";
    }
}

// More tasks than a worker's two rings hold, and nobody polls meanwhile: the owner must not end
// up waiting for room to submit while the worker waits for room to answer.
TEST(Workers, MoreTasksAtOnceThanTheRingsHold) {
    base::Workers workers(1);
    u64 sum = 0;
    constexpr u64 kTasks = 30000;
    for (u64 i = 1; i <= kTasks; ++i) {
        base::Task t;
        t.work = [](base::Task& task) { task.b = task.a + 1; };
        t.done = [](base::Task& task) { *static_cast<u64*>(task.ctx) += task.b; };
        t.ctx = &sum;
        t.a = i;
        workers.submit(t);
    }
    workers.drain();
    EXPECT_EQ(sum, kTasks * (kTasks + 1) / 2 + kTasks);
    EXPECT_EQ(workers.in_flight(), 0u);
}

// The owner sleeps until a task is done or its time is up, whichever is first.
TEST(Workers, TheOwnerWaitsForATaskOrForItsDeadline) {
    base::Workers workers(2);
    u64 t0 = base::now_ns();
    EXPECT_FALSE(workers.wait(t0 + 5 * base::kNsPerMs));  // nothing is out
    EXPECT_GE(base::now_ns() - t0, 5 * base::kNsPerMs);
    static std::atomic<u32> done_count;
    done_count = 0;
    for (u32 round = 0; round < 200; ++round) {
        workers.submit({[](base::Task&) { std::this_thread::sleep_for(std::chrono::microseconds(200)); },
                        [](base::Task&) { done_count.fetch_add(1); }, nullptr, nullptr, 0, 0, 0, 0});
        workers.kick();
        t0 = base::now_ns();
        ASSERT_TRUE(workers.wait(t0 + 10 * base::kNsPerSec)) << "round " << round;
        EXPECT_LT(base::now_ns() - t0, 5 * base::kNsPerSec);
        EXPECT_EQ(workers.poll(), 1u);
    }
    EXPECT_EQ(done_count.load(), 200u);
    // Without threads a task is done when it is handed in.
    base::Workers none(0);
    EXPECT_FALSE(none.wait(base::now_ns() + base::kNsPerMs));
    none.submit({[](base::Task&) {}, nullptr, nullptr, nullptr, 0, 0, 0, 0});
    EXPECT_TRUE(none.wait(base::now_ns() + base::kNsPerMs));
    EXPECT_EQ(none.poll(), 1u);
}

TEST(Workers, ADoneMaySubmitTheNextStep) {
    for (const u32 threads : {0u, 2u}) {
        base::Workers workers(threads);
        struct Chain {
            base::Workers* workers;
            u32 steps = 0;
        } chain{&workers};
        base::Task t;
        t.work = [](base::Task&) {};
        t.done = [](base::Task& task) {
            auto* c = static_cast<Chain*>(task.ctx);
            if (++c->steps < 50) c->workers->submit(task);
        };
        t.ctx = &chain;
        workers.submit(t);
        workers.drain();
        EXPECT_EQ(chain.steps, 50u);
    }
}

// ---------------------------------------------------------------------------- region files

TEST(Region, ChunksComeBackAsTheyWereWritten) {
    TempDir dir;
    const std::string path = dir.path + "/r.0.0.rgn";
    std::mt19937 rng(7);
    std::map<u32, std::vector<u8>> chunks;
    std::string err;
    {
        RegionFile file;
        EXPECT_FALSE(file.open(path, false, err));  // no such file, and none is made
        EXPECT_TRUE(err.empty());
        ASSERT_TRUE(file.open(path, true, err)) << err;
        std::vector<RegionFile::Put> batch;
        for (const u32 index : {0u, 1u, 33u, 512u, 1023u}) {
            chunks[index] = bytes_of(rng, 100 + rng() % 9000, index != 33);
            batch.push_back({index, chunks[index]});
        }
        ASSERT_TRUE(file.write(batch, true, err)) << err;
        std::vector<u8> raw;
        for (const auto& [index, bytes] : chunks) {
            ASSERT_TRUE(region_read(file.fd, file.table[index], raw, err)) << err;
            EXPECT_EQ(raw, bytes);
        }
    }
    RegionFile again;
    ASSERT_TRUE(again.open(path, false, err)) << err;
    std::vector<u8> raw;
    for (u32 i = 0; i < kRegionChunks; ++i) {
        if (!chunks.count(i)) {
            EXPECT_EQ(again.table[i].sector, 0u);
            continue;
        }
        ASSERT_TRUE(region_read(again.fd, again.table[i], raw, err)) << err;
        EXPECT_EQ(raw, chunks[i]);
    }
}

TEST(Region, ADirectoryHasRegionsOrHasNone) {
    TempDir dir;
    EXPECT_FALSE(has_regions(dir.path));
    EXPECT_FALSE(has_regions(dir.path + "/none"));
    for (const char* name : {"poi.bin", "r.0.0.rgn.12.tmp", "r.0.0.bin", "a.r.0.0.rgn"})
        std::ofstream(dir.path + "/" + name) << "x";
    std::filesystem::create_directories(dir.path + "/r.0.0.rgn~");
    EXPECT_FALSE(has_regions(dir.path));
    std::ofstream(dir.path + "/r.-3.12.rgn") << "x";
    EXPECT_TRUE(has_regions(dir.path));
}

TEST(Region, ARewrittenChunkLeavesItsSectorsToTheNext) {
    TempDir dir;
    const std::string path = dir.path + "/r.-1.2.rgn";
    std::mt19937 rng(3);
    std::string err;
    RegionFile file;
    ASSERT_TRUE(file.open(path, true, err)) << err;
    std::vector<std::vector<u8>> now(kRegionChunks);
    // Many rounds of rewriting a fixed set of chunks: the file must not grow without bound, and
    // no two chunks may ever share a sector.
    u64 largest = 0;
    for (int round = 0; round < 40; ++round) {
        std::vector<RegionFile::Put> batch;
        std::vector<u32> picked;
        for (int k = 0; k < 20; ++k) picked.push_back(rng() % 64);
        std::sort(picked.begin(), picked.end());
        picked.erase(std::unique(picked.begin(), picked.end()), picked.end());
        for (const u32 index : picked) {
            now[index] = bytes_of(rng, 200 + rng() % 6000, false);
            batch.push_back({index, now[index]});
        }
        ASSERT_TRUE(file.write(batch, false, err)) << err;
        std::vector<u8> owner(file.sectors, 0);
        for (u32 i = 0; i < kRegionChunks; ++i) {
            const RegionEntry& e = file.table[i];
            if (!e.sector) continue;
            for (u32 s = e.sector; s < e.sector + (e.bytes + kRegionSector - 1) / kRegionSector; ++s) {
                ASSERT_LT(s, file.sectors);
                ASSERT_EQ(owner[s], 0) << "sector " << s << " is in two chunks";
                owner[s] = 1;
            }
        }
        largest = std::max<u64>(largest, file.sectors);
    }
    std::vector<u8> raw;
    usize live = 0;
    for (u32 i = 0; i < 64; ++i) {
        if (now[i].empty()) continue;
        ASSERT_TRUE(region_read(file.fd, file.table[i], raw, err)) << err;
        EXPECT_EQ(raw, now[i]);
        live += now[i].size();
    }
    // Random bytes do not deflate: the file is the chunks, the header and what a rewrite needs
    // beside the copy it replaces.
    EXPECT_LT(largest * kRegionSector, 3 * live + 64 * 1024);
}

TEST(Region, DamageIsFoundNotParsed) {
    TempDir dir;
    const std::string path = dir.path + "/r.0.0.rgn";
    std::mt19937 rng(1);
    std::string err;
    const std::vector<u8> chunk = bytes_of(rng, 5000, true);
    RegionEntry entry;
    {
        RegionFile file;
        ASSERT_TRUE(file.open(path, true, err)) << err;
        const RegionFile::Put put{7, chunk};
        ASSERT_TRUE(file.write({&put, 1}, false, err)) << err;
        entry = file.table[7];
        const u8 flip = 0xFF;
        ASSERT_TRUE(base::pwrite_all(file.fd, &flip, 1, static_cast<u64>(entry.sector) * kRegionSector + 3));
        std::vector<u8> raw;
        EXPECT_FALSE(region_read(file.fd, entry, raw, err));
        EXPECT_EQ(err, "checksum does not match");
    }
    // An entry that points past the end of the file, and one into the header: neither is a chunk.
    {
        RegionFile file;
        ASSERT_TRUE(file.open(path, false, err)) << err;
        RegionEntry bad[2] = {{1u << 20, 100, 100, 0}, {2, 100, 100, 0}};
        ASSERT_TRUE(base::pwrite_all(file.fd, reinterpret_cast<const u8*>(bad), sizeof bad, 16 + 16 * 100));
    }
    RegionFile file;
    ASSERT_TRUE(file.open(path, false, err)) << err;
    EXPECT_EQ(file.table[100].sector, 0u);
    EXPECT_EQ(file.table[101].sector, 0u);
    EXPECT_EQ(file.table[7].sector, entry.sector);
    // Something that is not a region file is not opened as one.
    const std::string other = dir.path + "/r.1.1.rgn";
    {
        RegionFile junk;
        ASSERT_TRUE(junk.open(other, true, err));
        const char text[] = "this is not a region";
        ASSERT_TRUE(base::pwrite_all(junk.fd, reinterpret_cast<const u8*>(text), sizeof text, 0));
    }
    RegionFile junk;
    EXPECT_FALSE(junk.open(other, false, err));
    EXPECT_FALSE(err.empty());
}

// ---------------------------------------------------------------------------- a chunk as bytes

TEST(ChunkBytes, SectionsOfEveryWidthBiomesAndLightComeBack) {
    std::mt19937 rng(11);
    ChunkArena arena;
    SectionAllocator alloc(arena);
    Chunk c;
    c.x = -3, c.z = 77;
    c.sections_count = 24, c.light_count = 26;
    std::vector<std::vector<BlockState>> blocks(24, std::vector<BlockState>(Section::kVolume, kAir));
    const u32 distinct[] = {1, 2, 3, 5, 16, 17, 33, 100, 256, 300};
    for (u32 si = 0; si < 10; ++si) {
        std::vector<BlockState> pal;
        while (pal.size() < distinct[si]) pal.push_back(static_cast<BlockState>(rng() % state::kCount));
        for (BlockState& s : blocks[si]) s = pal[rng() % pal.size()];
        c.sections[si].assign(alloc, blocks[si].data());
        c.biome[si] = static_cast<u16>(si);
    }
    // A section that was edited down to one live state and a dead palette slot.
    c.sections[10].set(alloc, 5, static_cast<BlockState>(blk::kStone));
    c.sections[10].set(alloc, 6, static_cast<BlockState>(blk::kGlass));
    c.sections[10].set(alloc, 6, kAir);
    blocks[10][5] = static_cast<BlockState>(blk::kStone);
    // Two sections of several biomes: a palette, and more than one holds.
    BiomeSection biomes[kMaxSections];
    std::vector<u16> its_biomes[2];
    ChunkArena biome_arena;
    for (u32 k = 0; k < 2; ++k) {
        for (u32 i = 0; i < Section::kVolume; ++i)
            its_biomes[k].push_back(static_cast<u16>(k ? rng() % biome_count() : std::array{7, 1, 40}[rng() % 3]));
        if (k)
            for (u32 i = 0; i < 300; ++i) its_biomes[k][i * 3] = static_cast<u16>(i % biome_count());
        biomes[3 + k] = pack_biomes(its_biomes[k].data(), c.biome[3 + k], [&](usize n) { return biome_arena.alloc(n); });
    }
    c.biomes = biomes;
    u8 array[LightLayer::kBytes];
    for (u8& b : array) b = static_cast<u8>(rng());
    c.sky[0].v = 1;                                   // stored, never written
    c.sky[1].v = 16;                                  // DataLayer(15)
    c.sky[2].v = reinterpret_cast<uintptr_t>(array);  // an array
    c.block[2].v = 17 + 4;                            // an array that was folded: every nibble 4
    c.status = ChunkStatus::Lit;
    c.modified = true;
    const u8 kept[] = {1, 2, 3, 4, 5};
    c.keep = {sizeof kept, const_cast<u8*>(kept)};
    const u8 be[] = {9, 9, 9}, ents[] = {8, 8};

    base::ByteBuf out;
    encode_chunk(c, {{be, sizeof be}, {ents, sizeof ents}}, out);
    Hills gen;
    LoadedChunk lc;
    std::string err;
    ASSERT_TRUE(load_chunk({out.data, out.len}, -3, 77, kOverworld, gen, lc, err)) << err;
    const Chunk& r = lc.chunk;
    EXPECT_TRUE(r.loaded_lit);
    EXPECT_TRUE(r.modified);
    EXPECT_FALSE(r.dirty);
    EXPECT_FALSE(lc.fresh);
    for (u32 si = 0; si < 24; ++si) {
        for (u32 i = 0; i < Section::kVolume; ++i) ASSERT_EQ(r.sections[si].get(i), blocks[si][i]) << si << " " << i;
        EXPECT_EQ(r.sections[si].non_air, c.sections[si].non_air);
        EXPECT_EQ(r.biome[si], c.biome[si]);
    }
    ASSERT_NE(r.biomes, nullptr);
    EXPECT_EQ(r.biomes[3].count, 3);
    for (u32 i = 0; i < Section::kVolume; ++i)
        for (u32 k = 0; k < 2; ++k) ASSERT_EQ(r.biome_at(3 + k, i), its_biomes[k][i]) << k << ", block " << i;
    EXPECT_EQ(r.biomes[0].bits, 0);
    EXPECT_EQ(r.sky[0].v, 1u);
    EXPECT_EQ(r.sky[1].v, 16u);
    ASSERT_TRUE(r.sky[2].has_array());
    EXPECT_EQ(0, std::memcmp(r.sky[2].array(), array, LightLayer::kBytes));
    EXPECT_EQ(r.block[2].v, 17u + 4);
    EXPECT_FALSE(r.sky[3].present());
    EXPECT_EQ(std::vector<u8>(lc.parts.block_entities.begin(), lc.parts.block_entities.end()), std::vector<u8>({9, 9, 9}));
    EXPECT_EQ(std::vector<u8>(lc.parts.entities.begin(), lc.parts.entities.end()), std::vector<u8>({8, 8}));
    ASSERT_EQ(r.keep.len, sizeof kept);
    EXPECT_EQ(0, std::memcmp(r.keep.bytes, kept, sizeof kept));
    // What follows from the blocks was worked out again.
    EXPECT_NE(r.filled_sections, 0u);
    EXPECT_NE(r.world_surface.get(0), 0u);

    // The chunk of another place, and one that is cut short anywhere, is refused - never read past.
    LoadedChunk elsewhere;
    EXPECT_FALSE(load_chunk({out.data, out.len}, -3, 78, kOverworld, gen, elsewhere, err));
    for (u32 n = 1; n < out.len; n += std::max<u32>(1, out.len / 257)) {
        LoadedChunk cut;
        EXPECT_FALSE(load_chunk({out.data, n}, -3, 77, kOverworld, gen, cut, err)) << n;
    }
    // Bytes that are not a chunk: every single-byte change is either caught or gives a chunk
    // whose every block is a state that exists.
    std::vector<u8> damaged(out.data, out.data + out.len);
    for (int k = 0; k < 400; ++k) {
        const usize at = rng() % damaged.size();
        const u8 was = damaged[at];
        damaged[at] = static_cast<u8>(rng());
        LoadedChunk d;
        if (load_chunk(damaged, -3, 77, kOverworld, gen, d, err)) {
            for (u32 si = 0; si < 24; ++si)
                for (u32 i = 0; i < Section::kVolume; i += 97) {
                    ASSERT_LT(d.chunk.sections[si].get(i), state::kCount);
                    (void)d.chunk.biome_at(si, i);  // (whichever it is: nothing is read past its palette)
                }
        }
        damaged[at] = was;
    }
}

TEST(ChunkBytes, NoBytesMeanTheGenerator) {
    Hills gen;
    LoadedChunk lc;
    std::string err;
    ASSERT_TRUE(load_chunk({}, 4, -9, kOverworld, gen, lc, err)) << err;
    EXPECT_TRUE(lc.fresh);
    EXPECT_TRUE(lc.chunk.dirty);
    EXPECT_FALSE(lc.chunk.loaded_lit);
    EXPECT_NE(lc.chunk.filled_sections, 0u);
}

// The biomes of a section on the wire: PalettedContainer over its blocks (Strategy.createForBiomes: 1 to 8 bits are a palette) -
// read here as the layout in world/chunk_codec.hpp says, not with anything of the encoder's.
TEST(ChunkBytes, BiomesOfASectionOnTheWire) {
    Section air;  // uniform air: 2 x i16 counts, u8 0, VarInt state
    ChunkArena arena;
    const auto biomes_of = [&](u32 biome, const BiomeSection* b) {
        std::vector<u8> buf(section_wire_size(air, biome, b) + 64);
        const u8* end = put_section(buf.data(), air, biome, b);
        EXPECT_EQ(static_cast<usize>(end - buf.data()), section_wire_size(air, biome, b));
        return std::vector<u8>(buf.data() + 6, buf.data() + (end - buf.data()));
    };
    // One biome: no bits, its id.
    EXPECT_EQ(biomes_of(41, nullptr), (std::vector<u8>{0, 41}));
    const BiomeSection none;
    EXPECT_EQ(biomes_of(41, &none), (std::vector<u8>{0, 41}));
    // Several: `bits` wide places in a palette of `kinds`, 64 / bits to a long, from its low bits up.
    std::mt19937 rng(23);
    for (const auto& [kinds, bits] :
         {std::pair<u32, u32>{2, 1}, {3, 2}, {5, 3}, {8, 3}, {9, 4}, {17, 5}, {33, 6}, {65, 7}, {200, 8}}) {
        std::vector<u16> ids(Section::kVolume);
        for (u32 i = 0; i < ids.size(); ++i) ids[i] = static_cast<u16>(10 + (i < kinds ? i : rng() % kinds) * 3);
        u16 one = 0;
        const BiomeSection b = pack_biomes(ids.data(), one, [&](usize n) { return arena.alloc(n); });
        const std::vector<u8> w = biomes_of(one, &b);
        proto::Reader r(w.data(), w.size());
        EXPECT_EQ(r.u8v(), bits) << kinds;
        ASSERT_EQ(r.varint(), kinds);
        std::vector<u32> palette;
        for (u32 i = 0; i < kinds; ++i) palette.push_back(r.varint());
        const u32 per = 64 / bits;
        std::vector<u64> longs((Section::kVolume + per - 1) / per);
        for (u64& l : longs) l = r.be64();
        EXPECT_TRUE(r.done()) << kinds;
        for (u32 i = 0; i < ids.size(); ++i) {
            const u64 at = (longs[i / per] >> (i % per * bits)) & ((1u << bits) - 1);
            ASSERT_LT(at, kinds);
            ASSERT_EQ(palette[at], ids[i]) << kinds << " biomes, block " << i;
        }
    }
    // More than a palette of eight bits holds: ids by themselves, as wide as the registry wants them (ceillog2 of its count).
    std::vector<u8> bytes(Section::kVolume * 2);
    for (u32 i = 0; i < Section::kVolume; ++i) store_le<u16>(&bytes[2 * i], static_cast<u16>(i * 7 % biome_count()));
    BiomeSection every;
    every.bits = BiomeSection::kDirectBits, every.data = bytes.data();
    const u32 bits = static_cast<u32>(std::bit_width(biome_count() - 1)), per = 64 / bits;
    const std::vector<u8> w = biomes_of(0, &every);
    proto::Reader r(w.data(), w.size());
    EXPECT_EQ(r.u8v(), bits);
    std::vector<u64> longs((Section::kVolume + per - 1) / per);
    for (u64& l : longs) l = r.be64();
    EXPECT_TRUE(r.done());
    for (u32 i = 0; i < Section::kVolume; ++i)
        ASSERT_EQ((longs[i / per] >> (i % per * bits)) & ((1u << bits) - 1), i * 7 % biome_count()) << i;
}

// A chunk as 26.3 kept it - version 5, the biomes of its cells of four blocks -, written out by hand: each block has the biome of
// the cell nearest to it, and beyond its edge a chunk of a generator that knows no climate goes on as it ends.
TEST(ChunkBytes, TheCellsOfAnOlderVersionBecomeBlocks) {
    std::vector<u8> old{5, 4};  // the version; terrain
    const auto u16_ = [&](u32 v) { old.push_back(static_cast<u8>(v)), old.push_back(static_cast<u8>(v >> 8)); };
    const auto u32_ = [&](u32 v) { u16_(v & 0xFFFF), u16_(v >> 16); };
    u32_(3), u32_(static_cast<u32>(-2));
    old.push_back(24), old.push_back(26);
    for (u32 si = 0; si < 24; ++si) {
        old.push_back(0), u16_(0);  // nothing but air
        if (si != 5) {
            u16_(si == 6 ? 9 : 4), old.push_back(0);  // one biome
            continue;
        }
        u16_(4), old.push_back(2), u16_(4), u16_(9);  // two: the western half of it 4, the eastern 9
        for (u32 cell = 0; cell < 64; ++cell) old.push_back(cell & 2 ? 1 : 0);
    }
    for (u32 li = 0; li < 26 * 2; ++li) old.push_back(0);  // no light
    for (u32 part = 0; part < 7; ++part) u32_(0);
    Hills gen;
    gen.seed_of_zoom = 0x123456789ABCDEFll;
    LoadedChunk lc;
    std::string err;
    ASSERT_TRUE(load_chunk(old, 3, -2, kOverworld, gen, lc, err)) << err;
    const Chunk& c = lc.chunk;
    const auto cell_at = [](i32 qx, i32 qy) -> u16 {  // (of the chunk's, by the quart coordinates within it)
        const i32 si = std::clamp(qy, 0, 95) / 4;
        return si == 6 ? 9 : si == 5 && std::clamp(qx, 0, 3) >= 2 ? 9 : 4;
    };
    u32 moved = 0;
    for (i32 y = 0; y < 24 * 16; ++y)
        for (i32 z = 0; z < 16; ++z)
            for (i32 x = 0; x < 16; ++x) {
                const worldgen::QuartCell q = worldgen::zoom_cell_of_chunk(gen.seed_of_zoom, 48 + x, y - 64, z - 32);
                const u16 want = cell_at(q.x - 12, q.y + 16);
                ASSERT_EQ(c.biome_at(static_cast<u32>(y) >> 4, static_cast<u32>((y & 15) << 8 | z << 4 | x)), want)
                    << x << ", " << y << ", " << z;
                moved += want != cell_at(x >> 2, y >> 2);
            }
    EXPECT_GT(moved, 100u);  // (the edges are no longer those of the cells)
    EXPECT_EQ(c.biomes[0].bits, 0);
    EXPECT_EQ(c.biomes[5].bits, 1);
    // An index past the palette, and a palette that is none.
    const auto refused = [&](usize at, u8 value) {
        std::vector<u8> bad = old;
        bad[at] = value;
        LoadedChunk d;
        return !load_chunk(bad, 3, -2, kOverworld, gen, d, err);
    };
    const usize fifth = 12 + 5 * 6;  // section 5: u8 bits, u16 state, u16 biome, u8 count, the palette, the cells
    ASSERT_EQ(old[fifth + 5], 2);
    EXPECT_FALSE(refused(fifth + 10, 1));
    EXPECT_TRUE(refused(fifth + 10, 2));
    EXPECT_TRUE(refused(fifth + 5, 1));
    EXPECT_TRUE(refused(fifth + 5, 65));
}

// ---------------------------------------------------------------------------- a dimension that keeps its chunks

namespace {

// Builds on a patch of Hills: light sources at chunk borders, blocks taken away, towers put up.
void edit(Dimension& dim) {
    std::mt19937 rng(21);
    for (int k = 0; k < 400; ++k) {
        const i32 x = static_cast<i32>(rng() % 80) - 40, z = static_cast<i32>(rng() % 80) - 40;
        const i32 y = -64 + static_cast<i32>(rng() % 60);
        const u32 what = rng() % 4;
        dim.set_block(x, y, z,
                      what == 0 ? kAir
                                : static_cast<BlockState>(what == 1   ? blk::kGlowstone
                                                          : what == 2 ? blk::kStone
                                                                      : blk::kTorch));
    }
    for (i32 y = -64; y < 20; ++y) dim.set_block(15, y, 3, static_cast<BlockState>(blk::kStone));  // a tower on a border
    dim.set_block(16, 19, 3, static_cast<BlockState>(blk::kGlowstone));
    dim.update_light();
    dim.end_tick();
}

std::map<std::pair<i32, i32>, std::vector<u8>> frames_of(Dimension& dim, i32 r) {
    std::map<std::pair<i32, i32>, std::vector<u8>> out;
    for (i32 x = -r; x <= r; ++x)
        for (i32 z = -r; z <= r; ++z) out[{x, z}] = frame_of(dim, x, z);
    return out;
}

void save_and_unload_all(Dimension& dim) {
    std::vector<Chunk*> all;
    dim.for_each([&](Chunk& c) { all.push_back(&c); });
    for (Chunk* c : all) dim.save(*c, {});
    for (Chunk* c : all) dim.unload(*c);
    dim.stopped().clear();
    EXPECT_EQ(dim.chunk_count(), 0u);
}

}  // namespace

TEST(Persistence, AWorldComesBackAsItWas) {
    TempDir dir;
    Hills gen;
    std::map<std::pair<i32, i32>, std::vector<u8>> before;
    {
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression, nullptr,
                      dir.path);
        frames_of(dim, 3);
        edit(dim);
        before = frames_of(dim, 3);
        save_and_unload_all(dim);
    }
    // Another dimension over the same directory: nothing is generated again, nothing lit again,
    // and every chunk a client would be sent is the same bytes - blocks, heightmaps, light.
    struct NoGenerator final : ChunkGenerator {
        void generate(Chunk& c, SectionAllocator&) override {
            ADD_FAILURE() << "chunk " << c.x << ", " << c.z << " was generated";
        }
        i32 sea_level() const override { return 0; }
        i32 spawn_height() const override { return 0; }
        bool is_flat() const override { return false; }
    } none;
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", none, proto::kNoCompression, nullptr, dir.path);
    // (In another order than they were first made in.)
    for (i32 x = 3; x >= -3; --x)
        for (i32 z = -3; z <= 3; ++z) dim.frame(x, z);
    const auto after = frames_of(dim, 3);
    u32 differ = 0;
    for (const auto& [at, frame] : before) differ += after.at(at) != frame;
    EXPECT_EQ(differ, 0u);
    dim.for_each([](Chunk& c) { EXPECT_FALSE(c.dirty) << c.x << ", " << c.z; });
}

TEST(Persistence, AChunkThatLeavesAndReturnsChangesNothingAroundIt) {
    TempDir dir;
    Hills gen;
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression, nullptr, dir.path);
    frames_of(dim, 3);
    edit(dim);
    const auto before = frames_of(dim, 3);
    std::mt19937 rng(5);
    for (int round = 0; round < 12; ++round) {
        // Some chunks leave - their neighbours stay, and lose the light sections they stored
        // only because of them - and are read back: from what waits to be written (the store is
        // not flushed in between), or, every third round, from the file.
        std::vector<Chunk*> leaving;
        for (int k = 0; k < 6; ++k) {
            Chunk* c = dim.find(static_cast<i32>(rng() % 9) - 4, static_cast<i32>(rng() % 9) - 4);
            if (c && std::find(leaving.begin(), leaving.end(), c) == leaving.end()) leaving.push_back(c);
        }
        for (Chunk* c : leaving) dim.save(*c, {});
        for (Chunk* c : leaving) dim.unload(*c);
        for (Chunk* c : dim.stopped()) EXPECT_FALSE(c->ticking);
        dim.stopped().clear();
        dim.update_light();
        dim.end_tick();
        if (round % 3 == 2) dim.store().finish();
        const auto after = frames_of(dim, 3);
        u32 differ = 0;
        for (const auto& [at, frame] : before) differ += after.at(at) != frame;
        ASSERT_EQ(differ, 0u) << "round " << round;
    }
}

TEST(Persistence, RequestedChunksAreLitAndTickAsTheirNeighboursArrive) {
    for (const u32 threads : {0u, 2u}) {
        TempDir dir;
        Hills gen;
        base::Workers workers(threads);
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, &workers, dir.path, false);
        for (i32 x = -4; x <= 4; ++x)
            for (i32 z = -4; z <= 4; ++z) dim.request(x, z);
        EXPECT_EQ(dim.loading_count() + dim.chunk_count(), 81u);
        std::vector<Chunk*> ready;
        for (u64 tick = 0; dim.chunk_count() < 81 && tick < 100000; ++tick) {
            dim.pump(tick);
            ready.insert(ready.end(), dim.ready().begin(), dim.ready().end());
            dim.ready().clear();
            wait_for(workers);
        }
        ASSERT_EQ(dim.chunk_count(), 81u);
        EXPECT_EQ(dim.loading_count(), 0u);
        // A square of radius 4 is loaded: radius 3 is lit, radius 2 ticks - and says so once.
        EXPECT_EQ(ready.size(), 25u);
        for (i32 x = -4; x <= 4; ++x) {
            for (i32 z = -4; z <= 4; ++z) {
                const Chunk* c = dim.find(x, z);
                const i32 d = std::max(std::abs(x), std::abs(z));
                EXPECT_EQ(c->status == ChunkStatus::Lit, d <= 3) << x << ", " << z;
                EXPECT_EQ(c->ticking, d <= 2) << x << ", " << z;
            }
        }
        // A frame is not there until a worker has made it; then it is what the same chunk gives
        // when it is asked for at once.
        Chunk& c = *dim.find(1, -1);
        EXPECT_TRUE(dim.frame_if_ready(c).empty());
        for (u64 tick = 0; dim.frame_if_ready(c).empty() && tick < 100000; ++tick) {
            dim.pump(1000 + tick);
            wait_for(workers);
        }
        const std::span<const u8> made = dim.frame_if_ready(c);
        ASSERT_FALSE(made.empty());
        const std::vector<u8> by_worker(made.begin(), made.end());
        Dimension at_once(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
        EXPECT_EQ(frame_of(at_once, 1, -1), by_worker);
        dim.set_block(20, -30, -10, static_cast<BlockState>(blk::kGlass));
        EXPECT_TRUE(dim.frame_if_ready(c).empty());  // it changed: the frame is stale, another is on its way
        dim.update_light();
        dim.end_tick();
    }
}

namespace {
// The chunks of a square of radius 2, there with the last of these ticks: the one in the middle ticks.
Chunk& middle_chunk(Dimension& dim, base::Workers& workers) {
    for (i32 x = -2; x <= 2; ++x)
        for (i32 z = -2; z <= 2; ++z) dim.request(x, z);
    for (u64 tick = 0; dim.chunk_count() < 25 && tick < 100000; ++tick) {
        dim.pump(tick);
        dim.ready().clear();
        wait_for(workers);
    }
    Chunk* c = dim.find(0, 0);
    EXPECT_TRUE(c && c->ticking);
    return *c;
}
}  // namespace

// A chunk in which something changes with every tick - a redstone clock, somebody who builds: what a worker made of the
// last tick's is stale by the end of this one, however fast it was. Who comes there is sent it all the same.
TEST(Persistence, AChunkThatChangesWithEveryTickIsSentAllTheSame) {
    for (const u32 threads : {0u, 2u}) {
        TempDir dir;
        Hills gen;
        base::Workers workers(threads);
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, &workers, dir.path, false);
        Chunk& c = middle_chunk(dim, workers);
        u64 tick = 1000;
        const auto ask = [&](bool due) {  // a tick of the game's: what the workers have done, a change, who waits for the chunk
            dim.pump(++tick);
            EXPECT_TRUE(dim.set_block(3, 60, 3, static_cast<BlockState>(tick % 2 ? blk::kGlass : blk::kStone)));
            dim.update_light();
            const std::span<const u8> f = dim.frame_if_ready(c, due);
            const std::vector<u8> got(f.begin(), f.end());
            dim.end_tick();
            return got;
        };
        // It is not made on this thread for one whose turn to have it has not come.
        for (int i = 0; i < 10; ++i) EXPECT_TRUE(ask(false).empty());
        for (int round = 0; round < 3; ++round) {
            std::vector<u8> got;
            u32 asked = 0;
            while (got.empty() && asked < 50) got = ask(true), ++asked;
            EXPECT_LE(asked, Dimension::kFrameTries + 1);
            EXPECT_EQ(block_in(got, 256, 3, 60, 3), tick % 2 ? blk::kGlass : blk::kStone);  // and as it is now
            EXPECT_FALSE(c.frame_cut.any());
        }
        // With nearly three megabytes of tags beside the clock there is no time to find out that a frame would hold them all:
        // some are left out, and the chunk says so - until it rests, and a worker has the time.
        add_tagged(dim, 0, 300, 9000);
        std::vector<u8> got;
        for (u32 asked = 0; got.empty() && asked < 50; ++asked) got = ask(true);
        ASSERT_FALSE(got.empty());
        EXPECT_EQ(block_in(got, 256, 3, 60, 3), tick % 2 ? blk::kGlass : blk::kStone);
        EXPECT_TRUE(c.frame_cut.any());
        ask(false);
        for (got.clear(); got.empty() && tick < 1000000;) {
            dim.pump(++tick);
            const std::span<const u8> f = dim.frame_if_ready(c);
            got.assign(f.begin(), f.end());
            wait_for(workers);
        }
        EXPECT_FALSE(c.frame_cut.any());
        while (dim.pump(++tick), c.frame_job != 0) wait_for(workers);  // (what is still with a worker comes back)
    }
}

// Tags of more than a frame holds: a worker comes to the same frame as the tick's own thread does.
TEST(Persistence, AWorkerFramesWhatIsTooLongAsTheTickDoes) {
    for (const bool noise : {false, true}) {
        TempDir dir;
        Hills gen;
        base::Workers workers(2);
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, &workers, dir.path, false);
        Dimension at_once(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
        Chunk& c = middle_chunk(dim, workers);
        at_once.frame(0, 0);
        std::mt19937 one(9), other(9);
        add_tagged(dim, 0, 300, 9000, noise ? &one : nullptr);
        add_tagged(at_once, 0, 300, 9000, noise ? &other : nullptr);
        std::vector<u8> by_worker;
        for (u64 tick = 1000; by_worker.empty() && tick < 1000000; ++tick) {
            const std::span<const u8> f = dim.frame_if_ready(c);
            by_worker.assign(f.begin(), f.end());
            dim.pump(tick);
            wait_for(workers);
        }
        ASSERT_FALSE(by_worker.empty());
        EXPECT_TRUE(frame_of(at_once, 0, 0) == by_worker);
        EXPECT_EQ(by_worker.size() > 2000000u, noise);
        for (const TagCut& cut : {c.frame_cut, at_once.find(0, 0)->frame_cut}) EXPECT_EQ(cut.any(), noise);
    }
}

namespace {

// A generator that makes its chunks in stages (world/gen_pipeline.hpp): ground whose height is a
// number made of the chunk's place, and "features" that reach into the chunks around - a chunk
// that is decorated looks at the glass in the nine chunks around it and puts a block of glass
// into each of the nine, where what it saw says. A chunk decorated out of its turn has its glass
// elsewhere.
struct Stages final : ChunkGenerator {
    bool staged() const override { return true; }
    void make_base(i32 cx, i32 cz, const GenAround&, GenChunk& out) override {
        out.x = cx;
        out.z = cz;
        out.sections_count = static_cast<u8>(kOverworld.sections);
        out.version = 0;
        out.decorated = false;
        std::vector<BlockState> states(Section::kVolume, kAir);
        const u32 top = 2 + Hills::hash(cx, cz) % 5;
        for (u32 i = 0; i < top << 8; ++i) states[i] = static_cast<BlockState>(blk::kStone);
        out.sections[0].assign(out.alloc, states.data());
        out.one_biome(0);
        for (auto& map : out.height) std::fill(std::begin(map), std::end(map), i16{0});
        made.fetch_add(1);
    }
    void decorate(GenChunk* const* area, i32, i32, u32 pass, const GenAround&) override {
        for (i32 i = 0; i < 4; ++i) {
            const i32 cx = 1 + (i & 1), cz = 1 + (i >> 1);
            const GenChunk& centre = *area[cx + cz * 4];
            u32 seen = 0;
            for (i32 k = 0; k < 9; ++k) {
                const Section& s = area[(cx + k % 3 - 1) + (cz + k / 3 - 1) * 4]->sections[1];
                for (u32 b = 0; b < Section::kVolume; ++b)
                    if (s.get(b) == blk::kGlass) seen = seen * 31 + b + 1 + 7 * static_cast<u32>(k);
            }
            for (i32 k = 0; k < 9; ++k) {
                GenChunk& c = *area[(cx + k % 3 - 1) + (cz + k / 3 - 1) * 4];
                const u32 place = Hills::hash(static_cast<i32>(seen) + k, centre.x * 131 + centre.z) % Section::kVolume;
                c.sections[1].set(c.alloc, place, static_cast<BlockState>(blk::kGlass));
            }
        }
        for (i32 i = 0; i < 16; ++i) area[i]->version = static_cast<u8>(pass);
    }
    i32 sea_level() const override { return 0; }
    i32 spawn_height() const override { return 0; }
    bool is_flat() const override { return false; }

    std::atomic<u32> made{0};
};

using Place = std::pair<i32, i32>;

std::vector<BlockState> blocks_of(const SectionRow& sections) {
    std::vector<BlockState> out;
    for (u32 si = 0; si < 2; ++si)
        for (u32 b = 0; b < Section::kVolume; ++b) out.push_back(sections[si].get(b));
    return out;
}

// The chunks of `Stages` from -r to r the long way: a square of ground, then every area of each
// pass in turn that lies in it with all its chunks through the pass before.
std::map<Place, std::vector<BlockState>> stages_the_long_way(i32 r) {
    constexpr i32 kMargin = 12;
    Stages gen;
    std::map<Place, std::unique_ptr<GenChunk>> chunks;
    for (i32 z = -r - kMargin; z <= r + kMargin; ++z)
        for (i32 x = -r - kMargin; x <= r + kMargin; ++x) {
            auto& c = chunks[{x, z}];
            c = std::make_unique<GenChunk>();
            gen.make_base(x, z, GenAround{}, *c);
        }
    for (u32 pass = 1; pass <= GenPipeline::kPasses; ++pass)
        for (i32 b = GenPipeline::area_b(pass, -r - kMargin) - 1; b <= GenPipeline::area_b(pass, r + kMargin) + 1; ++b)
            for (i32 a = GenPipeline::area_a(pass, -r - kMargin) - 1; a <= GenPipeline::area_a(pass, r + kMargin) + 1; ++a) {
                GenChunk* area[16];
                bool whole = true;
                for (i32 i = 0; i < 16 && whole; ++i) {
                    const auto it =
                        chunks.find({GenPipeline::area_x0(pass, a) + (i & 3), GenPipeline::area_z0(pass, b) + (i >> 2)});
                    whole = it != chunks.end() && it->second->version == pass - 1;
                    if (whole) area[i] = it->second.get();
                }
                if (whole) gen.decorate(area, GenPipeline::area_x0(pass, a), GenPipeline::area_z0(pass, b), pass, GenAround{});
            }
    std::map<Place, std::vector<BlockState>> out;
    for (i32 z = -r; z <= r; ++z)
        for (i32 x = -r; x <= r; ++x) {
            const GenChunk& c = *chunks.at({x, z});
            EXPECT_EQ(c.version, GenPipeline::kPasses);
            out[{x, z}] = blocks_of(c.sections);
        }
    return out;
}

}  // namespace

// A chunk of which only tags were kept (an import that had entities for it and no blocks), read
// where the generator makes chunks in stages: what a worker has of it at first is everything but
// the blocks, and says so; when they come it is the generator's chunk with what was kept.
TEST(ChunkBytes, WhatWasKeptWaitsForBlocksMadeInStages) {
    Stages gen;
    Chunk only_tags;
    only_tags.x = 3;
    only_tags.z = -2;
    only_tags.sections_count = static_cast<u8>(kOverworld.sections);
    only_tags.light_count = static_cast<u8>(kOverworld.sections + 2);
    u8 tags[] = {10, 0, 0, 1, 0, 1, 'a', 7, 0};
    only_tags.keep = {sizeof tags, tags};
    base::ByteBuf blob;
    encode_kept(only_tags, blob);
    LoadedChunk lc;
    std::string err;
    ASSERT_TRUE(load_chunk({blob.data, blob.len}, 3, -2, kOverworld, gen, lc, err)) << err;
    EXPECT_TRUE(lc.unmade);
    EXPECT_FALSE(lc.fresh);
    EXPECT_EQ(gen.made.load(), 0u);
    ASSERT_EQ(lc.chunk.keep.len, sizeof tags);
    GenChunk blocks;
    gen.make_base(3, -2, GenAround{}, blocks);
    const std::vector<BlockState> want = blocks_of(blocks.sections);
    made_chunk(blocks, kOverworld, lc);
    EXPECT_FALSE(lc.unmade);
    EXPECT_TRUE(lc.chunk.dirty);
    EXPECT_EQ(blocks_of(lc.chunk.sections), want);
    ASSERT_EQ(lc.chunk.keep.len, sizeof tags);
    EXPECT_EQ(std::memcmp(lc.chunk.keep.bytes, tags, sizeof tags), 0);
    // Bytes that are no chunk are an error the first time already, with a generator of any kind.
    blob.data[blob.len - 1] ^= 0x40;
    LoadedChunk broken;
    EXPECT_FALSE(load_chunk({blob.data, blob.len - 3}, 3, -2, kOverworld, gen, broken, err));
}

namespace {

// An entity's tag among what a chunk holds: its length, then the bytes.
void put_entity(std::vector<u8>& out, std::span<const u8> tag) {
    for (u32 i = 0; i < 4; ++i) out.push_back(static_cast<u8>(tag.size() >> (8 * i)));
    out.insert(out.end(), tag.begin(), tag.end());
}

}  // namespace

// The entities generation put into a chunk wait in a part of their own until it ticks (Chunk::made_entities). A chunk of
// the version before had them among an import's, in what is kept unread: they are told from those by the UUID that every
// saved entity has, and put where they are made from - the import's, and its other entries, stay as they were.
TEST(ChunkBytes, EntitiesThatAreToBeMadeAreToldFromAnImports) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    LoadedChunk made;
    std::string err;
    ASSERT_TRUE(load_chunk({}, 2, 3, kOverworld, gen, made, err)) << err;
    // {id: "w"}; {UUID: [I; 1, 2, 3, 4]}; {id: "c"}: the second was saved by a vanilla server.
    const u8 witch[] = {10, 8, 0, 2, 'i', 'd', 0, 1, 'w', 0};
    const u8 saved[] = {10, 11, 0, 4, 'U', 'U', 'I', 'D', 0, 0, 0, 4, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0};
    const u8 cat[] = {10, 8, 0, 2, 'i', 'd', 0, 1, 'c', 0};
    std::vector<u8> two;
    put_entity(two, witch);
    put_entity(two, cat);
    made.chunk.made_entities = {static_cast<u32>(two.size()), two.data()};
    base::ByteBuf now;
    encode_chunk(made.chunk, {}, now);
    LoadedChunk back;
    ASSERT_TRUE(load_chunk({now.data, now.len}, 2, 3, kOverworld, gen, back, err)) << err;
    ASSERT_EQ(back.chunk.made_entities.len, two.size());
    EXPECT_EQ(0, std::memcmp(back.chunk.made_entities.bytes, two.data(), two.size()));
    EXPECT_EQ(back.chunk.keep.len, 0u);
    // One that says it is longer than what is left of the part is none.
    two[two.size() - sizeof cat - 4] = 200;
    base::ByteBuf broken;
    encode_chunk(made.chunk, {}, broken);
    LoadedChunk refused;
    EXPECT_FALSE(load_chunk({broken.data, broken.len}, 2, 3, kOverworld, gen, refused, err));
    made.chunk.made_entities = {};

    // As version 4 had it - whose bytes end where the seventh part begins -: 1, two bytes of other entries, and `entities`.
    const auto version_4 = [&](std::span<const std::span<const u8>> entities, u8 kept_version, LoadedChunk& out) {
        std::vector<u8> kept{kept_version, 2, 0, 0, 0, 10, 0, static_cast<u8>(entities.size()), 0, 0, 0};
        for (const std::span<const u8> e : entities) put_entity(kept, e);
        made.chunk.keep = {static_cast<u32>(kept.size()), kept.data()};
        base::ByteBuf bytes;
        encode_chunk(made.chunk, {}, bytes);
        made.chunk.keep = {};
        const std::vector<u8> old = older_bytes::chunk_of_version(4, {bytes.data, bytes.len - 4});
        ASSERT_TRUE(load_chunk(old, 2, 3, kOverworld, gen, out, err)) << err;
    };
    // (2: looked through for what an import has that is made here, below.)
    const auto kept_is = [](const LoadedChunk& c, std::span<const std::span<const u8>> entities, u8 kept_version = 2) {
        std::vector<u8> want{kept_version, 2, 0, 0, 0, 10, 0, static_cast<u8>(entities.size()), 0, 0, 0};
        for (const std::span<const u8> e : entities) put_entity(want, e);
        return std::vector<u8>(c.chunk.keep.bytes, c.chunk.keep.bytes + c.chunk.keep.len) == want;
    };
    const std::span<const u8> all[] = {witch, saved, cat}, imports[] = {saved, saved};
    LoadedChunk mixed;
    version_4(all, 1, mixed);
    std::vector<u8> want;
    put_entity(want, witch);
    put_entity(want, cat);
    EXPECT_EQ(std::vector<u8>(mixed.chunk.made_entities.bytes, mixed.chunk.made_entities.bytes + mixed.chunk.made_entities.len),
              want);
    EXPECT_TRUE(kept_is(mixed, {all + 1, 1}));
    // (Nothing of it is made yet: on disk it is what it was. That its cells are to be written as blocks is the store's to say.)
    EXPECT_FALSE(mixed.chunk.dirty);
    // An import's alone are not touched; nor is what is kept by a version nobody knows.
    LoadedChunk imported, unknown;
    version_4(imports, 1, imported);
    EXPECT_EQ(imported.chunk.made_entities.len, 0u);
    EXPECT_TRUE(kept_is(imported, imports));
    version_4(all, 9, unknown);
    EXPECT_EQ(unknown.chunk.made_entities.len, 0u);
    EXPECT_TRUE(kept_is(unknown, all, 9));
}

// Of an import's entities those that stand where they were put and are made here - a frame, a painting, an armor stand - go to
// where they are made from as the chunk is read, behind who waits there already; once: what is left is marked, and is not
// looked through again. The chunk's other entries stay whatever becomes of the entities. And there stays, byte for byte, what
// would lose something by being made: a stand that somebody rides, a frame whose map has a number that is another's here.
TEST(ChunkBytes, FramesAndArmorStandsOfAnImportAreToBeMade) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    LoadedChunk made;
    std::string err;
    ASSERT_TRUE(load_chunk({}, 2, 3, kOverworld, gen, made, err)) << err;
    const auto named = [](std::string_view id, const std::vector<u8>& more = {}) {  // {id: "...", ...}
        std::vector<u8> tag{10, 8, 0, 2, 'i', 'd', 0, static_cast<u8>(id.size())};
        tag.insert(tag.end(), id.begin(), id.end());
        tag.insert(tag.end(), more.begin(), more.end());
        tag.push_back(0);
        return tag;
    };
    const auto entry = [](u8 type, std::string_view name, std::vector<u8> payload) {  // of a compound
        std::vector<u8> e{type, 0, static_cast<u8>(name.size())};
        e.insert(e.end(), name.begin(), name.end());
        e.insert(e.end(), payload.begin(), payload.end());
        return e;
    };
    // Item: {components: {<name>: 3}}
    const auto holding = [&](std::string_view component) {
        std::vector<u8> components = entry(3, component, {0, 0, 0, 3});
        components.push_back(0);
        std::vector<u8> item = entry(10, "components", components);
        item.push_back(0);
        return entry(10, "Item", item);
    };
    const std::vector<u8> frame = named("minecraft:item_frame"), cow = named("minecraft:cow"),
                          stand = named("minecraft:armor_stand"), painting = named("minecraft:painting"),
                          nobody = named("minecraft:nobody"), witch = named("minecraft:witch");
    const auto read = [&](std::vector<u8> kept, std::vector<u8> waits, LoadedChunk& out) {
        made.chunk.keep = {static_cast<u32>(kept.size()), kept.data()};
        made.chunk.made_entities = {static_cast<u32>(waits.size()), waits.data()};
        base::ByteBuf bytes;
        encode_chunk(made.chunk, {}, bytes);
        made.chunk.keep = made.chunk.made_entities = {};
        ASSERT_TRUE(load_chunk({bytes.data, bytes.len}, 2, 3, kOverworld, gen, out, err)) << err;
    };
    const auto keeps = [](u8 version, std::initializer_list<std::span<const u8>> entities) {
        std::vector<u8> kept{version, 2, 0, 0, 0, 10, 0, static_cast<u8>(entities.size()), 0, 0, 0};
        for (const std::span<const u8> e : entities) put_entity(kept, e);
        return kept;
    };
    const auto bytes_of = [](const KeptData& k) { return std::vector<u8>(k.bytes, k.bytes + k.len); };
    std::vector<u8> waits, all;
    put_entity(waits, witch);
    for (const std::vector<u8>* e : {&witch, &frame, &stand, &painting}) put_entity(all, *e);

    LoadedChunk first;
    read(keeps(1, {frame, cow, stand, nobody, painting}), waits, first);
    EXPECT_EQ(bytes_of(first.chunk.made_entities), all);
    EXPECT_EQ(bytes_of(first.chunk.keep), keeps(2, {cow, nobody}));
    // ...but not a stand that a cow rides (Passengers: [{id: "minecraft:cow"}]), nor a frame with a map in it, however that is
    // written; a frame that holds what is no map is made, whatever else its stack says.
    std::vector<u8> riders{10, 0, 0, 0, 1};
    riders.insert(riders.end(), cow.begin() + 1, cow.end());
    const std::vector<u8> ridden = named("minecraft:armor_stand", entry(9, "Passengers", riders)),
                          mapped = named("minecraft:item_frame", holding("minecraft:map_id")),
                          bright = named("minecraft:glow_item_frame", holding("map_id")),
                          damaged = named("minecraft:item_frame", holding("minecraft:damage"));
    std::vector<u8> some;
    for (const std::vector<u8>* e : {&damaged, &stand}) put_entity(some, *e);
    LoadedChunk left;
    read(keeps(1, {ridden, mapped, damaged, bright, stand}), {}, left);
    EXPECT_EQ(bytes_of(left.chunk.made_entities), some);
    EXPECT_EQ(bytes_of(left.chunk.keep), keeps(2, {ridden, mapped, bright}));
    // ...of a chunk that was looked through nothing is taken, whoever is there
    LoadedChunk again;
    read(keeps(2, {frame, cow}), waits, again);
    EXPECT_EQ(bytes_of(again.chunk.made_entities), waits);
    EXPECT_EQ(bytes_of(again.chunk.keep), keeps(2, {frame, cow}));
    // ...and where every entity is made the other entries are still kept, and nothing where there are none.
    LoadedChunk only, bare;
    read(keeps(1, {frame}), {}, only);
    EXPECT_EQ(bytes_of(only.chunk.keep), keeps(2, {}));
    std::vector<u8> alone{1, 0, 0, 0, 0, 1, 0, 0, 0};
    put_entity(alone, frame);
    read(alone, {}, bare);
    EXPECT_EQ(bare.chunk.keep.len, 0u);
    EXPECT_EQ(bare.chunk.made_entities.len, 4 + frame.size());
    // What ends too early is left as it is.
    std::vector<u8> broken = keeps(1, {frame});
    broken.pop_back();
    LoadedChunk short_one;
    read(broken, {}, short_one);
    EXPECT_EQ(bytes_of(short_one.chunk.keep), broken);
    EXPECT_EQ(short_one.chunk.made_entities.len, 0u);
}

// ...and what such an old chunk had them as is what its pieces and templates wrote: the generator, which knows by now what
// becomes of a mob as it spawns, is asked for them (ChunkGenerator::finalize_entities) - of the chunk they are in, with its
// blocks and the boxes of its structures, which it has just been asked for: a cat of a hut is one by where that is. For those
// that are to be made and not the import's, and never for a chunk of this version, whose generator did it as it made them.
TEST(ChunkBytes, AnOldChunksEntitiesAreTheGeneratorsToFinalize) {
    struct Dressing final : ChunkGenerator {
        void generate(Chunk& c, SectionAllocator& a) override { hills.generate(c, a); }
        bool find_structure_boxes(const Chunk&, std::vector<StructureBox>& out) override {
            out = {hut};
            return true;
        }
        void finalize_entities(const Chunk& c, std::span<const u8> records, base::ByteBuf& out) override {
            ++asked, x = c.x, z = c.z;
            EXPECT_NE(c.sections[0].get(0, 0, 0), kAir);
            boxes.assign(boxes_of(c).begin(), boxes_of(c).end());
            got.assign(records.begin(), records.end());
            out.append(dressed.data(), dressed.size());
        }
        i32 sea_level() const override { return 0; }
        i32 spawn_height() const override { return 0; }
        bool is_flat() const override { return false; }
        Hills hills;
        const StructureBox hut{46, 0, 2 | 8 << 4, 0 | 8 << 4, 64, 70};
        u32 asked = 0;
        i32 x = 0, z = 0;
        std::vector<u8> got, dressed;
        std::vector<StructureBox> boxes;
    } gen;
    const u8 brute[] = {10, 8, 0, 2, 'i', 'd', 0, 1, 'b', 0}, armed[] = {10, 8, 0, 2, 'i', 'd', 0, 1, 'b', 1, 0, 1, 'a', 1, 0};
    const u8 saved[] = {10, 11, 0, 4, 'U', 'U', 'I', 'D', 0, 0, 0, 4, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0};
    put_entity(gen.dressed, armed);
    LoadedChunk made, back, again;
    std::string err;
    ASSERT_TRUE(load_chunk({}, -2, 5, kOverworld, gen, made, err)) << err;
    // As version 4 had it: 1, no other entries, then the two; its bytes end where the seventh part begins.
    std::vector<u8> kept{1, 0, 0, 0, 0, 2, 0, 0, 0}, records;
    put_entity(kept, saved);
    put_entity(kept, brute);
    put_entity(records, brute);
    made.chunk.keep = {static_cast<u32>(kept.size()), kept.data()};
    base::ByteBuf bytes;
    encode_chunk(made.chunk, {}, bytes);
    made.chunk.keep = {};
    const std::vector<u8> old = older_bytes::chunk_of_version(4, {bytes.data, bytes.len - 4});
    ASSERT_TRUE(load_chunk(old, -2, 5, kOverworld, gen, back, err)) << err;
    EXPECT_EQ(gen.asked, 1u);
    EXPECT_EQ(gen.x, -2);
    EXPECT_EQ(gen.z, 5);
    EXPECT_EQ(gen.boxes, std::vector<StructureBox>{gen.hut});
    EXPECT_EQ(gen.got, records);
    const auto made_of = [](const Chunk& c) {
        return std::vector<u8>(c.made_entities.bytes, c.made_entities.bytes + c.made_entities.len);
    };
    EXPECT_EQ(made_of(back.chunk), gen.dressed);
    // Written as it is now and read again, it is as it was, and nobody is asked.
    base::ByteBuf now;
    encode_chunk(back.chunk, {}, now);
    ASSERT_TRUE(load_chunk({now.data, now.len}, -2, 5, kOverworld, gen, again, err)) << err;
    EXPECT_EQ(gen.asked, 1u);
    EXPECT_EQ(made_of(again.chunk), gen.dressed);
}

// The boxes of the structures that say themselves what spawns in them are the chunk's for good: they are in its bytes, with a
// flag that says they are known - which a chunk that has none may be as well. One whose bytes do not say so is its generator's
// to answer for: what that finds is written, and it is not asked again; where it finds nothing, that is no reason to write the
// chunk. And bytes that are no boxes make no chunk.
TEST(ChunkBytes, StructuresBoxesAreKeptAndAskedForOnce) {
    struct Remembers final : ChunkGenerator {
        void generate(Chunk& c, SectionAllocator& a) override { hills.generate(c, a); }
        bool find_structure_boxes(const Chunk& c, std::vector<StructureBox>& out) override {
            ++asked;
            EXPECT_NE(c.sections[0].get(0, 0, 0), kAir);  // (its blocks are there)
            had.assign(boxes_of(c).begin(), boxes_of(c).end());
            out = found;
            return knows;
        }
        i32 sea_level() const override { return 0; }
        i32 spawn_height() const override { return 0; }
        bool is_flat() const override { return false; }
        Hills hills;
        bool knows = false;
        u32 asked = 0;
        std::vector<StructureBox> found, had;
    } gen;
    std::string err;
    LoadedChunk made, unknown, answered, kept;
    ASSERT_TRUE(load_chunk({}, 4, 4, kOverworld, gen, made, err)) << err;
    EXPECT_EQ(gen.asked, 0u);  // (a chunk that is made now is made with them, or by who has none)
    EXPECT_FALSE(made.chunk.boxes_known);
    const auto bytes_of_chunk = [](const Chunk& c) {
        base::ByteBuf out;
        encode_chunk(c, {}, out);
        return std::vector<u8>(out.data, out.data + out.len);
    };
    const auto held = [](const Chunk& c) {
        const std::span<const StructureBox> b = boxes_of(c);
        return std::vector<StructureBox>(b.begin(), b.end());
    };
    // Nobody knows: nobody is told so, and the chunk is as it was saved.
    const std::vector<u8> plain = bytes_of_chunk(made.chunk);
    ASSERT_TRUE(load_chunk(plain, 4, 4, kOverworld, gen, unknown, err)) << err;
    EXPECT_EQ(gen.asked, 1u);
    EXPECT_FALSE(unknown.chunk.boxes_known);
    EXPECT_FALSE(unknown.chunk.dirty);
    // The generator knows: the chunk has them, and is to be written.
    gen.knows = true;
    gen.found = {{18, 1, 0 | 15 << 4, 3 | 9 << 4, -64, -13}, {46, 0, 2 | 2 << 4, 0 | 15 << 4, -40, -31}};
    ASSERT_TRUE(load_chunk(plain, 4, 4, kOverworld, gen, answered, err)) << err;
    EXPECT_EQ(gen.asked, 2u);
    EXPECT_TRUE(answered.chunk.boxes_known);
    EXPECT_TRUE(answered.chunk.dirty);
    EXPECT_EQ(held(answered.chunk), gen.found);
    // ...with them. It is not asked again.
    const std::vector<u8> with = bytes_of_chunk(answered.chunk);
    EXPECT_EQ(with.size(), plain.size() + 4 + 2 * 8);
    ASSERT_TRUE(load_chunk(with, 4, 4, kOverworld, gen, kept, err)) << err;
    EXPECT_EQ(gen.asked, 2u);
    EXPECT_FALSE(kept.chunk.dirty);
    EXPECT_EQ(held(kept.chunk), gen.found);
    // That there are none is known too. Its file goes on saying nothing of it, and it is asked about with the next reading - but
    // where the chunk is written for another reason, that is in it.
    LoadedChunk none, none_again, none_kept;
    gen.found = {};
    ASSERT_TRUE(load_chunk(plain, 4, 4, kOverworld, gen, none, err)) << err;
    EXPECT_TRUE(none.chunk.boxes_known && none.chunk.structure_boxes.len == 0);
    EXPECT_FALSE(none.chunk.dirty);
    ASSERT_TRUE(load_chunk(plain, 4, 4, kOverworld, gen, none_again, err)) << err;
    EXPECT_EQ(gen.asked, 4u);
    ASSERT_TRUE(load_chunk(bytes_of_chunk(none.chunk), 4, 4, kOverworld, gen, none_kept, err)) << err;
    EXPECT_EQ(gen.asked, 4u);
    EXPECT_TRUE(none_kept.chunk.boxes_known);
    // Half a box, a box that ends before it begins.
    const auto refused = [&](usize from_the_end, u8 value) {
        std::vector<u8> bad = with;
        bad[bad.size() - from_the_end] = value;
        LoadedChunk lc;
        return !load_chunk(bad, 4, 4, kOverworld, gen, lc, err);
    };
    EXPECT_TRUE(refused(20, 15));   // the part's length: 15 of 16 bytes
    EXPECT_TRUE(refused(6, 0x23));  // x: 3 to 2
    EXPECT_TRUE(refused(1, 0x80));  // y1, its high byte
    EXPECT_FALSE(refused(8, 51));
    // A structure that no pack brings any more, or of a number that was never given - whichever of its two bytes says so -: its
    // box is left out, and nothing else is.
    for (const auto& [from_the_end, value] : {std::pair<usize, u8>{8, 52}, {7, 1 << 1}}) {
        std::vector<u8> gone = with;
        gone[gone.size() - from_the_end] = value;
        LoadedChunk lc;
        ASSERT_TRUE(load_chunk(gone, 4, 4, kOverworld, gen, lc, err)) << err;
        EXPECT_TRUE(lc.chunk.boxes_known && lc.chunk.dirty);
        ASSERT_EQ(held(lc.chunk).size(), 1u);
        EXPECT_EQ(held(lc.chunk)[0], held(answered.chunk)[0]);
    }
    // A file from before the pieces of more structures were kept says that its boxes are known (16) and not that they are all of
    // them (64): its generator is asked once more - what it is asked of has its boxes -, and one that does not know leaves them.
    std::vector<u8> older = with;
    ASSERT_EQ(older[1] & (16 | 64), 16 | 64);
    older[1] &= static_cast<u8>(~64);
    const std::vector<StructureBox> first = held(kept.chunk);
    LoadedChunk as_it_was, more, more_kept;
    gen.knows = false, gen.asked = 0, gen.had.clear();
    ASSERT_TRUE(load_chunk(older, 4, 4, kOverworld, gen, as_it_was, err)) << err;
    EXPECT_EQ(gen.asked, 1u);
    EXPECT_EQ(gen.had, first);
    EXPECT_TRUE(as_it_was.chunk.boxes_known);
    EXPECT_FALSE(as_it_was.chunk.dirty);
    EXPECT_EQ(held(as_it_was.chunk), first);
    gen.knows = true;
    gen.found = {first[0], {43, 0, 0 | 4 << 4, 7 | 9 << 4, -20, -16}, first[1]};
    ASSERT_TRUE(load_chunk(older, 4, 4, kOverworld, gen, more, err)) << err;
    EXPECT_EQ(gen.asked, 2u);
    EXPECT_TRUE(more.chunk.dirty);
    EXPECT_EQ(held(more.chunk), gen.found);
    ASSERT_TRUE(load_chunk(bytes_of_chunk(more.chunk), 4, 4, kOverworld, gen, more_kept, err)) << err;
    EXPECT_EQ(gen.asked, 2u);
    EXPECT_FALSE(more_kept.chunk.dirty);
    EXPECT_EQ(held(more_kept.chunk), gen.found);
    // ...and one that finds no more than the chunk has leaves it as it is, on the disk as well.
    LoadedChunk no_more;
    gen.found = first;
    ASSERT_TRUE(load_chunk(older, 4, 4, kOverworld, gen, no_more, err)) << err;
    EXPECT_EQ(gen.asked, 3u);
    EXPECT_FALSE(no_more.chunk.dirty);
    EXPECT_EQ(held(no_more.chunk), first);
}

// The game is told of a chunk with somebody to be made as the chunk begins to tick (Dimension::to_spawn), and says of whom it
// could make nothing (spawned): they stay in the chunk, on disk too, and it is told of them again when the chunk next begins to
// tick - not whenever somebody comes by.
TEST(Persistence, WhoAChunkCameWithIsAskedForAsItBeginsToTick) {
    struct Peopled final : ChunkGenerator {
        void generate(Chunk& c, SectionAllocator& a) override {
            hills.generate(c, a);
            if (c.x == 0 && c.z == 0) c.made_entities = {static_cast<u32>(people.size()), people.data()};
        }
        i32 sea_level() const override { return 0; }
        i32 spawn_height() const override { return 0; }
        bool is_flat() const override { return false; }
        Hills hills;
        std::vector<u8> people;
    } gen;
    const u8 witch[] = {10, 8, 0, 2, 'i', 'd', 0, 1, 'w', 0}, cart[] = {10, 8, 0, 2, 'i', 'd', 0, 1, 'm', 0};
    put_entity(gen.people, witch);
    put_entity(gen.people, cart);
    std::vector<u8> left;
    put_entity(left, cart);
    const auto has = [](const Chunk& c, const std::vector<u8>& records) {
        return std::vector<u8>(c.made_entities.bytes, c.made_entities.bytes + c.made_entities.len) == records;
    };
    TempDir dir;
    {
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression, nullptr,
                      dir.path);
        dim.frame(0, 0);
        Chunk& c = *dim.find(0, 0);
        ASSERT_EQ(dim.to_spawn(), std::vector<Chunk*>{&c});
        EXPECT_TRUE(has(c, gen.people));
        // The witch is made, and the other is not.
        dim.to_spawn().clear();
        c.dirty = false;
        dim.spawned(c, left);
        EXPECT_TRUE(c.dirty);
        EXPECT_TRUE(has(c, left));
        // Somebody comes near and goes: the chunk ticks as it did.
        dim.simulate(c, 1, 1);
        dim.simulate(c, -1, -1);
        EXPECT_TRUE(dim.to_spawn().empty());
        // The chunk beside it leaves, and it stops; that one comes back, and it begins again.
        Chunk& beside = *dim.find(1, 0);
        dim.save(beside, {});
        dim.unload(beside);
        dim.stopped().clear();
        EXPECT_FALSE(c.ticking);
        dim.frame(0, 0);
        ASSERT_EQ(dim.to_spawn(), std::vector<Chunk*>{&c});
        dim.to_spawn().clear();
        c.dirty = false;
        dim.spawned(c, left);  // (nothing again: nothing to write)
        EXPECT_FALSE(c.dirty);
        save_and_unload_all(dim);
    }
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression, nullptr, dir.path);
    dim.frame(0, 0);
    Chunk& c = *dim.find(0, 0);
    ASSERT_EQ(dim.to_spawn(), std::vector<Chunk*>{&c});
    EXPECT_TRUE(has(c, left));
    dim.to_spawn().clear();
    dim.spawned(c, {});  // (and at last it is)
    EXPECT_TRUE(c.dirty);
    EXPECT_EQ(c.made_entities.len, 0u);
}

// The chunks of a generator that works in stages come into the world as any others do - asked
// for, adopted in the order of asking - and are what the one order of decoration makes them. One
// that nobody waits for any more does not come; asked for again, it does. And what was saved is
// read, not made again.
TEST(Persistence, ChunksMadeInStagesComeAsTheyWereAskedFor) {
    constexpr i32 r = 3;
    const std::map<Place, std::vector<BlockState>> want = stages_the_long_way(r);
    for (const u32 threads : {0u, 2u}) {
        TempDir dir;
        base::Workers workers(threads);
        const auto pump_until = [&](Dimension& dim, usize chunks, std::vector<Place>* came) {
            for (u64 tick = 0; dim.chunk_count() < chunks && tick < 10'000'000; ++tick) {
                dim.pump(tick);
                for (const Dimension::Adopted& a : dim.adopted())
                    if (came) came->push_back({a.chunk->x, a.chunk->z});
                dim.release_adopted();
                dim.ready().clear();
                wait_for(workers);
            }
            ASSERT_EQ(dim.chunk_count(), chunks);
        };
        {
            Stages gen;
            Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, &workers, dir.path, false);
            ASSERT_NE(dim.store().generation(), nullptr);
            dim.keep_adopted(true);
            std::vector<Place> asked, came;
            for (i32 x = -r; x <= r; ++x)
                for (i32 z = -r; z <= r; ++z) {
                    dim.request(x, z);
                    if (x != 1) asked.push_back({x, z});
                }
            // Second thoughts about a row: nothing has come back from a worker yet, so all of it
            // is still waiting to be made, and none of it comes.
            for (i32 z = -r; z <= r; ++z) {
                EXPECT_TRUE(dim.loading(1, z));
                dim.forget(1, z);
                EXPECT_FALSE(dim.loading(1, z));
            }
            pump_until(dim, asked.size(), &came);
            EXPECT_EQ(came, asked);
            EXPECT_EQ(dim.loading_count(), 0u);
            for (i32 z = -r; z <= r; ++z) {
                EXPECT_EQ(dim.find(1, z), nullptr);
                dim.request(1, z);
            }
            pump_until(dim, 49, nullptr);
            for (const auto& [at, blocks] : want)
                EXPECT_EQ(blocks_of(dim.find(at.first, at.second)->sections), blocks) << at.first << ", " << at.second;
            dim.for_each([](Chunk& c) { EXPECT_TRUE(c.dirty); });  // nothing on disk holds them yet
            save_and_unload_all(dim);
        }
        Stages again;
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", again, 256, &workers, dir.path, false);
        for (i32 x = r; x >= -r; --x)
            for (i32 z = -r; z <= r; ++z) dim.request(x, z);
        pump_until(dim, 49, nullptr);
        EXPECT_EQ(again.made.load(), 0u);
        for (const auto& [at, blocks] : want)
            EXPECT_EQ(blocks_of(dim.find(at.first, at.second)->sections), blocks) << at.first << ", " << at.second;
        // Beyond what was saved the world goes on as the same world: the chunk beside the square
        // is made with everything around it, the saved chunks' part in it too, from the seed alone.
        dim.request(r + 1, 0);
        pump_until(dim, 50, nullptr);
        EXPECT_GT(again.made.load(), 0u);
        EXPECT_EQ(blocks_of(dim.find(r + 1, 0)->sections), stages_the_long_way(r + 1).at({r + 1, 0}));
    }
}

// So many loads are begun at a time, and one that nobody wants any more when its turn comes is not begun at all. One
// that a worker has by then is made and thrown away; asked for again, it comes once, in the turn it has now.
TEST(Persistence, WhatNobodyWantsAnyMoreIsNotMade) {
    struct Counted final : ChunkGenerator {
        void generate(Chunk& c, SectionAllocator&) override {
            for (u32 si = 0; si < c.sections_count; ++si) c.biome[si] = 0;
            made.fetch_add(1);
        }
        i32 sea_level() const override { return 0; }
        i32 spawn_height() const override { return 0; }
        bool is_flat() const override { return false; }
        std::atomic<u32> made{0};
    };
    constexpr u32 kAtOnce = static_cast<u32>(ChunkStore::kLoadsAtOnce);
    constexpr i32 kSide = 40;  // chunks a side: 1600 of them, none beside another (which would be lit)
    static_assert(kSide * kSide > ChunkStore::kLoadsAtOnce + 3);
    const auto each = [](auto&& f) {
        for (i32 x = 0; x < kSide; ++x)
            for (i32 z = 0; z < kSide; ++z) f(2 * x, 2 * z);
    };
    for (const u32 threads : {0u, 2u}) {
        Counted gen;
        base::Workers workers(threads);
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, &workers);
        dim.keep_adopted(true);
        std::vector<Place> came;
        const auto pump_out = [&] {
            for (u64 tick = 0; dim.loading_count() != 0 && tick < 10'000'000; ++tick) {
                dim.pump(tick);
                for (const Dimension::Adopted& a : dim.adopted()) came.push_back({a.chunk->x, a.chunk->z});
                dim.release_adopted();
                dim.ready().clear();
                wait_for(workers);
            }
            ASSERT_EQ(dim.loading_count(), 0u);
        };
        each([&](i32 x, i32 z) { dim.request(x, z); });
        // Nothing has been polled, so what was begun is what may be begun at once: 25 rows and 24 chunks of the next.
        // All but three of those that wait are given up, and all that a worker has.
        const std::vector<Place> kept{{76, 14}, {78, 0}, {78, 78}};
        each([&](i32 x, i32 z) {
            if (std::find(kept.begin(), kept.end(), Place{x, z}) == kept.end()) dim.forget(x, z);
        });
        EXPECT_EQ(dim.loading_count(), kept.size());
        dim.request(0, 0);  // ...and one of these is wanted after all
        pump_out();
        EXPECT_EQ(came, (std::vector<Place>{{76, 14}, {78, 0}, {78, 78}, {0, 0}})) << threads << " threads";
        EXPECT_EQ(dim.chunk_count(), 4u);
        workers.drain();  // (what was given up may be with the other worker yet when the last that is wanted has come)
        EXPECT_EQ(gen.made.load(), kAtOnce + 4) << threads << " threads";
        // And all of them come, however many are asked for at once.
        came.clear();
        each([&](i32 x, i32 z) { dim.request(x, z); });
        pump_out();
        EXPECT_EQ(came.size(), usize{kSide * kSide - 4});
        EXPECT_TRUE(std::is_sorted(came.begin(), came.end()));
        EXPECT_EQ(dim.chunk_count(), usize{kSide * kSide});
    }
}

// A chunk that comes with block entities says so, by whichever way it came, until whoever owns them has read them - one that is
// just made as well -; and one that comes with none says nothing.
TEST(Persistence, AChunkSaysThatItsBlockEntitiesAreNotRead) {
    TempDir dir;
    Hills gen;
    const std::vector<u8> some{1, 2, 3};
    {
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, nullptr, dir.path);
        for (i32 x = 0; x < 3; ++x) {
            Chunk& c = dim.load(x, 0);
            EXPECT_FALSE(c.unread);  // (nobody is there to read them)
            dim.save(c, {.block_entities = x == 1 ? std::span<const u8>() : std::span<const u8>(some)});
            dim.unload(c);
        }
        dim.store().finish();
    }
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, nullptr, dir.path);
    dim.keep_adopted(true);
    for (const bool waits : {false, true}) {
        for (i32 x = 0; x < 4; ++x) {
            if (waits)
                dim.request(x, 0);
            else
                dim.load(x, 0);
        }
        for (u64 tick = 0; dim.loading_count() != 0 && tick < 10'000; ++tick) dim.pump(tick);
        ASSERT_EQ(dim.adopted().size(), 4u);
        for (const Dimension::Adopted& a : dim.adopted()) {
            EXPECT_EQ(a.chunk->unread, a.chunk->x == 0 || a.chunk->x == 2) << a.chunk->x << " " << waits;
            EXPECT_EQ(a.from->parts.block_entities.size(), a.chunk->unread ? some.size() : 0u);
        }
        dim.release_adopted();
        for (i32 x = 0; x < 4; ++x) dim.unload(*dim.find(x, 0));
        dim.stopped().clear(), dim.ready().clear();
    }
}

// The same of chunks that wait for the table of their region to be read. And of a region that has no file nothing is
// kept for having been asked for a chunk of it, however many are asked for across the world.
TEST(Persistence, WhatWaitsForItsRegionCanBeGivenUp) {
    TempDir dir;
    Hills gen;
    {
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, nullptr, dir.path);
        for (i32 x = 0; x < 4; ++x) dim.load(x, 0);
        save_and_unload_all(dim);
    }
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, nullptr, dir.path);
    EXPECT_EQ(dim.store().regions(), 1u);
    dim.keep_adopted(true);
    std::vector<Place> came;
    const auto pump_out = [&] {
        for (u64 tick = 0; dim.loading_count() != 0 && tick < 10'000; ++tick) {
            dim.pump(tick);
            for (const Dimension::Adopted& a : dim.adopted()) {
                came.push_back({a.chunk->x, a.chunk->z});
                EXPECT_EQ(a.chunk->dirty, a.chunk->x > 3);  // (what was read is what the file holds)
            }
            dim.release_adopted();
            dim.ready().clear();
        }
        ASSERT_EQ(dim.loading_count(), 0u);
    };
    for (i32 x = 0; x < 4; ++x) dim.request(x, 0);
    dim.forget(1, 0);
    dim.forget(2, 0);
    dim.request(1, 0);
    pump_out();
    EXPECT_EQ(came, (std::vector<Place>{{0, 0}, {3, 0}, {1, 0}}));
    came.clear();
    for (i32 i = 1; i <= 100; ++i) dim.request(i * 32, -i * 32);
    pump_out();
    EXPECT_EQ(came.size(), 100u);
    EXPECT_EQ(dim.store().regions(), 1u);
}

// ChunkStore::hurry and written: a chunk's bytes wait five seconds for others of their region, unless they are in a hurry - and
// those of another region are in none for that. What cannot be written at all is waited for by nobody.
TEST(Persistence, WhatIsInAHurryDoesNotWaitForItsRegion) {
    TempDir dir;
    std::ofstream(dir.path + "/r.-1.0.rgn", std::ios::binary) << "this is no region file";
    Hills gen;
    base::Workers workers(1);
    ChunkStore store(workers, kOverworld, gen, dir.path, false);
    const auto run = [&](u64 from, u64 to) {
        for (u64 tick = from; tick < to; ++tick) {
            store.tick(tick);
            workers.drain();
        }
    };
    const std::vector<u8> bytes(300, 7);
    EXPECT_TRUE(store.written(3, 5));  // (nothing was saved of it)
    store.save(3, 5, bytes);
    store.save(40, 5, bytes);
    run(1, 20);
    EXPECT_FALSE(store.written(3, 5));
    EXPECT_FALSE(store.written(40, 5));
    store.hurry(3, 5);
    run(20, 25);  // (its file is made, and then written)
    EXPECT_TRUE(store.written(3, 5));
    EXPECT_FALSE(store.written(40, 5));
    // The hurry is over with that: what is saved there next waits again.
    store.save(3, 5, bytes);
    run(25, 30);
    EXPECT_FALSE(store.written(3, 5));
    EXPECT_EQ(store.failures(), 0u);
    run(30, 160);
    EXPECT_TRUE(store.written(3, 5));
    EXPECT_TRUE(store.written(40, 5));
    // A region that cannot be opened.
    store.save(-3, 5, bytes);
    EXPECT_FALSE(store.written(-3, 5));
    store.hurry(-3, 5);
    run(160, 165);
    EXPECT_TRUE(store.written(-3, 5));
    EXPECT_GT(store.failures(), 0u);
}

// ChunkStore::flush: what was saved up to it - and not what comes behind it, which waits as ever - is written at once, the chunk
// that was saved anew before it was written among it; and with what could not be written it is said that it could not, once a
// try.
TEST(Persistence, AFlushKnowsWhatItWaitsFor) {
    TempDir dir;
    Hills gen;
    for (const bool sync : {false, true}) {
        base::Workers workers(1);
        const std::string at = dir.path + (sync ? "/synced" : "/unsynced");
        ChunkStore store(workers, kOverworld, gen, at, sync);
        u64 now = 0;
        const auto run = [&](u64 ticks) {
            for (const u64 end = now + ticks; now < end;) {
                store.tick(++now);
                workers.drain();
            }
        };
        const std::vector<u8> bytes(300, 7), newer(300, 8);
        const u64 nothing = store.flush();
        run(3);
        EXPECT_TRUE(store.flushed(nothing));
        store.save(3, 5, bytes);
        store.save(40, 5, bytes);
        run(10);
        EXPECT_FALSE(store.written(3, 5));
        const u64 first = store.flush();
        store.save(3, 5, newer);   // (in the place of what the flush waits for: it is waited for)
        store.save(70, 5, bytes);  // (behind it, in a region of its own)
        EXPECT_FALSE(store.flushed(first));
        run(6);
        EXPECT_TRUE(store.flushed(first));
        EXPECT_TRUE(store.written(3, 5));
        EXPECT_TRUE(store.written(40, 5));
        EXPECT_FALSE(store.written(70, 5));
        const u64 second = store.flush();
        EXPECT_FALSE(store.flushed(second));
        run(6);
        EXPECT_TRUE(store.flushed(second));
        EXPECT_EQ(store.failures(), 0u);

        // A file that cannot be made: a directory has its name. It is tried again by itself after ten seconds - or with the next
        // flush.
        std::filesystem::create_directory(at + "/r.3.0.rgn");
        store.save(100, 5, bytes);
        const u64 third = store.flush();
        run(20);
        EXPECT_FALSE(store.flushed(third));
        EXPECT_EQ(store.failures(), 1u);
        std::filesystem::remove(at + "/r.3.0.rgn");
        run(20);
        EXPECT_FALSE(store.flushed(third));
        store.flush();
        run(6);
        EXPECT_TRUE(store.flushed(third));
        EXPECT_TRUE(store.written(100, 5));
        EXPECT_EQ(store.failures(), 1u);
    }
}

TEST(Persistence, WithoutADirectoryNothingIsKept) {
    Hills gen;
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    EXPECT_FALSE(dim.persistent());
    dim.frame(0, 0);
    EXPECT_EQ(dim.chunk_count(), 25u);
}

// ---------------------------------------------------------------------------- import

namespace {

using namespace nbt_bytes;

Bytes long_array(std::string_view name, const std::vector<u64>& v) {
    Bytes payload = be32(static_cast<u32>(v.size()));
    for (const u64 x : v) payload = payload + be64(x);
    return entry(12, name, payload);
}
Bytes byte_array(std::string_view name, const Bytes& v) { return entry(7, name, be32(static_cast<u32>(v.size())) + v); }
Bytes lng(std::string_view name, u64 v) { return entry(4, name, be64(v)); }
Bytes named_root(const Bytes& compound_payload) { return Bytes{10} + str("") + compound_payload; }

u32 state_named(std::string_view block, std::initializer_list<std::pair<std::string_view, std::string_view>> props = {}) {
    const u32 id = find_block(block);
    const BlockInfo& info = block_info(id);
    u32 state = info.first_state;
    const u32 offset = static_cast<u32>(info.default_state - info.first_state);
    for (u32 i = 0; i < block_property_count(id); ++i) {
        const BlockProperty p = block_property(id, i);
        u32 index = offset / p.stride % static_cast<u32>(p.values.size());
        for (const auto& [name, value] : props) {
            if (name != p.name) continue;
            for (u32 k = 0; k < p.values.size(); ++k)
                if (p.values[k] == value) index = k;
        }
        state += index * p.stride;
    }
    return state;
}

}  // namespace

TEST(Import, AVanillaChunkBecomesOneOfOurs) {
    // Section Y = -4: bedrock at y = -64, a chest, a furnace and a second chest above it, air
    // elsewhere; 4-bit indices, 16 to a long, index = y << 8 | z << 4 | x.
    std::vector<u64> data(256, 0x2222222222222222ull);  // palette[2]: air
    for (u32 w = 0; w < 16; ++w) data[w] = 0;           // y = -64: palette[0]: bedrock
    const auto put = [&](u32 x, u32 y, u32 z, u64 index) {
        const u32 i = y << 8 | z << 4 | x;
        data[i / 16] = (data[i / 16] & ~(15ull << (i % 16 * 4))) | (index << (i % 16 * 4));
    };
    put(1, 1, 2, 1);  // the chest
    put(5, 1, 6, 3);  // the furnace
    put(9, 1, 9, 1);  // a chest with a name
    put(3, 1, 3, 4);  // a sign
    Bytes sky(2048);
    for (u32 i = 0; i < 2048; ++i) sky[i] = static_cast<u8>(i * 7);
    std::vector<u64> biomes(64);  // a bit a block, 64 to a long: four layers of the one and four of the other by turns
    for (u32 w = 0; w < 64; ++w) biomes[w] = w / 16 % 2 ? ~0ull : 0;
    const Bytes section = compound({
        b("Y", static_cast<u8>(-4)),
        c("block_states",
          {entry(9, "palette",
                 list(10, {compound({s("", "minecraft:bedrock")}),  // a mixed list: plain names travel wrapped
                           compound({s("id", "minecraft:chest"),
                                     c("properties", {s("facing", "east"), s("type", "single"), s("waterlogged", "false")})}),
                           compound({s("", "minecraft:air")}),
                           compound({s("id", "minecraft:furnace"), c("properties", {s("lit", "true")})}),
                           compound({s("id", "minecraft:oak_sign"), c("properties", {s("rotation", "4")})})})),
           long_array("data", data)}),
        c("biomes", {l("palette", 8, {str("minecraft:plains"), str("minecraft:desert")}), long_array("data", biomes)}),
        byte_array("SkyLight", sky),
    });
    const Bytes upper = compound({b("Y", 5), c("block_states", {l("palette", 8, {str("minecraft:stone")})}),
                                  c("biomes", {l("palette", 8, {str("minecraft:desert")})})});
    const Bytes above_the_world = compound({b("Y", 20), byte_array("BlockLight", Bytes(2048, 0x33))});
    const Bytes chest = compound({s("id", "minecraft:chest"), i("x", 16 * 7 + 1), i("y", -63), i("z", -16 * 3 + 2),
                                  b("keepPacked", 0), entry(10, "components", compound({})),
                                  entry(9, "Items",
                                        list(10, {compound({b("Slot", 0), s("id", "minecraft:stone"), i("count", 5)}),
                                                  compound({b("Slot", 26), s("id", "minecraft:oak_planks")})}))});
    const Bytes furnace =
        compound({s("id", "minecraft:furnace"), i("x", 16 * 7 + 5), i("y", -63), i("z", -16 * 3 + 6),
                  entry(9, "Items", list(10, {compound({b("Slot", 1), s("id", "minecraft:coal"), i("count", 3)})})),
                  entry(2, "lit_time_remaining", be16(100)), entry(2, "lit_total_time", be16(1600)),
                  entry(2, "cooking_time_spent", be16(7)), entry(2, "cooking_total_time", be16(200)),
                  entry(5, "speed_multiplier", be32(0x3F800000)), c("RecipesUsed", {i("minecraft:stone", 3)})});
    const Bytes named = compound({s("id", "minecraft:chest"), i("x", 16 * 7 + 9), i("y", -63), i("z", -16 * 3 + 9),
                                  s("CustomName", "Treasure"), entry(9, "Items", list(0, {}))});
    const Bytes sign =
        compound({s("id", "minecraft:sign"), i("x", 16 * 7 + 3), i("y", -63), i("z", -16 * 3 + 3), b("is_waxed", 1)});
    const Bytes nowhere =
        compound({s("id", "minecraft:chest"), i("x", 16 * 7), i("y", -40), i("z", -16 * 3)});  // on air: vanilla drops it
    const Bytes terrain = named_root(compound({
        i("DataVersion", static_cast<u32>(proto::gen::kWorldVersion)),
        s("status", "minecraft:full"),
        i("xPos", 7),
        i("zPos", static_cast<u32>(-3)),
        b("isLightOn", 1),
        entry(9, "sections", list(10, {section, upper, above_the_world})),
        entry(9, "block_entities", list(10, {chest, furnace, named, sign, nowhere})),
        // What it was in the middle of: two ticks of its own blocks, in no order but this, and one of the chunk beside it...
        entry(9, "block_ticks",
              list(10, {compound({s("i", "minecraft:furnace"), i("x", 16 * 7 + 5), i("y", -63), i("z", -16 * 3 + 6), i("t", 40),
                                  i("p", 0)}),
                        compound({s("i", "minecraft:chest"), i("x", 16 * 7 + 1), i("y", -63), i("z", -16 * 3 + 2), i("t", 3),
                                  i("p", static_cast<u32>(-1))}),
                        compound({s("i", "minecraft:stone"), i("x", 0), i("y", -63), i("z", 0), i("t", 1), i("p", 0)})})),
        // ...one of a fluid that nobody knows: all of them stay as they are; and what is to be let flow, in the second section.
        entry(9, "fluid_ticks",
              list(10, {compound({s("i", "a:mead"), i("x", 16 * 7), i("y", -63), i("z", -16 * 3), i("t", 1), i("p", 0)})})),
        entry(9, "PostProcessing", list(9, {list(0, {}), list(2, {be16(0x321), be16(0xFFF)}), list(0, {})})),
        lng("InhabitedTime", 12345),
        lng("LastUpdate", 678),
        c("Heightmaps", {}),
    }));
    const Bytes entity_file = named_root(compound({
        i("DataVersion", static_cast<u32>(proto::gen::kWorldVersion)),
        entry(9, "Entities", list(10, {compound({s("id", "minecraft:cow")}), compound({s("id", "minecraft:pig")})})),
    }));

    nbt::Doc terrain_doc, entity_doc;
    ASSERT_EQ(terrain_doc.parse(terrain, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    ASSERT_EQ(entity_doc.parse(entity_file, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    base::ByteBuf out;
    server::ImportStats stats;
    std::string err;
    ASSERT_TRUE(server::import_chunk(terrain_doc, entity_doc, 7, -3, kOverworld, out, stats, err)) << err;
    EXPECT_EQ(stats.chunks, 1u);
    EXPECT_EQ(stats.block_entities, 2u);
    EXPECT_EQ(stats.kept_block_entities, 2u);
    EXPECT_EQ(stats.entities, 2u);

    Hills gen;
    LoadedChunk lc;
    ASSERT_TRUE(load_chunk({out.data, out.len}, 7, -3, kOverworld, gen, lc, err)) << err;
    const Chunk& ch = lc.chunk;
    EXPECT_TRUE(ch.loaded_lit);
    EXPECT_EQ(ch.sections[0].get(0, 0, 0), blk::kBedrock);
    EXPECT_EQ(ch.sections[0].get(1, 1, 2), state_named("minecraft:chest", {{"facing", "east"}}));
    EXPECT_EQ(ch.sections[0].get(5, 1, 6), state_named("minecraft:furnace", {{"lit", "true"}}));
    EXPECT_EQ(ch.sections[0].get(3, 1, 3), state_named("minecraft:oak_sign", {{"rotation", "4"}}));
    EXPECT_EQ(ch.sections[0].get(8, 8, 8), kAir);
    EXPECT_EQ(ch.sections[9].get(4, 4, 4), blk::kStone);
    EXPECT_TRUE(ch.sections[9].uniform());
    // Biomes: two in the lowest section, block by block; one in the other.
    ASSERT_NE(ch.biomes, nullptr);
    EXPECT_EQ(ch.biomes[0].count, 2);
    for (u32 i = 0; i < 4096; ++i)
        ASSERT_EQ(ch.biome_at(0, i), (i >> 10) & 1 ? proto::reg::worldgen_biome::kDesert : proto::reg::worldgen_biome::kPlains)
            << i;
    EXPECT_EQ(ch.biomes[9].bits, 0);
    EXPECT_EQ(ch.biome[9], proto::reg::worldgen_biome::kDesert);
    // Light: the layers that were saved, by light section (one below the world is 0).
    ASSERT_TRUE(ch.sky[1].has_array());
    EXPECT_EQ(0, std::memcmp(ch.sky[1].array(), sky.data(), 2048));
    EXPECT_FALSE(ch.block[1].present());
    ASSERT_TRUE(ch.block[25].has_array());
    EXPECT_EQ(ch.block[25].array()[100], 0x33);

    // Its ticks: the layout of world/ticks.cpp - what, y from the bottom, z and x in one number; the delay; the priority.
    ASSERT_EQ(lc.parts.ticks.size(), 5u + 2 * 9u);
    EXPECT_EQ(load_le<u32>(lc.parts.ticks.data() + 1), 2u);
    const u8* tick = lc.parts.ticks.data() + 5;
    EXPECT_EQ(load_le<u32>(tick) & 0x1FFFF, 1u << 8 | 6u << 4 | 5u);
    EXPECT_EQ(load_le<u32>(tick) >> 17, find_block("minecraft:furnace"));
    EXPECT_EQ(load_le<i32>(tick + 4), 40);
    EXPECT_EQ(static_cast<i8>(tick[8]), 0);
    EXPECT_EQ(load_le<u32>(tick + 9), find_block("minecraft:chest") << 17 | 1u << 8 | 2u << 4 | 1u);
    EXPECT_EQ(load_le<i32>(tick + 13), 3);
    EXPECT_EQ(static_cast<i8>(tick[17]), -1);
    EXPECT_TRUE(lc.parts.fluid_ticks.empty());
    ASSERT_EQ(ch.post_process.len, 8u);
    EXPECT_EQ(load_le<u32>(ch.post_process.bytes), 1u << 12 | 0x321u);
    EXPECT_EQ(load_le<u32>(ch.post_process.bytes + 4), 1u << 12 | 0xFFFu);

    // Block entities: the layout of server/save/persist.cpp, read by hand.
    proto::Reader r(lc.parts.block_entities.data(), lc.parts.block_entities.size());
    // (the version that knows what redstone, a sculk catalyst and a jukebox keep, and a crafter's time to the last bit; the
    // import writes none of it)
    // ...and says of which data version its numbers are.
    EXPECT_EQ(r.u8v(), 9);
    EXPECT_EQ(r.be16(), proto::gen::kWorldVersion);
    ASSERT_EQ(r.varint(), 4u);
    const auto stack = [&]() -> std::pair<u32, u32> {
        const u32 count = r.varint();
        if (!count) return {0, 0};
        const u32 item = r.varint();
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_EQ(r.varint(), 0u);
        return {item, count};
    };
    // ...the chest
    EXPECT_EQ(r.u8v(), 1 << 4 | 2);
    EXPECT_EQ(static_cast<i16>(r.be16()), -63);
    EXPECT_EQ(r.varint(), proto::gen::block_entity_type::kChest);
    EXPECT_EQ(r.u8v(), server::record::kChest);
    for (u32 slot = 0; slot < 27; ++slot) {
        const auto [item, count] = stack();
        if (slot == 0) {
            EXPECT_EQ(item, find_item("minecraft:stone"));
            EXPECT_EQ(count, 5u);
        } else if (slot == 26) {
            EXPECT_EQ(item, find_item("minecraft:oak_planks"));
            EXPECT_EQ(count, 1u);  // "count" left out is one
        } else {
            EXPECT_EQ(count, 0u);
        }
    }
    EXPECT_EQ(r.varint(), 0u);
    // ...the furnace, with what it has cooked kept beside it
    EXPECT_EQ(r.u8v(), 5 << 4 | 6);
    EXPECT_EQ(static_cast<i16>(r.be16()), -63);
    EXPECT_EQ(r.varint(), proto::gen::block_entity_type::kFurnace);
    EXPECT_EQ(r.u8v(), server::record::kFurnace);
    EXPECT_EQ(stack().second, 0u);
    EXPECT_EQ(stack(), (std::pair<u32, u32>{find_item("minecraft:coal"), 3}));
    EXPECT_EQ(stack().second, 0u);
    EXPECT_EQ(r.be32(), 100u);
    EXPECT_EQ(r.be32(), 1600u);
    EXPECT_EQ(r.be32(), 7u);
    EXPECT_EQ(r.be32(), 200u);
    EXPECT_EQ(r.f32(), 1.0f);  // speed_multiplier
    {
        const std::span<const u8> kept = r.bytes(r.varint());
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(kept), nbt::Error::kNone);
        EXPECT_EQ(doc.root().get("RecipesUsed").get("minecraft:stone").as_int(), 3);
    }
    // ...the chest with a name: the tag it came as, whole
    EXPECT_EQ(r.u8v(), 9 << 4 | 9);
    r.be16();
    EXPECT_EQ(r.varint(), proto::gen::block_entity_type::kChest);
    EXPECT_EQ(r.u8v(), server::record::kKept);
    {
        const std::span<const u8> kept = r.bytes(r.varint());
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(kept), nbt::Error::kNone);
        EXPECT_EQ(doc.root().get("CustomName").str(), "Treasure");
        EXPECT_EQ(doc.root().get("x").as_int(), 16 * 7 + 9);
    }
    // ...and the sign
    EXPECT_EQ(r.u8v(), 3 << 4 | 3);
    r.be16();
    EXPECT_EQ(r.varint(), proto::gen::block_entity_type::kSign);
    EXPECT_EQ(r.u8v(), server::record::kKept);
    r.bytes(r.varint());
    EXPECT_TRUE(r.done());

    // What nobody reads: the chunk's other entries, and its entities, as tags.
    ASSERT_GT(ch.keep.len, 9u);
    EXPECT_EQ(ch.keep.bytes[0], 2);  // (looked through as the chunk was read: neither of the two is made of an import)
    const u32 other = load_le<u32>(ch.keep.bytes + 1);
    nbt::Doc rest;
    ASSERT_EQ(rest.parse({ch.keep.bytes + 5, other}), nbt::Error::kNone);
    EXPECT_EQ(rest.root().get("LastUpdate").as_long(), 678);
    for (const char* read : {"InhabitedTime", "block_ticks", "PostProcessing"}) EXPECT_FALSE(rest.root().get(read)) << read;
    EXPECT_EQ(rest.root().get("fluid_ticks").size(), 1u);
    EXPECT_EQ(ch.inhabited, 12345);
    EXPECT_FALSE(rest.root().get("sections"));
    EXPECT_FALSE(rest.root().get("Heightmaps"));
    const u8* at = ch.keep.bytes + 5 + other;
    ASSERT_EQ(load_le<u32>(at), 2u);
    nbt::Doc cow;
    ASSERT_EQ(cow.parse({at + 8, load_le<u32>(at + 4)}), nbt::Error::kNone);
    EXPECT_EQ(cow.root().get("id").str(), "minecraft:cow");
}

// `structures` of a chunk (SerializableChunkData.packStructureData): which starts reach into it - each to be looked up in the
// chunk it is in, once - and where the pieces of those are. Kept are the boxes of the structures that say themselves what
// spawns in them, and of no other; the box around all the pieces of an ancient city twelve blocks wider each way.
TEST(Import, AStructuresBoxesAreReadWhereItStarts) {
    const auto at = [](i32 x, i32 z) {
        return static_cast<u64>(static_cast<u32>(x)) | static_cast<u64>(static_cast<u32>(z)) << 32;
    };
    const auto piece = [](std::array<i32, 6> box, u32 numbers = 6) {
        Bytes ints = be32(numbers);
        for (u32 k = 0; k < numbers; ++k) ints = ints + be32(static_cast<u32>(box[k % 6]));
        return compound({s("id", "minecraft:jigsaw"), entry(11, "BB", ints), i("O", 0xFFFFFFFF)});
    };
    const auto start = [](std::string_view id, std::initializer_list<Bytes> pieces) {
        return c(id, {s("id", id), i("ChunkX", 3), i("ChunkZ", 5), i("references", 0), l("Children", 10, pieces)});
    };
    // (A box is six ints: of seven the first, and five are none.)
    // The chunk (3, 5), where three structures start; the chunk (4, 5) beside it, which they reach into - blocks 64 .. 79, 80 ..
    // 95 -, and which refers to a start that is not there, to one that is too far off, and to a structure there is not.
    const Bytes starting = named_root(compound(
        {c("structures",
           {c("References", {}),
            c("starts", {start("minecraft:trial_chambers", {piece({60, -30, 80, 70, -20, 90}),
                                                            piece({71, -20, 95, 90, -30, 85}, 7), piece({0, 0, 0, 0, 0, 0}, 5)}),
                         start("minecraft:ancient_city", {piece({50, -51, 60, 55, -40, 70}), piece({40, -50, 60, 60, -30, 75})}),
                         start("minecraft:village_plains", {piece({60, 60, 80, 70, 70, 90})}),
                         c("minecraft:monument", {s("id", "INVALID")})})})}));
    const Bytes beside = named_root(compound({c(
        "structures", {c("starts", {}),
                       c("References", {long_array("minecraft:trial_chambers", {at(3, 5)}),
                                        long_array("minecraft:ancient_city", {at(3, 5), at(13, 5), at(4, 4)}),
                                        long_array("minecraft:village_plains", {at(3, 5)}),
                                        long_array("minecraft:monument", {at(3, 5)}), long_array("test:tower", {at(3, 5)})})})}));
    nbt::Doc starting_doc, beside_doc;
    ASSERT_EQ(starting_doc.parse(starting, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    ASSERT_EQ(beside_doc.parse(beside, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    std::vector<std::pair<i32, i32>> read;
    const auto chunk = [&](i32 x, i32 z) {
        read.push_back({x, z});
        return x == 3 && z == 5 ? starting_doc.root() : nbt::Tag{};
    };
    const u32 city = worldgen::find_structure("ancient_city"), chamber = worldgen::find_structure("trial_chambers");
    // (Around the city: 40 .. 60, -51 .. -30, 60 .. 75, and twelve more each way.)
    const std::vector<StructureBox> want{{city, 1, 0 | 8 << 4, 0 | 7 << 4, -63, -18},
                                         {chamber, 0, 0 | 6 << 4, 0 | 10 << 4, -30, -20},
                                         {chamber, 0, 7 | 15 << 4, 5 | 15 << 4, -30, -20}};
    server::ImportedStarts starts;
    std::vector<StructureBox> boxes;
    starts.boxes(beside_doc.root().get("structures"), 4, 5, chunk, boxes);
    EXPECT_EQ(boxes, want);
    EXPECT_EQ(read, (std::vector<std::pair<i32, i32>>{{3, 5}, {4, 4}}));
    starts.boxes(beside_doc.root().get("structures"), 4, 5, chunk, boxes);
    EXPECT_EQ(boxes, want);
    EXPECT_EQ(read.size(), 2u);
    starts.boxes({}, 4, 5, chunk, boxes);
    EXPECT_TRUE(boxes.empty());

    // A chunk that is imported with them has them, and one of which nobody looked does not know.
    const Bytes terrain = named_root(compound({i("DataVersion", static_cast<u32>(proto::gen::kWorldVersion)),
                                               s("status", "minecraft:full"), i("xPos", 4), i("zPos", 5)}));
    nbt::Doc doc, none;
    ASSERT_EQ(doc.parse(terrain, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    server::ImportStats stats;
    std::string err;
    Hills gen;
    for (const bool looked : {true, false}) {
        base::ByteBuf out;
        ASSERT_TRUE(server::import_chunk(doc, none, 4, 5, kOverworld, out, stats, err, looked ? &want : nullptr)) << err;
        LoadedChunk lc;
        ASSERT_TRUE(load_chunk({out.data, out.len}, 4, 5, kOverworld, gen, lc, err)) << err;
        EXPECT_EQ(lc.chunk.boxes_known, looked);
        const std::span<const StructureBox> held = boxes_of(lc.chunk);
        EXPECT_EQ(std::vector<StructureBox>(held.begin(), held.end()), looked ? want : std::vector<StructureBox>{});
    }
}

TEST(Import, WhatIsNotAChunkOfThisVersionIsRefusedOrLeftToTheGenerator) {
    server::ImportStats stats;
    std::string err;
    nbt::Doc none;
    // Another data version: refused, with words that say what to do.
    {
        const Bytes old = named_root(compound({i("DataVersion", 3955), s("status", "minecraft:full")}));
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(old, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
        base::ByteBuf out;
        EXPECT_FALSE(server::import_chunk(doc, none, 0, 0, kOverworld, out, stats, err));
        EXPECT_NE(err.find("3955"), std::string::npos) << err;
    }
    // A block that does not exist.
    {
        const Bytes odd = named_root(
            compound({i("DataVersion", static_cast<u32>(proto::gen::kWorldVersion)), s("status", "minecraft:full"),
                      entry(9, "sections",
                            list(10, {compound({b("Y", 0), c("block_states", {l("palette", 8, {str("mod:machine")})})})}))}));
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(odd, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
        base::ByteBuf out;
        EXPECT_FALSE(server::import_chunk(doc, none, 0, 0, kOverworld, out, stats, err));
        EXPECT_NE(err.find("mod:machine"), std::string::npos) << err;
    }
    // A chunk vanilla had not finished: nothing is kept of it, the generator will make it...
    const Bytes proto_chunk = named_root(compound({i("DataVersion", static_cast<u32>(proto::gen::kWorldVersion)),
                                                   s("status", "minecraft:features"), lng("InhabitedTime", 5)}));
    nbt::Doc unfinished;
    ASSERT_EQ(unfinished.parse(proto_chunk, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    base::ByteBuf out;
    stats = {};
    ASSERT_TRUE(server::import_chunk(unfinished, none, 2, 2, kOverworld, out, stats, err)) << err;
    EXPECT_EQ(out.len, 0u);
    EXPECT_EQ(stats.unfinished, 1u);
    // ...unless entities were saved for it: those are kept, on blocks the generator makes.
    const Bytes entity_file = named_root(compound({i("DataVersion", static_cast<u32>(proto::gen::kWorldVersion)),
                                                   entry(9, "Entities", list(10, {compound({s("id", "minecraft:bat")})}))}));
    nbt::Doc entities;
    ASSERT_EQ(entities.parse(entity_file, nbt::Form::kNamed, nbt::kTrusted), nbt::Error::kNone);
    ASSERT_TRUE(server::import_chunk(unfinished, entities, 2, 2, kOverworld, out, stats, err)) << err;
    ASSERT_GT(out.len, 0u);
    Hills gen;
    LoadedChunk lc;
    ASSERT_TRUE(load_chunk({out.data, out.len}, 2, 2, kOverworld, gen, lc, err)) << err;
    EXPECT_NE(lc.chunk.filled_sections, 0u);  // Hills made it
    EXPECT_FALSE(lc.fresh);
    EXPECT_TRUE(lc.chunk.dirty);
    EXPECT_GT(lc.chunk.keep.len, 9u);
}
