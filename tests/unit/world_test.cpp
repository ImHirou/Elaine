// SPDX-License-Identifier: GPL-3.0-or-later
// Section storage, the chunk map and the chunk wire format.
//
// The wire tests decode with an independent reader written from the vanilla layout (see the comment
// in world/chunk_codec.hpp for where it was read), not with anything from the encoder.
#include <gtest/gtest.h>
#include <algorithm>
#include <bit>

#include <map>
#include <random>
#include <set>
#include <vector>

#include "block_entity_tags.hpp"
#include "proto/frame.hpp"
#include "proto/wire.hpp"
#include "world/chunk_codec.hpp"
#include "world/chunk_map.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"
#include "world/section.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP

using namespace world;
namespace blk = proto::gen::block;

namespace {

// A spread of real states: air kinds, opaque, transparent, fluid, light sources.
std::vector<BlockState> some_states(usize n, std::mt19937& rng) {
    std::set<BlockState> s = {kAir, static_cast<BlockState>(blk::kStone), static_cast<BlockState>(blk::kWater),
                              static_cast<BlockState>(blk::kGlass), static_cast<BlockState>(blk::kGlowstone)};
    while (s.size() < n) s.insert(static_cast<BlockState>(rng() % state::kCount));
    std::vector<BlockState> v(s.begin(), s.end());
    std::shuffle(v.begin(), v.end(), rng);
    v.resize(n);
    return v;
}

void expect_matches(const Section& s, const std::vector<BlockState>& ref) {
    u32 solid = 0, wet = 0;
    for (u32 i = 0; i < Section::kVolume; ++i) {
        ASSERT_EQ(s.get(i), ref[i]) << "index " << i << " bits " << int(s.bits);
        solid += !is_air(ref[i]);
        wet += (flags_of(ref[i]) & state::kHasFluid) != 0;
    }
    EXPECT_EQ(s.non_air, solid);
    EXPECT_EQ(s.fluids, wet);
    BlockState out[Section::kVolume];
    s.unpack(out);
    EXPECT_EQ(0, std::memcmp(out, ref.data(), sizeof out));
}

u32 distinct(const std::vector<BlockState>& v) { return static_cast<u32>(std::set<BlockState>(v.begin(), v.end()).size()); }

// ---- independent wire readers (vanilla layout)

struct Container {
    u32 bits = 0;
    std::vector<u32> palette;
    std::vector<u32> values;
};

// PalettedContainer: u8 bits; palette; longs without a count. `direct_from` = first width without a palette.
Container read_container(proto::Reader& r, u32 entries, u32 direct_from) {
    Container c;
    c.bits = r.u8v();
    if (c.bits == 0) {
        c.palette.push_back(r.varint());
        c.values.assign(entries, c.palette[0]);
        return c;
    }
    if (c.bits < direct_from) {
        const u32 n = r.varint();
        for (u32 i = 0; i < n; ++i) c.palette.push_back(r.varint());
    }
    const u32 per_long = 64 / c.bits;
    const u32 longs = (entries + per_long - 1) / per_long;
    for (u32 j = 0; j < longs; ++j) {
        const u64 w = r.be64();
        for (u32 k = 0; k < per_long && c.values.size() < entries; ++k) {
            const u32 v = static_cast<u32>(w >> (k * c.bits)) & ((1u << c.bits) - 1);
            c.values.push_back(c.bits < direct_from ? (v < c.palette.size() ? c.palette[v] : ~0u) : v);
        }
    }
    return c;
}

std::vector<u64> read_long_array(proto::Reader& r) {
    std::vector<u64> v(r.varint());
    for (u64& x : v) x = r.be64();
    return v;
}

// ByteBufCodecs.BIT_SET: VarInt byte count, then BitSet.toByteArray() - little-endian, no trailing zero byte.
u64 read_bit_set(proto::Reader& r) {
    const auto bytes = r.byte_array(8);
    EXPECT_TRUE(bytes.empty() || bytes.back() != 0) << "bit set with a trailing zero byte";
    u64 v = 0;
    for (usize i = 0; i < bytes.size(); ++i) v |= u64{bytes[i]} << (8 * i);
    return v;
}

struct VoidGenerator final : ChunkGenerator {
    void generate(Chunk& c, SectionAllocator&) override {
        for (u32 si = 0; si < c.sections_count; ++si) c.biome[si] = 7;
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }
};

}  // namespace

// ---------------------------------------------------------------------------- bits

TEST(Bits, DenseRoundTripEveryWidth) {
    std::mt19937 rng(7);
    for (u32 bits = 1; bits <= 8; ++bits) {
        std::vector<u8> idx(kSectionVolume), back(kSectionVolume);
        for (u8& b : idx) b = static_cast<u8>(rng() & ((1u << bits) - 1));
        std::vector<u8> dense(packed_bytes(bits) + kPackedSlack, 0xAA);
        pack_indices(idx.data(), bits, dense.data());
        for (u32 i = 0; i < kSectionVolume; ++i) ASSERT_EQ(packed_get(dense.data(), bits, i), idx[i]) << bits << " @" << i;
        unpack_indices(dense.data(), bits, back.data());
        EXPECT_EQ(idx, back);
        // Random single-entry writes against the byte array.
        for (int n = 0; n < 5000; ++n) {
            const u32 i = rng() % kSectionVolume, v = rng() & ((1u << bits) - 1);
            ASSERT_EQ(packed_exchange(dense.data(), bits, i, v), idx[i]);
            idx[i] = static_cast<u8>(v);
        }
        unpack_indices(dense.data(), bits, back.data());
        EXPECT_EQ(idx, back);
    }
}

TEST(Bits, WordLayoutMatchesSimpleBitStorage) {
    // 256 entries of 9 bits: 7 per long, 37 longs, the last one holding 4 (Heightmap).
    EXPECT_EQ(words_for(256, 9), 37u);
    EXPECT_EQ(words_for(4096, 5), 342u);
    EXPECT_EQ(words_for(4096, 4), 256u);
    EXPECT_EQ(words_for(4096, 16), 1024u);
    std::mt19937 rng(3);
    ColumnMap m;
    m.fill(0);
    u32 ref[256];
    for (u32 i = 0; i < 256; ++i) {
        ref[i] = rng() % 385;
        m.set(i, ref[i]);
    }
    for (u32 i = 0; i < 256; ++i) {
        ASSERT_EQ(m.get(i), ref[i]);
        ASSERT_EQ((m.w[i / 7] >> ((i % 7) * 9)) & 511, ref[i]);  // the definition
    }
    m.fill(300);
    for (u32 i = 0; i < 256; ++i) ASSERT_EQ(m.get(i), 300u);
    EXPECT_EQ(m.w[36] >> 36, 0u);  // unused bits of the last long stay zero
}

// ---------------------------------------------------------------------------- section

TEST(Section, StartsUniformAndAllocatesOnSecondState) {
    SectionAllocator a;
    Section s;
    EXPECT_EQ(sizeof(Section), 32u);
    EXPECT_TRUE(s.uniform());
    EXPECT_TRUE(s.only_air());
    EXPECT_EQ(s.set(a, 5, kAir), kAir);
    EXPECT_EQ(a.live_blocks(), 0u);
    EXPECT_EQ(s.set(a, 5, blk::kStone), kAir);
    EXPECT_EQ(s.bits, 1);
    EXPECT_EQ(a.live_blocks(), 1u);
    EXPECT_EQ(s.get(5), blk::kStone);
    EXPECT_EQ(s.get(4), kAir);
    EXPECT_EQ(s.non_air, 1);
    EXPECT_EQ(s.set(a, 5, blk::kStone), blk::kStone);  // unchanged
    EXPECT_EQ(s.non_air, 1);
    // Back to one state everywhere: the block goes back to the pool.
    EXPECT_EQ(s.set(a, 5, kAir), blk::kStone);
    EXPECT_TRUE(s.uniform());
    EXPECT_EQ(a.live_blocks(), 0u);
    EXPECT_EQ(s.non_air, 0);
}

TEST(Section, WidthIsExactForThePaletteSize) {
    SectionAllocator a;
    Section s;
    std::mt19937 rng(11);
    const auto states = some_states(300, rng);
    std::vector<BlockState> ref(Section::kVolume, kAir);
    // states[0] may be air itself; start from a known base and add one new state at a time.
    u32 seen = 1;
    std::set<BlockState> have = {kAir};
    for (u32 n = 0; n < 300; ++n) {
        const BlockState st = states[n];
        for (u32 k = 0; k < 3; ++k) {  // a few blocks of each
            const u32 i = rng() % Section::kVolume;
            s.set(a, i, st);
            ref[i] = st;
        }
        have.insert(st);
        seen = static_cast<u32>(have.size());
        // Slots are only reused when a state disappears entirely, so the palette never needs more
        // bits than the number of states ever seen.
        if (seen <= 256) {
            EXPECT_LE(s.bits, Section::bits_for(seen)) << "after " << seen << " states";
            EXPECT_GE(s.bits, Section::bits_for(distinct(ref)));
        }
    }
    EXPECT_EQ(s.bits, Section::kDirectBits);
    expect_matches(s, ref);
    s.release(a);
    EXPECT_EQ(a.live_blocks(), 0u);
}

TEST(Section, RandomEditsMatchAReferenceArray) {
    std::mt19937 rng(42);
    for (usize palette : {2u, 3u, 4u, 5u, 9u, 16u, 17u, 33u, 100u, 256u, 257u, 700u}) {
        SectionAllocator a;
        Section s;
        const auto states = some_states(palette, rng);
        std::vector<BlockState> ref(Section::kVolume, kAir);
        for (int n = 0; n < 30000; ++n) {
            const u32 i = rng() % Section::kVolume;
            const BlockState st = states[rng() % states.size()];
            ASSERT_EQ(s.set(a, i, st), ref[i]);
            ref[i] = st;
        }
        expect_matches(s, ref);
        // Wipe most of it: the palette keeps dead slots, compact() shrinks to what is left.
        for (u32 i = 0; i < Section::kVolume; ++i) {
            if (i % 97 == 0) continue;
            s.set(a, i, states[0]);
            ref[i] = states[0];
        }
        expect_matches(s, ref);
        s.compact(a);
        expect_matches(s, ref);
        const u32 d = distinct(ref);
        EXPECT_EQ(s.bits, d == 1 ? 0u : Section::bits_for(d)) << "palette " << palette << ", " << d << " left";
        if (s.bits >= 1 && s.bits <= 8) {
            // Dead slots that do not cost a bit are kept for reuse; the live ones are exactly the states left.
            EXPECT_EQ(static_cast<u32>(s.palette_len - s.dead), d);
            EXPECT_LE(s.palette_len, 1u << s.bits);
        }
        s.release(a);
        EXPECT_EQ(a.live_blocks(), 0u);
    }
}

TEST(Section, DeadSlotsAreReusedBeforeGrowing) {
    SectionAllocator a;
    Section s;
    s.set(a, 0, blk::kStone);
    s.set(a, 1, blk::kDirt);
    s.set(a, 2, blk::kGlass);  // air, stone, dirt, glass = 4 states = 2 bits, palette full
    EXPECT_EQ(s.bits, 2);
    EXPECT_EQ(s.palette_len, 4);
    s.set(a, 1, kAir);  // dirt is gone
    EXPECT_EQ(s.dead, 1);
    s.set(a, 3, blk::kBedrock);  // takes dirt's slot instead of growing to 3 bits
    EXPECT_EQ(s.bits, 2);
    EXPECT_EQ(s.palette_len, 4);
    EXPECT_EQ(s.dead, 0);
    EXPECT_EQ(s.get(3), blk::kBedrock);
    EXPECT_EQ(s.get(1), kAir);
    s.set(a, 4, blk::kDirt);  // a fifth state: now it has to grow
    EXPECT_EQ(s.bits, 3);
    EXPECT_EQ(s.get(4), blk::kDirt);
    s.release(a);
}

TEST(Section, AssignCopyAndFill) {
    std::mt19937 rng(5);
    for (usize palette : {1u, 2u, 7u, 40u, 256u, 400u}) {
        SectionAllocator a;
        const auto states = some_states(palette, rng);
        std::vector<BlockState> ref(Section::kVolume);
        for (auto& r : ref) r = states[rng() % states.size()];
        Section s;
        s.assign(a, ref.data());
        expect_matches(s, ref);
        const u32 d = distinct(ref);
        EXPECT_EQ(s.bits, d == 1 ? 0u : Section::bits_for(d));
        Section t;
        t.set(a, 9, blk::kStone);  // has a block of its own that copy_from must release
        t.copy_from(a, s);
        expect_matches(t, ref);
        t.set(a, 0, ref[0] == blk::kStone ? blk::kDirt : blk::kStone);  // the copy is independent
        EXPECT_EQ(s.get(0), ref[0]);
        t.fill(a, blk::kWater);
        EXPECT_TRUE(t.uniform());
        EXPECT_EQ(t.non_air, 4096);
        EXPECT_EQ(t.fluids, 4096);
        s.release(a);
        t.release(a);
        EXPECT_EQ(a.live_blocks(), 0u);
    }
}

TEST(Section, DirectStorageFallsBackToAPaletteWhenItFitsAgain) {
    SectionAllocator a;
    Section s;
    std::mt19937 rng(9);
    const auto states = some_states(600, rng);
    std::vector<BlockState> ref(Section::kVolume, kAir);
    for (u32 i = 0; i < Section::kVolume; ++i) s.set(a, i, ref[i] = states[i % 600]);
    EXPECT_EQ(s.bits, Section::kDirectBits);
    s.compact(a);
    EXPECT_EQ(s.bits, Section::kDirectBits);  // still 600 states
    for (u32 i = 0; i < Section::kVolume; ++i) s.set(a, i, ref[i] = states[i % 50]);
    expect_matches(s, ref);
    s.compact(a);
    EXPECT_EQ(s.bits, Section::bits_for(50));
    expect_matches(s, ref);
    s.release(a);
}

// ---------------------------------------------------------------------------- chunk map

TEST(ChunkMap, FindsWhatWasInsertedAcrossRegionBorders) {
    ChunkMap map;
    std::map<std::pair<i32, i32>, Chunk*> ref;
    std::vector<std::unique_ptr<Chunk>> own;
    std::mt19937 rng(1);
    const auto add = [&](i32 x, i32 z) {
        if (ref.count({x, z})) return;
        own.push_back(std::make_unique<Chunk>());
        own.back()->x = x;
        own.back()->z = z;
        map.insert(own.back().get());
        ref[{x, z}] = own.back().get();
    };
    for (i32 x = -40; x <= 40; ++x)
        for (i32 z = -3; z <= 3; ++z) add(x, z);  // crosses region borders at -33/-32, -1/0, 31/32
    for (int i = 0; i < 2000; ++i) add(static_cast<i32>(rng() % 4000) - 2000, static_cast<i32>(rng() % 4000) - 2000);
    add(1875000, -1875000);  // the edge of the world
    add(-1875000, 1874999);
    EXPECT_EQ(map.size(), ref.size());
    for (const auto& [k, c] : ref) ASSERT_EQ(map.find(k.first, k.second), c) << k.first << "," << k.second;
    for (int i = 0; i < 20000; ++i) {
        const i32 x = static_cast<i32>(rng() % 4200) - 2100, z = static_cast<i32>(rng() % 4200) - 2100;
        const auto it = ref.find({x, z});
        ASSERT_EQ(map.find(x, z), it == ref.end() ? nullptr : it->second);
    }
    usize seen = 0;
    map.for_each([&](Chunk& c) {
        ++seen;
        EXPECT_EQ(ref.at({c.x, c.z}), &c);
    });
    EXPECT_EQ(seen, ref.size());
    EXPECT_EQ(map.remove(0, 0), ref.at({0, 0}));
    EXPECT_EQ(map.find(0, 0), nullptr);
    EXPECT_EQ(map.remove(0, 0), nullptr);
    EXPECT_EQ(map.find(1, 0), ref.at({1, 0}));
}

// A region that holds no chunk and waits for none is given back, a few places of the table looked at whenever one is
// made: whoever goes across the world leaves no trail of them. (Kept, there would be 752 at the end of this way.)
TEST(ChunkMap, RegionsThatHoldNothingAreGivenBack) {
    constexpr i32 kView = 3, kFar = 6000;
    ChunkMap map;
    std::map<std::pair<i32, i32>, std::unique_ptr<Chunk>> here;
    usize most = 0;
    const auto look = [&](i32 at) {
        for (i32 x = at - 40; x <= at + 40; ++x)
            for (i32 z = -kView - 1; z <= kView + 1; ++z) {
                const auto it = here.find({x, z});
                ASSERT_EQ(map.find(x, z), it == here.end() ? nullptr : it->second.get()) << x << ", " << z;
                EXPECT_EQ(map.loading(x, z), x == at + kView + 1 && std::abs(z) <= kView) << x << ", " << z;
            }
    };
    for (i32 at = -kFar; at <= kFar; ++at) {
        // One step east: what was asked for ahead has come, the next column is asked for, the last one behind leaves.
        for (i32 z = -kView; z <= kView; ++z) {
            if (map.loading(at + kView, z)) {
                map.set_loading(at + kView, z, false);
                auto c = std::make_unique<Chunk>();
                c->x = at + kView, c->z = z;
                map.insert(c.get());
                here[{at + kView, z}] = std::move(c);
            }
            map.set_loading(at + kView + 1, z, true);
            const auto behind = here.find({at - kView - 1, z});
            if (behind == here.end()) continue;
            EXPECT_EQ(map.remove(at - kView - 1, z), behind->second.get());
            here.erase(behind);
        }
        most = std::max(most, map.regions());
        if (at % 23 == 0) look(at);
    }
    look(kFar);
    EXPECT_EQ(map.size(), here.size());
    EXPECT_EQ(map.loading_count(), usize{2 * kView + 1});
    // What it is in, and what was left since the table was last gone round: an eighth of its 64 places.
    EXPECT_LE(most, 16u);
    // Going back over the way finds none of them, and asking whether a chunk is on its way makes none.
    const usize regions = map.regions();
    for (i32 x = -kFar; x < kFar - 100; ++x) {
        ASSERT_EQ(map.find(x, 0), nullptr);
        ASSERT_FALSE(map.loading(x, 0));
        map.set_loading(x, 0, false);
    }
    EXPECT_EQ(map.regions(), regions);
}

// ---------------------------------------------------------------------------- wire

TEST(ChunkWire, SectionOfEveryWidthDecodesToTheSameBlocks) {
    std::mt19937 rng(77);
    // 1 -> single value; 2..16 -> 4 bits; 17..32 -> 5; ...; 129..256 -> 8; more -> 16 raw.
    const std::pair<usize, u32> cases[] = {{1, 0},  {2, 4},  {3, 4},  {4, 4},   {5, 4},   {9, 4},   {16, 4},   {17, 5},  {32, 5},
                                           {33, 6}, {64, 6}, {65, 7}, {128, 7}, {129, 8}, {256, 8}, {257, 16}, {900, 16}};
    for (const auto& [palette, wire_bits] : cases) {
        SectionAllocator a;
        const auto states = some_states(palette, rng);
        std::vector<BlockState> ref(Section::kVolume);
        for (u32 i = 0; i < Section::kVolume; ++i) ref[i] = states[i < palette ? i : rng() % palette];  // every state present
        Section s;
        s.assign(a, ref.data());

        std::vector<u8> buf(section_wire_size(s, 39) + 64);
        const u8* end = put_section(buf.data(), s, 39);
        ASSERT_EQ(static_cast<usize>(end - buf.data()), section_wire_size(s, 39)) << palette;

        proto::Reader r(buf.data(), static_cast<usize>(end - buf.data()));
        EXPECT_EQ(r.be16(), s.non_air);
        EXPECT_EQ(r.be16(), s.fluids);  // 26.x: fluid count
        const Container c = read_container(r, 4096, 9);
        EXPECT_EQ(c.bits, wire_bits) << palette << " states";
        if (wire_bits >= 4 && wire_bits <= 8) {
            EXPECT_EQ(c.palette.size(), palette);
        }
        ASSERT_EQ(c.values.size(), 4096u);
        for (u32 i = 0; i < 4096; ++i) ASSERT_EQ(c.values[i], ref[i]) << palette << " states, index " << i;
        const Container biomes = read_container(r, 4096, 9);
        EXPECT_EQ(biomes.bits, 0u);
        EXPECT_EQ(biomes.palette[0], 39u);
        EXPECT_TRUE(r.done());
        s.release(a);
    }
}

TEST(ChunkWire, SectionWrittenThroughSetIsTheSameOnTheWire) {
    // A palette built block by block has its states in a different slot order and may carry dead
    // slots; what the client decodes must not depend on that.
    std::mt19937 rng(8);
    for (usize palette : {3u, 6u, 20u, 70u, 200u}) {
        SectionAllocator a;
        const auto states = some_states(palette + 5, rng);
        std::vector<BlockState> ref(Section::kVolume, kAir);
        Section s;
        for (int n = 0; n < 20000; ++n) {
            const u32 i = rng() % Section::kVolume;
            s.set(a, i, ref[i] = states[rng() % states.size()]);
        }
        for (u32 i = 0; i < Section::kVolume; ++i)  // make five states disappear again
            if (std::find(states.end() - 5, states.end(), ref[i]) != states.end()) s.set(a, i, ref[i] = states[0]);
        std::vector<u8> buf(section_wire_size(s, 0) + 64);
        const u8* end = put_section(buf.data(), s, 0);
        proto::Reader r(buf.data(), static_cast<usize>(end - buf.data()));
        r.be16();
        r.be16();
        const Container c = read_container(r, 4096, 9);
        for (u32 i = 0; i < 4096; ++i) ASSERT_EQ(c.values[i], ref[i]);
        read_container(r, 4096, 9);
        EXPECT_TRUE(r.done());
        s.release(a);
    }
}

TEST(ChunkWire, FlatChunkPacketLayout) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    const std::span<const u8> frame = dim.frame(3, -2);

    // Frame: 3-byte length, then the packet id.
    proto::Reader r(frame.data(), frame.size());
    std::span<const u8> body;
    u32 consumed = 0;
    ASSERT_EQ(proto::frame_split(frame.data(), frame.data() + frame.size(), proto::kMaxFrame, body, consumed),
              proto::FrameStatus::Ok);
    EXPECT_EQ(consumed, frame.size());
    r = proto::Reader(body);
    EXPECT_EQ(r.varint(), proto::ids::play::cb::kLevelChunkWithLight);
    EXPECT_EQ(static_cast<i32>(r.be32()), 3);
    EXPECT_EQ(static_cast<i32>(r.be32()), -2);

    // Heightmaps: the three client types, each 37 longs of 9-bit entries. Top block is the grass at
    // y = -61, so every column reads -61 + 1 - (-64) = 4.
    ASSERT_EQ(r.varint(), 3u);
    std::set<u32> types;
    for (int i = 0; i < 3; ++i) {
        types.insert(r.varint());
        const auto longs = read_long_array(r);
        ASSERT_EQ(longs.size(), 37u);
        for (u32 col = 0; col < 256; ++col) ASSERT_EQ((longs[col / 7] >> ((col % 7) * 9)) & 511, 4u);
        EXPECT_EQ(longs[36] >> 36, 0u);
    }
    EXPECT_EQ(types, (std::set<u32>{1, 4, 5}));  // WORLD_SURFACE, MOTION_BLOCKING, MOTION_BLOCKING_NO_LEAVES

    const auto data = r.byte_array(1u << 21);
    proto::Reader d(data);
    for (u32 si = 0; si < 24; ++si) {
        const u32 non_air = d.be16(), fluids = d.be16();
        const Container c = read_container(d, 4096, 9);
        const Container b = read_container(d, 64, 4);
        EXPECT_EQ(b.palette[0], 39u);
        EXPECT_EQ(fluids, 0u);
        if (si != 0) {
            EXPECT_EQ(non_air, 0u);
            EXPECT_EQ(c.bits, 0u);
            EXPECT_EQ(c.palette[0], kAir);
            continue;
        }
        EXPECT_EQ(non_air, 4u * 256);
        EXPECT_EQ(c.bits, 4u);  // four states: vanilla's smallest block palette
        for (u32 i = 0; i < 4096; ++i) {
            const u32 y = i >> 8;
            const u32 want = y == 0 ? blk::kBedrock : y <= 2 ? blk::kDirt : y == 3 ? blk::kGrassBlock : blk::kAir;
            ASSERT_EQ(c.values[i], want) << i;
        }
    }
    EXPECT_TRUE(d.done());
    EXPECT_EQ(r.varint(), 0u);  // block entities

    // Light. 26 light sections, index 0 is the one below the world. What a vanilla server holds
    // for this chunk (traced through SkyLightEngine.propagateLightSources):
    //   sky    0: stored but never written -> "empty" bit          block  0..2: stored, never written
    //          1: 0 below the surface, 15 from y = -60 up
    //          2: 15 everywhere
    //          3+: not stored (no block within a section of them)
    EXPECT_EQ(read_bit_set(r), 0b110u);  // sky
    EXPECT_EQ(read_bit_set(r), 0u);      // block
    EXPECT_EQ(read_bit_set(r), 0b001u);  // empty sky
    EXPECT_EQ(read_bit_set(r), 0b111u);  // empty block
    ASSERT_EQ(r.varint(), 2u);
    const auto low = r.byte_array(2048), high = r.byte_array(2048);
    ASSERT_EQ(low.size(), 2048u);
    ASSERT_EQ(high.size(), 2048u);
    for (u32 i = 0; i < 4096; ++i) {  // nibble index y<<8 | z<<4 | x, low nibble first
        const u32 y = i >> 8;
        ASSERT_EQ((low[i >> 1] >> ((i & 1) * 4)) & 15, y >= 4 ? 15u : 0u) << i;
        ASSERT_EQ((high[i >> 1] >> ((i & 1) * 4)) & 15, 15u);
    }
    EXPECT_EQ(r.varint(), 0u);  // block light arrays
    EXPECT_TRUE(r.done());
}

TEST(ChunkWire, FrameIsCachedUntilTheChunkChanges) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
    const std::span<const u8> a = dim.frame(0, 0);
    const std::vector<u8> first(a.begin(), a.end());
    // A view of radius 0 needs the 3x3 around it lit and the 5x5 generated.
    EXPECT_EQ(dim.chunk_count(), 25u);
    EXPECT_EQ(dim.find(0, 0)->status, ChunkStatus::Lit);
    EXPECT_TRUE(dim.find(0, 0)->ticking);
    EXPECT_EQ(dim.find(1, 1)->status, ChunkStatus::Lit);
    EXPECT_FALSE(dim.find(1, 1)->ticking);
    EXPECT_EQ(dim.find(2, 2)->status, ChunkStatus::LightReady);
    EXPECT_EQ(dim.find(3, 0), nullptr);

    const std::span<const u8> b = dim.frame(0, 0);
    EXPECT_EQ(a.data(), b.data());  // same cached bytes, not re-encoded
    EXPECT_LT(a.size(), 600u);      // compressed: a flat chunk is a few hundred bytes

    ASSERT_TRUE(dim.set_block(5, -60, 5, blk::kStone));
    EXPECT_FALSE(dim.find(0, 0)->frame_valid);
    const std::span<const u8> c = dim.frame(0, 0);
    EXPECT_NE(std::vector<u8>(c.begin(), c.end()), first);
    ASSERT_TRUE(dim.set_block(5, -60, 5, kAir));
    dim.update_light();
    dim.end_tick();
    const std::span<const u8> e = dim.frame(0, 0);
    EXPECT_EQ(std::vector<u8>(e.begin(), e.end()), first);  // back to the original world: identical packet
}

namespace {

// What a chunk's packet says of its block entities (ClientboundLevelChunkPacketData.BlockEntityInfo): the type of each by
// its place, y << 8 | x << 4 | z - and the length of its tag, of those tag_of makes; 0 for one without.
struct Told {
    u32 type = 0, tag = 0;
};
std::map<u32, Told> block_entities_in(std::span<const u8> framed, i32 threshold) {
    std::map<u32, Told> told;
    std::span<const u8> body;
    u32 consumed = 0;
    EXPECT_EQ(proto::frame_split(framed.data(), framed.data() + framed.size(), proto::kMaxFrame, body, consumed),
              proto::FrameStatus::Ok);
    EXPECT_EQ(consumed, framed.size());
    if (threshold >= 0) {
        EXPECT_TRUE(proto::frame_inflate(body, threshold, body, proto::kMaxBody));
    }
    proto::Reader r(body);
    EXPECT_EQ(r.varint(), proto::ids::play::cb::kLevelChunkWithLight);
    r.be64();  // where it is
    for (u32 maps = r.varint(); maps && r.ok; --maps) {
        r.varint();
        read_long_array(r);
    }
    r.byte_array(1u << 21);  // its sections
    for (u32 n = r.varint(); n && r.ok; --n) {
        const u32 xz = r.u8v(), y = r.be16();
        Told& t = told[y << 8 | xz];
        t.type = r.varint();
        if (r.u8v() == 0) continue;  // TAG_End: it has none
        r.bytes(4);                  // the array's type and name
        const u32 values = r.be32();
        r.bytes(values);
        EXPECT_EQ(r.u8v(), 0);
        t.tag = values + 10;
    }
    for (u32 masks = 0; masks < 4; ++masks) read_bit_set(r);
    for (u32 kinds = 0; kinds < 2; ++kinds)
        for (u32 layers = r.varint(); layers && r.ok; --layers) EXPECT_EQ(r.byte_array(2048).size(), 2048u);
    EXPECT_TRUE(r.done());
    return told;
}
u32 with_tag(const std::map<u32, Told>& told, u32 len) {
    return static_cast<u32>(std::count_if(told.begin(), told.end(), [&](const auto& t) { return t.second.tag == len; }));
}

}  // namespace

// Three hundred signs written full from end to end are nearly three megabytes in their chunk's packet, and deflate to
// a few kilobytes: the client is sent every one of them.
TEST(ChunkWire, AChunkOfMoreThanAFrameHoldsGoesWhole) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
    dim.frame(0, 0);
    add_tagged(dim, 0, 300, 9000);
    const std::span<const u8> frame = dim.frame(0, 0);
    ASSERT_FALSE(frame.empty());
    EXPECT_LT(frame.size(), 100000u);
    const auto told = block_entities_in(frame, 256);
    EXPECT_EQ(told.size(), 300u);
    EXPECT_EQ(with_tag(told, 9000), 300u);
    EXPECT_FALSE(dim.find(0, 0)->frame_cut.any());
}

// What no frame holds however it is written goes without the longest of its tags; every block entity is there, and so is
// everything else of the chunk (block_entities_in reads it to its end).
TEST(ChunkWire, AChunkThatFitsNoFrameGoesWithoutItsLongestTags) {
    for (const i32 threshold : {256, proto::kNoCompression}) {
        std::mt19937 rng(3);
        FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, threshold);
        dim.frame(0, 0);
        add_tagged(dim, 0, 1, 700000, &rng);  // the giant, first of all
        add_tagged(dim, 1, 300, 9000, &rng);
        add_tagged(dim, 301, 50, 100, &rng);
        const auto told = block_entities_in(dim.frame(0, 0), threshold);
        EXPECT_EQ(told.size(), 351u);
        for (const auto& [place, t] : told) EXPECT_EQ(t.type, 7u) << place;
        EXPECT_EQ(with_tag(told, 700000), 0u);
        EXPECT_EQ(with_tag(told, 100), 50u);
        const u32 kept = with_tag(told, 9000);  // of one length: as many as there is room for, the first of them
        EXPECT_GT(kept, 225u);
        EXPECT_LT(kept, 233u);
        const Spot last = spot_of(kept), next = spot_of(kept + 1);  // (the giant is place 0)
        const auto tag_at = [&](Spot at) {
            return told.at(static_cast<u32>(at.y & 0xFFFF) << 8 | static_cast<u32>(at.x << 4 | at.z)).tag;
        };
        EXPECT_EQ(tag_at(last), 9000u);
        EXPECT_EQ(tag_at(next), 0u);
        // The chunk knows which those are: whoever is sent the frame is told them behind it (Game::owe_cut_tags).
        const Chunk& c = *dim.find(0, 0);
        ASSERT_TRUE(c.frame_cut.any());
        TagCut cut = c.frame_cut;
        for (u32 i = 0; i < c.block_entity_count; ++i) {
            const BlockEntityRef& be = c.block_entities[i];
            const u32 place = static_cast<u32>(static_cast<u16>(be.y)) << 8 | be.xz;
            EXPECT_EQ(cut.takes(c.block_entity_tags[i].len), told.at(place).tag != 0) << i;
        }
    }
}

// Beside a tag is whose doing it is, and what the game owes of it: that stays with the block entity while it stands, whatever
// it shows and whichever others go.
TEST(Dimension, ATagKnowsWhoseDoingItIs) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
    dim.frame(0, 0);
    dim.set_acting(77);
    add_tagged(dim, 0, 3, 40);
    dim.set_acting(0);
    const auto at = [&](u32 i) { return dim.shown_tag(spot_of(i).x, spot_of(i).y, spot_of(i).z); };
    EXPECT_EQ(at(3), nullptr);
    for (u32 i = 0; i < 3; ++i) {
        ASSERT_NE(at(i), nullptr);
        EXPECT_EQ(at(i)->by, 77u);
        EXPECT_EQ(at(i)->debt, 0u);
        EXPECT_TRUE(at(i)->changed);
        at(i)->debt = 10 + i;
        at(i)->changed = false;
    }
    const Spot last = spot_of(2), first = spot_of(0);
    dim.set_block_entity_tag(last.x, last.y, last.z, tag_of(50));  // (a hopper's doing, say)
    EXPECT_EQ(at(2)->by, 0u);
    EXPECT_EQ(at(2)->debt, 12u);
    EXPECT_TRUE(at(2)->changed);
    u32 data = 0;
    EXPECT_TRUE(dim.remove_block_entity(first.x, first.y, first.z, data));  // (the last of the list takes its place there)
    EXPECT_EQ(at(0), nullptr);
    EXPECT_EQ(at(1)->debt, 11u);
    EXPECT_EQ(at(2)->debt, 12u);
    EXPECT_EQ(at(2)->len, 50u);
    dim.set_block_entity_tag(last.x, last.y, last.z, {});
    EXPECT_EQ(at(2), nullptr);  // (it shows nothing any more)
}

// FriendlyByteBuf.readNbt of a client: 2 MiB as NbtAccounter counts them and 512 compounds and lists in one another, or it closes
// the connection. A block entity with such a tag is there without it.
TEST(ChunkWire, ATagThatNoClientReadsIsNotTold) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
    dim.frame(0, 0);
    const auto nested = [](u32 deep) {  // {"":{"":{...}}}
        std::vector<u8> tag{0x0A};
        for (u32 i = 1; i < deep; ++i) tag.insert(tag.end(), {0x0A, 0, 0});
        tag.insert(tag.end(), deep, 0);
        return tag;
    };
    const auto listed = [](u32 n) {  // {l:[{a:1b}, ...]}: a banner of so many layers, about
        std::vector<u8> tag{0x0A, 0x09, 0, 1, 'l', 0x0A, 0, 0, static_cast<u8>(n >> 8), static_cast<u8>(n)};
        for (u32 i = 0; i < n; ++i) tag.insert(tag.end(), {0x01, 0, 1, 'a', 1, 0});
        tag.push_back(0);
        return tag;
    };
    const std::vector<u8> nothing{0x0A, 0};
    const auto kept = [&](u32 i, const std::vector<u8>& tag) {
        const Spot at = spot_of(i);
        dim.add_block_entity(at.x, at.y, at.z, 7, i);
        dim.set_block_entity_tag(at.x, at.y, at.z, tag);
        const std::span<const u8> t = dim.block_entity_tag(at.x, at.y, at.z);
        return std::vector<u8>(t.begin(), t.end());
    };
    EXPECT_EQ(kept(0, nested(512)), nested(512));
    EXPECT_EQ(kept(1, nested(513)), nothing);
    EXPECT_EQ(kept(2, listed(5000)), listed(5000));
    EXPECT_EQ(kept(3, listed(40000)), nothing);
}

TEST(ChunkWire, LightUpdatePacketCarriesOnlyTheRequestedSections) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.frame(0, 0);
    base::ByteBuf out;
    write_light_update(out, proto::kNoCompression, *dim.find(0, 0), 0b010, 0b100);
    std::span<const u8> body;
    u32 consumed = 0;
    ASSERT_EQ(proto::frame_split(out.data, out.data + out.len, proto::kMaxFrame, body, consumed), proto::FrameStatus::Ok);
    proto::Reader r(body);
    EXPECT_EQ(r.varint(), proto::ids::play::cb::kLightUpdate);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(read_bit_set(r), 0b010u);  // sky: section 1 only
    EXPECT_EQ(read_bit_set(r), 0u);
    EXPECT_EQ(read_bit_set(r), 0u);
    EXPECT_EQ(read_bit_set(r), 0b100u);  // block: section 2, stored but empty
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.byte_array(2048).size(), 2048u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_TRUE(r.done());
}

TEST(Dimension, FlatGeneratorMatchesVanillaDefaults) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    EXPECT_EQ(gen.spawn_height(), -60);
    EXPECT_EQ(gen.sea_level(), -63);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    EXPECT_EQ(dim.min_y(), -64);
    EXPECT_EQ(dim.max_y(), 319);
    dim.load(-7, 12);
    for (i32 x : {-112, -97})
        for (i32 z : {192, 207}) {
            EXPECT_EQ(dim.block(x, -64, z), blk::kBedrock);
            EXPECT_EQ(dim.block(x, -63, z), blk::kDirt);
            EXPECT_EQ(dim.block(x, -62, z), blk::kDirt);
            EXPECT_EQ(dim.block(x, -61, z), blk::kGrassBlock);
            EXPECT_EQ(dim.block(x, -60, z), kAir);
            EXPECT_EQ(dim.block(x, 319, z), kAir);
            EXPECT_EQ(dim.block(x, 320, z), kAir);  // outside the build height
            EXPECT_EQ(dim.block(x, -65, z), kAir);
        }
    EXPECT_EQ(dim.block(0, -61, 0), kAir);  // chunk (0, 0) is not loaded
    const Chunk& c = *dim.find(-7, 12);
    EXPECT_EQ(c.sections[0].bits, 2);  // 4 states in 2 bits: 1 KiB instead of vanilla's 2
    EXPECT_EQ(c.sections[0].non_air, 1024);
    for (u32 si = 1; si < 24; ++si) EXPECT_TRUE(c.sections[si].uniform());
}

TEST(Dimension, AChunkReadAtOnceIsNoHoleInWhatIsAroundIt) {
    // Chunks leave the middle of a world that is there, and one of them is wanted at once (a command, a portal: ticking()), which
    // reads what it takes to light the three by three about it. What comes at the edge of that comes between chunks that never
    // left: nobody comes later to light it for, and it and all around it would stand still.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 z = -6; z <= 6; ++z)
        for (i32 x = -6; x <= 6; ++x) dim.request(x, z);
    for (u64 tick = 1; dim.chunk_count() < 13 * 13; ++tick) dim.pump(tick, 0);
    const auto still = [&] {  // (of those with two about them, who can tick)
        u32 n = 0;
        for (i32 z = -4; z <= 4; ++z)
            for (i32 x = -4; x <= 4; ++x) n += !dim.find(x, z)->ticking;
        return n;
    };
    ASSERT_EQ(still(), 0u);
    for (const i32 z : {0, -1, -2}) dim.unload(*dim.find(0, z));
    dim.ticking(0, 0);
    ASSERT_TRUE(dim.find(0, -2));
    EXPECT_EQ(dim.find(0, -2)->status, ChunkStatus::Lit);
    EXPECT_EQ(still(), 0u);
    // ...and one that is only read (load()).
    dim.unload(*dim.find(0, -3));
    dim.load(0, -3);
    EXPECT_EQ(dim.find(0, -3)->status, ChunkStatus::Lit);
    EXPECT_EQ(still(), 0u);
}

TEST(Dimension, HeightmapsFollowBlockChanges) {
    VoidGenerator gen;
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.frame(0, 0);
    Chunk& c = *dim.find(0, 0);
    std::mt19937 rng(21);
    const BlockState pool[] = {kAir,
                               kAir,
                               static_cast<BlockState>(blk::kStone),
                               static_cast<BlockState>(blk::kGlass),
                               static_cast<BlockState>(blk::kWater),
                               static_cast<BlockState>(blk::kOakLeaves),
                               static_cast<BlockState>(blk::kShortGrass),
                               static_cast<BlockState>(blk::kCaveAir)};
    // Brute force: highest y in the column whose state has the flag pattern, +1, relative to min_y.
    const auto expect = [&](u32 x, u32 z, u32 mask, u32 want) {
        for (i32 y = dim.max_y(); y >= dim.min_y(); --y)
            if ((flags_of(dim.block(static_cast<i32>(x), y, static_cast<i32>(z))) & mask) == want)
                return static_cast<u32>(y + 1 - dim.min_y());
        return 0u;
    };
    for (int round = 0; round < 40; ++round) {
        for (int n = 0; n < 60; ++n) {
            const i32 x = static_cast<i32>(rng() % 4), z = static_cast<i32>(rng() % 4);
            const i32 y = (rng() % 3 == 0) ? static_cast<i32>(rng() % 384) - 64 : static_cast<i32>(rng() % 12) + 60;
            dim.set_block(x, y, z, pool[rng() % std::size(pool)]);
        }
        for (u32 x = 0; x < 4; ++x)
            for (u32 z = 0; z < 4; ++z) {
                const u32 i = x + z * 16;
                ASSERT_EQ(c.world_surface.get(i), expect(x, z, state::kIsAir, 0)) << round;
                ASSERT_EQ(c.motion_blocking.get(i), expect(x, z, state::kMotionBlocking, state::kMotionBlocking)) << round;
                ASSERT_EQ(c.motion_blocking_no_leaves.get(i),
                          expect(x, z, state::kMotionBlockingNoLeaves, state::kMotionBlockingNoLeaves))
                    << round;
            }
        dim.update_light();
        dim.end_tick();
    }
    // The predicates really differ: leaves block motion but not in the NO_LEAVES map, grass blocks neither.
    EXPECT_TRUE(flags_of(blk::kOakLeaves) & state::kMotionBlocking);
    EXPECT_FALSE(flags_of(blk::kOakLeaves) & state::kMotionBlockingNoLeaves);
    EXPECT_FALSE(flags_of(blk::kShortGrass) & state::kMotionBlocking);
    EXPECT_TRUE(flags_of(blk::kWater) & state::kMotionBlocking);  // fluids count
    EXPECT_TRUE(is_air(blk::kCaveAir));
}

// What derive() makes of the blocks of a chunk that is read or generated is what every change of a block has kept, one after
// another, by other code: the heights, the lowest block of a column that the sky shines on, the blocks with random ticks.
TEST(Dimension, WhatIsDerivedIsWhatWasKept) {
    VoidGenerator gen;
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.frame(0, 0);
    Chunk& c = *dim.find(0, 0);
    std::mt19937 rng(8);
    // (Air of two kinds, what shuts out the sky by its light or by its shape, what grows, what dies and what it spreads to.)
    const BlockState pool[] = {kAir,
                               kAir,
                               kAir,
                               static_cast<BlockState>(blk::kCaveAir),
                               static_cast<BlockState>(blk::kStone),
                               static_cast<BlockState>(blk::kGlass),
                               static_cast<BlockState>(blk::kWater),
                               static_cast<BlockState>(blk::kOakLeaves),
                               static_cast<BlockState>(blk::kGrassBlock),
                               static_cast<BlockState>(blk::kDirt),
                               static_cast<BlockState>(blk::kMycelium),
                               static_cast<BlockState>(blk::kCrimsonNylium),
                               static_cast<BlockState>(blk::kNetherrack),
                               static_cast<BlockState>(blk::kWheat)};
    u32 counted = 0, lit = 0;
    for (int round = 0; round < 60; ++round) {
        // A layer from side to side, some blocks here and there, some of a shape.
        const i32 floor = static_cast<i32>(rng() % 384) - 64;
        const BlockState of = pool[rng() % std::size(pool)];
        for (i32 i = 0; i < 256 && round % 3 == 0; ++i) dim.set_block(i & 15, floor, i >> 4, of);
        for (int n = 0; n < 150; ++n) {
            const i32 y = rng() % 2 ? floor + static_cast<i32>(rng() % 5) - 2 : static_cast<i32>(rng() % 384) - 64;
            const BlockState slab = static_cast<BlockState>(blk::kStoneSlab + rng() % 6);
            if (y < -64 || y >= 320) continue;
            dim.set_block(static_cast<i32>(rng() % 16), y, static_cast<i32>(rng() % 16),
                          rng() % 6 ? pool[rng() % std::size(pool)] : slab);
        }
        dim.update_light();
        dim.end_tick();
        const auto columns = [&] {
            std::vector<u32> v;
            for (const auto* map : {&c.world_surface, &c.motion_blocking, &c.motion_blocking_no_leaves, &c.sky_sources})
                for (u32 i = 0; i < 256; ++i) v.push_back(map->get(i));
            return v;
        };
        const auto ticks = [&] {
            std::vector<u32> v = {c.ticking_sections, c.always_sections, c.dying_sections, c.target_sections, c.filled_sections};
            for (u32 si = 0; si < c.sections_count; ++si)
                v.insert(v.end(), {c.random[si].always, c.random[si].dying, c.random[si].targets});
            return v;
        };
        const auto kept = columns(), kept_ticks = ticks();
        derive(c, dim.layout());
        ASSERT_EQ(columns(), kept) << "round " << round;
        ASSERT_EQ(ticks(), kept_ticks) << "round " << round;
        for (u32 si = 0; si < c.sections_count; ++si) counted += c.random[si].dying != 0;
        for (u32 i = 0; i < 256; ++i) lit += c.sky_sources.get(i) < c.world_surface.get(i);
    }
    EXPECT_GT(counted, 100u);  // (there was something to count, and columns whose highest block lets the sky through)
    EXPECT_GT(lit, 1000u);
}

// A chunk has room for a block entity in each of its blocks, and finds each however many came and went before
// (Dimension::block_entity: past a few of them by a table that is kept in step).
TEST(Dimension, BlockEntitiesAreFoundHoweverManyComeAndGo) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256);
    dim.frame(0, 0);
    constexpr u32 kBlocks = 24 * 4096;
    const auto at = [](u32 block) {
        return Spot{static_cast<i32>(block & 15), static_cast<i32>(block >> 8) - 64, static_cast<i32>(block >> 4 & 15)};
    };
    std::vector<u32> there(kBlocks, ~0u);  // what each block has, ~0: none
    u32 count = 0, data = 0;
    const auto toggle = [&](u32 block) {
        const Spot p = at(block);
        if (there[block] == ~0u) {
            dim.add_block_entity(p.x, p.y, p.z, 7, there[block] = data++);
            ++count;
        } else {
            u32 had = ~0u;
            ASSERT_TRUE(dim.remove_block_entity(p.x, p.y, p.z, had));
            ASSERT_EQ(had, there[block]);
            there[block] = ~0u;
            --count;
        }
    };
    const auto check = [&] {
        ASSERT_EQ(dim.find(0, 0)->block_entity_count, count);
        for (u32 block = 0; block < kBlocks; ++block) {
            const Spot p = at(block);
            const BlockEntityRef* ref = dim.block_entity(p.x, p.y, p.z);
            ASSERT_EQ(ref ? ref->data : ~0u, there[block]) << block;
        }
    };
    std::mt19937 rng(17);
    for (u32 i = 0; i < 3000; ++i) toggle(rng() % 400);  // a small crowd that turns over often
    check();
    for (u32 i = 0; i < 40000; ++i) toggle(i * 2 + 1000);  // (more than 32 768, which stopped the server)
    check();
    for (u32 i = 0; i < 60000; ++i) toggle(rng() % kBlocks);
    check();
    for (u32 block = 0; block < kBlocks; ++block)
        if (there[block] != ~0u && rng() % 8) toggle(block);
    check();
}

TEST(Dimension, BlockChangesAreSortedGroupedAndDeduplicated) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.frame(0, 0);
    dim.frame(1, 0);
    EXPECT_FALSE(dim.set_block(40, -60, 0, blk::kStone));  // chunk (2, 0) exists but is not ticking
    EXPECT_FALSE(dim.set_block(0, 320, 0, blk::kStone));   // above the build height
    EXPECT_FALSE(dim.set_block(0, -65, 0, blk::kStone));
    EXPECT_FALSE(dim.set_block(0, -61, 0, blk::kGrassBlock));  // already that state
    EXPECT_FALSE(dim.set_block(0, 100, 0, kAir));
    EXPECT_TRUE(dim.set_block(17, -60, 3, blk::kStone));
    EXPECT_TRUE(dim.set_block(2, -60, 3, blk::kStone));
    EXPECT_TRUE(dim.set_block(2, -60, 3, blk::kDirt));  // same position twice in one tick
    EXPECT_TRUE(dim.set_block(2, 100, 3, blk::kStone));
    const auto& ch = dim.block_changes();
    ASSERT_EQ(ch.size(), 3u);
    EXPECT_EQ(ch[0].chunk, dim.find(0, 0));
    EXPECT_EQ(ch[0].section, 0);
    EXPECT_EQ(ch[0].pos, (2 << 8) | (3 << 4) | 4);  // x<<8 | z<<4 | y, y = -60 & 15
    EXPECT_EQ(ch[1].chunk, dim.find(0, 0));
    EXPECT_EQ(ch[1].section, 10);
    EXPECT_EQ(ch[2].chunk, dim.find(1, 0));
    dim.update_light();
    dim.end_tick();
    EXPECT_TRUE(dim.block_changes().empty());
    EXPECT_TRUE(dim.find(0, 0)->modified);
}

TEST(Blocks, WhatAChangeAndATickAskOfAState) {
    namespace st = state;
    const auto hooks = [](u32 s) { return st::kHooks[s] & ~st::kFallThrough; };
    // Plain blocks have no hook; the ported classes have exactly theirs.
    EXPECT_EQ(hooks(blk::kStone), 0);
    EXPECT_EQ(hooks(kAir), 0);
    EXPECT_EQ(hooks(blk::kSand), st::kHookShape | st::kHookPlace | st::kHookTick);
    EXPECT_EQ(hooks(blk::kWhiteConcretePowder), st::kHookShape | st::kHookPlace | st::kHookTick);
    EXPECT_EQ(hooks(blk::kTorch), st::kHookShape);
    EXPECT_EQ(hooks(blk::kWallTorch), st::kHookShape);
    EXPECT_EQ(hooks(blk::kRedstoneLamp), st::kHookNeighbor | st::kHookTick);
    EXPECT_EQ(hooks(blk::kTnt), st::kHookNeighbor | st::kHookPlace);
    // (affectNeighborsAfterRemoval: a comparator that read it hears that it is gone)
    EXPECT_EQ(hooks(blk::kChest), st::kHookShape | st::kHookTick | st::kHookRemoved);
    EXPECT_EQ(hooks(blk::kGrassBlock), st::kHookShape);
    EXPECT_EQ(hooks(blk::kPodzol), st::kHookShape);
    EXPECT_EQ(hooks(blk::kAmethystCluster), st::kHookShape);
    // LiquidBlock: its fluid asks for a tick when it is placed, when a block beside it changes
    // and when a neighbour's shape does (its block tick is the bubble column's: there is none).
    EXPECT_EQ(hooks(blk::kWater), st::kHookShape | st::kHookNeighbor | st::kHookPlace | st::kHookTick);
    EXPECT_EQ(hooks(blk::kLava), hooks(blk::kWater));
    // A lever goes with what it is on, and one that was on tells what it powered.
    EXPECT_EQ(hooks(blk::kLever), st::kHookShape | st::kHookRemoved);
    // A class that is not ported has none, whatever vanilla's does (an enchanting table).
    EXPECT_EQ(hooks(blk::kEnchantingTable), 0);
    // Lava ticks at random - it sets fire to what burns - whatever stands around it; water does not. Fire and soul
    // fire: placed, shaped by what is beside them, and of the two only fire has a tick (it asks for it itself).
    EXPECT_TRUE(flags_of(blk::kLava) & st::kRandomTicks);
    EXPECT_EQ(st::kRandom[blk::kLava] & (st::kRandomTick | st::kRandomAlways), st::kRandomTick | st::kRandomAlways);
    EXPECT_EQ(st::kRandom[blk::kWater] & st::kRandomTick, 0);
    EXPECT_EQ(hooks(blk::kFire), st::kHookShape | st::kHookPlace | st::kHookTick);
    EXPECT_EQ(hooks(blk::kSoulFire), st::kHookShape | st::kHookPlace);
    EXPECT_EQ(hooks(blk::kSculkCatalyst), st::kHookTick);
    // What a block is to a fire: FireBlock.bootStrap's two numbers - how readily fire takes beside it, how readily
    // it burns away - whether lava lights it, and the tags a fire asks of what it stands on. By hand, from the jar.
    namespace fire = proto::gen::fire;
    const auto burns = [](u32 s) { return fire::kOdds[world::block_of(static_cast<BlockState>(s))]; };
    EXPECT_EQ(burns(blk::kOakPlanks).ignite, 5);
    EXPECT_EQ(burns(blk::kOakPlanks).burn, 20);
    EXPECT_EQ(burns(blk::kWhiteWool).ignite, 30);
    EXPECT_EQ(burns(blk::kWhiteWool).burn, 60);
    EXPECT_EQ(burns(blk::kTnt).ignite, 15);
    EXPECT_EQ(burns(blk::kTnt).burn, 100);
    EXPECT_EQ(burns(blk::kCoalBlock).burn, 5);
    EXPECT_EQ(burns(blk::kStone).ignite + burns(blk::kStone).burn, 0);
    EXPECT_TRUE(burns(blk::kOakPlanks).flags & fire::kIgnitedByLava);
    EXPECT_FALSE(burns(blk::kStone).flags & fire::kIgnitedByLava);
    EXPECT_TRUE(burns(blk::kSoulSand).flags & burns(blk::kSoulSoil).flags & fire::kSoulBase);
    EXPECT_FALSE(burns(blk::kNetherrack).flags & fire::kSoulBase);
    // (What a fire does not go out on is its dimension type's own tag: in the end bedrock is of it as well.)
    namespace kind = proto::reg::dimension_type;
    for (const u32 type : {kind::kOverworld, kind::kTheNether, kind::kTheEnd}) {
        const u8 infiniburn = fire::kInfiniburn[proto::gen::dimension::kTypes[type].infiniburn];
        EXPECT_TRUE(burns(blk::kNetherrack).flags & burns(blk::kMagmaBlock).flags & infiniburn) << type;
        EXPECT_EQ((burns(blk::kBedrock).flags & infiniburn) != 0, type == kind::kTheEnd) << type;
        EXPECT_FALSE((burns(blk::kStone).flags | burns(blk::kEndStone).flags) & infiniburn) << type;
    }
    EXPECT_TRUE(burns(blk::kStone).flags & fire::kStopsLavaFire);  // (#blocks_motion)
    EXPECT_FALSE(burns(blk::kFire).flags & fire::kStopsLavaFire);
    // FallingBlock.isFree: air, a liquid, fire, what can be replaced.
    EXPECT_TRUE(st::kHooks[kAir] & st::kFallThrough);
    EXPECT_TRUE(st::kHooks[blk::kWater] & st::kFallThrough);
    EXPECT_TRUE(st::kHooks[blk::kFire] & st::kFallThrough);
    EXPECT_TRUE(st::kHooks[blk::kShortGrass] & st::kFallThrough);
    EXPECT_FALSE(st::kHooks[blk::kStone] & st::kFallThrough);
    EXPECT_FALSE(st::kHooks[blk::kTorch] & st::kFallThrough);

    // Random ticks: who ticks, and what each state is to the grass under it.
    const BlockInfo& grass = block_info_of(blk::kGrassBlock);
    EXPECT_EQ(st::kRandom[grass.alt[0]] & (st::kRandomTick | st::kRandomAlways | st::kSpreader), st::kRandomTick | st::kSpreader);
    EXPECT_EQ(st::kRandom[grass.alt[1]] & (st::kRandomTick | st::kSpreader), st::kRandomTick | st::kSpreader);
    EXPECT_EQ(grass.alt[2], blk::kDirt);
    EXPECT_TRUE(st::kRandom[blk::kDirt] & st::kSoil);
    EXPECT_FALSE(st::kRandom[blk::kCoarseDirt] & st::kSoil);
    EXPECT_EQ(st::kRandom[blk::kWarpedNylium] & (st::kRandomTick | st::kNylium), st::kRandomTick | st::kNylium);
    EXPECT_EQ(st::kRandom[blk::kCopperBlock] & (st::kRandomTick | st::kRandomAlways), st::kRandomTick | st::kRandomAlways);
    EXPECT_EQ(st::kRandom[blk::kOxidizedCopper] & st::kRandomTick, 0);  // nothing comes after it
    EXPECT_EQ(st::kRandom[blk::kWaxedCopperBlock] & st::kRandomTick, 0);
    EXPECT_TRUE(st::kRandom[blk::kBuddingAmethyst] & st::kRandomAlways);
    EXPECT_EQ(st::kRandom[blk::kIce] & (st::kRandomTick | st::kRandomAlways), st::kRandomTick | st::kRandomAlways);  // it melts
    EXPECT_EQ(st::kRandom[blk::kFrostedIce] & st::kRandomTick, 0);  // FrostedIceBlock.isRandomlyTicking: its ticks are scheduled
    EXPECT_TRUE(flags_of(blk::kIce) & st::kRandomTicks);
    const u32 over = st::kSmothers | st::kNoSpread | st::kSmothersNylium;
    EXPECT_EQ(st::kRandom[kAir] & over, 0);
    EXPECT_EQ(st::kRandom[blk::kGlass] & over, 0);
    EXPECT_EQ(st::kRandom[blk::kTorch] & over, 0);
    EXPECT_EQ(st::kRandom[blk::kStone] & over, over);
    // A source of water drowns grass and keeps it from spreading there; nylium does not mind.
    EXPECT_EQ(st::kRandom[blk::kWater] & over, st::kSmothers | st::kNoSpread);
    EXPECT_EQ(st::kRandom[blk::kWater + 3] & over, st::kNoSpread);  // flowing, not full: grass lives, nothing spreads
    // One layer of snow keeps grass alive; more does not. (Nylium dies under either.)
    const u32 snow = block_info_of(blk::kSnow).first_state;
    EXPECT_EQ(st::kRandom[snow] & over, st::kSmothersNylium);
    EXPECT_EQ(st::kRandom[snow + 1] & over, over);
    // Whole faces: what a torch stands on and hangs from.
    EXPECT_EQ(st::kSturdyFull[blk::kStone], 63);
    EXPECT_EQ(st::kSturdyFull[kAir], 0);
    EXPECT_TRUE(face_sturdy_center(blk::kStone, kUp));
    EXPECT_TRUE(face_sturdy_center(blk::kOakFence, kUp));  // a post holds a torch...
    EXPECT_FALSE(face_sturdy(blk::kOakFence, kUp));        // ...without having a whole face
    EXPECT_FALSE(face_sturdy(blk::kOakFence, kNorth));
    EXPECT_TRUE(face_sturdy(blk::kOakSlab, kDown));  // a bottom slab: its underside only
    EXPECT_FALSE(face_sturdy(blk::kOakSlab, kUp));
    EXPECT_FALSE(face_sturdy(blk::kOakSlab, kEast));
    // Copper's ages, of the whole family: what one that weathers looks at.
    EXPECT_EQ(block_info_of(blk::kCopperBlock).weather, 1);
    EXPECT_EQ(block_info_of(blk::kOxidizedCopper).weather, 4);
    EXPECT_EQ(block_info_of(blk::kWeatheredCutCopperStairs).weather, 3);
    EXPECT_EQ(block_info_of(blk::kWaxedCopperBlock).weather, 0);
    EXPECT_EQ(block_info_of(blk::kCopperBlock).next_stage, blk::kExposedCopper);
    EXPECT_EQ(block_info_of(blk::kOxidizedCopper).next_stage, 0);
    // ...and what weathers with a shape keeps it: the next block's states lie as its own do.
    EXPECT_EQ(block_info_of(blk::kCutCopperStairs).next_stage, block_info_of(blk::kExposedCutCopperStairs).first_state);
    EXPECT_EQ(block_info_of(blk::kWaxedCutCopperStairs).next_stage, 0);
    // Both ways round (lightning takes a stage back - WeatheringCopper.getPrevious -, and starts from what has wax on too):
    // fifteen families of four, of which three have weathered from another, and each of the sixty has its own with wax.
    EXPECT_EQ(weathered_from(block_of(blk::kExposedCopper)), blk::kCopperBlock);
    EXPECT_EQ(weathered_from(block_of(blk::kCopperBlock)), 0u);
    EXPECT_EQ(weathered_from(block_of(blk::kExposedCutCopperStairs)), block_info_of(blk::kCutCopperStairs).first_state);
    EXPECT_EQ(weathered_from(block_of(blk::kWaxedExposedCopper)), 0u);
    EXPECT_TRUE(has_wax_on(block_of(blk::kWaxedCopperBlock)));
    EXPECT_FALSE(has_wax_on(block_of(blk::kCopperBlock)));
    EXPECT_FALSE(has_wax_on(block_of(blk::kStone)));
    EXPECT_EQ(weathered_from(block_of(blk::kStone)), 0u);
    u32 from = 0, waxed = 0;
    for (u32 b = 0; b < st::kBlockCount; ++b) {
        if (const u32 back = weathered_from(b)) {
            ++from;
            EXPECT_EQ(block_info(b).weather, block_info_of(static_cast<BlockState>(back)).weather + 1) << block_name(b);
            EXPECT_EQ(block_info(b).state_count, block_info_of(static_cast<BlockState>(back)).state_count) << block_name(b);
        }
        waxed += has_wax_on(b);
        EXPECT_FALSE(has_wax_on(b) && block_info(b).weather) << block_name(b);
    }
    EXPECT_EQ(from, 45u);
    EXPECT_EQ(waxed, 60u);
    EXPECT_EQ(st::kRandom[blk::kCutCopperStairs] & (st::kRandomTick | st::kRandomAlways), st::kRandomTick | st::kRandomAlways);
    EXPECT_EQ(st::kRandom[blk::kOxidizedCutCopperStairs] & st::kRandomTick, 0);
    // A block whose updateShape only asks for the tick of the water in it has a shape hook while
    // it holds water, and none dry; one whose shape is its neighbours' doing always has.
    EXPECT_EQ(st::kHooks[blk::kOakSlab] & st::kHookShape, 0);
    EXPECT_EQ(st::kHooks[blk::kIronChain] & st::kHookShape, 0);
    EXPECT_NE(st::kHooks[blk::kOakSlab - block_info_of(blk::kOakSlab).wet_stride] & st::kHookShape, 0);
    EXPECT_NE(st::kHooks[blk::kIronChain - block_info_of(blk::kIronChain).wet_stride] & st::kHookShape, 0);
    // The sponge looks for water when it is placed and when a block beside it changes.
    EXPECT_EQ(hooks(blk::kSponge), st::kHookNeighbor | st::kHookPlace);
    EXPECT_EQ(hooks(blk::kWetSponge), st::kHookPlace);
    for (const u32 s :
         {blk::kOakStairs, blk::kOakFence, blk::kGlassPane, blk::kCobblestoneWall, blk::kLantern, blk::kRedMushroomBlock})
        EXPECT_TRUE(st::kHooks[s] & st::kHookShape) << s;
    EXPECT_TRUE(holds_water(blk::kWater));
    EXPECT_TRUE(holds_water_source(blk::kWater));
    EXPECT_TRUE(holds_water(blk::kWater + 3));
    EXPECT_FALSE(holds_water_source(blk::kWater + 3));
    EXPECT_FALSE(holds_water(blk::kLava));
    EXPECT_FALSE(holds_water(kAir));
}

TEST(Blocks, WhatAPlantStandsOn) {
    // VegetationBlock.mayPlaceOn, as tables: the plant's bit in the state below it.
    const auto stands = [](BlockState plant, BlockState below) {
        return (state::kSupport[below] & block_info_of(plant).alt[0]) != 0;
    };
    for (const BlockState flower : {blk::kPoppy, blk::kShortGrass, blk::kPinkPetals, blk::kFireflyBush}) {
        EXPECT_TRUE(stands(flower, blk::kGrassBlock)) << flower;  // #supports_vegetation
        EXPECT_TRUE(stands(flower, blk::kDirt)) << flower;
        EXPECT_TRUE(stands(flower, blk::kFarmland)) << flower;
        EXPECT_FALSE(stands(flower, blk::kStone)) << flower;
        EXPECT_FALSE(stands(flower, blk::kSand)) << flower;
        EXPECT_FALSE(stands(flower, kAir)) << flower;
    }
    EXPECT_TRUE(stands(blk::kDeadBush, blk::kSand));  // #supports_dry_vegetation: sand, terracotta, soil
    EXPECT_TRUE(stands(blk::kDeadBush, blk::kTerracotta));
    EXPECT_TRUE(stands(blk::kShortDryGrass, blk::kGrassBlock));
    EXPECT_FALSE(stands(blk::kDeadBush, blk::kStone));
    EXPECT_TRUE(stands(blk::kAzalea, blk::kClay));
    EXPECT_FALSE(stands(blk::kPoppy, blk::kClay));
    EXPECT_TRUE(stands(blk::kCrimsonFungus, blk::kWarpedNylium));  // the tag its block names
    EXPECT_TRUE(stands(blk::kWarpedRoots, blk::kSoulSoil));
    EXPECT_TRUE(stands(blk::kNetherSprouts, blk::kCrimsonNylium));
    EXPECT_FALSE(stands(blk::kCrimsonFungus, blk::kNetherrack));
    EXPECT_FALSE(stands(blk::kPoppy, blk::kWarpedNylium));
    // The two that ask for a face: a cactus flower for one that holds a centre (or a cactus), leaf litter for a whole one.
    EXPECT_TRUE(stands(blk::kCactusFlower, blk::kCactus));
    EXPECT_TRUE(stands(blk::kCactusFlower, blk::kStone));
    EXPECT_FALSE(stands(blk::kCactusFlower, blk::kTorch));
    EXPECT_TRUE(stands(blk::kLeafLitter, blk::kStone));
    EXPECT_TRUE(stands(blk::kLeafLitter, blk::kGlass));
    EXPECT_FALSE(stands(blk::kLeafLitter, blk::kCactus));
    EXPECT_FALSE(stands(blk::kLeafLitter, blk::kLeafLitter));
    EXPECT_FALSE(stands(blk::kLeafLitter, kAir));
}

TEST(Blocks, GeneratedTablesAgreeWithEachOther) {
    EXPECT_TRUE(is_air(kAir));
    EXPECT_TRUE(is_air(blk::kVoidAir));
    EXPECT_FALSE(is_air(blk::kStone));
    EXPECT_EQ(opacity(kAir), 1u);  // light always loses a level per block
    EXPECT_EQ(dampening(kAir), 0u);
    EXPECT_EQ(opacity(blk::kStone), 15u);
    EXPECT_EQ(emission(blk::kGlowstone), 15u);
    EXPECT_EQ(dampening(blk::kGlass), 0u);
    EXPECT_TRUE(flags_of(blk::kWater) & state::kHasFluid);
    EXPECT_TRUE(is_replaceable(blk::kWater));
    EXPECT_FALSE(is_replaceable(blk::kStone));
    // A full cube without a shape of its own never occludes by shape; a bottom slab closes its
    // bottom face and half of each side.
    EXPECT_TRUE(has_empty_shape(blk::kStone));
    EXPECT_FALSE(has_empty_shape(blk::kOakSlab));
    EXPECT_TRUE(shape_occludes(kAir, blk::kOakSlab, kUp));     // entering a bottom slab from below
    EXPECT_FALSE(shape_occludes(kAir, blk::kOakSlab, kDown));  // from above: its top half is open
    EXPECT_FALSE(shape_occludes(kAir, kAir, kNorth));
    for (u32 b = 0; b < state::kBlockCount; ++b) {
        const BlockInfo& info = block_info(b);
        ASSERT_EQ(block_of(info.default_state), b);
        ASSERT_EQ(block_of(info.first_state), b);
        ASSERT_EQ(block_of(static_cast<BlockState>(info.first_state + info.state_count - 1)), b);
        ASSERT_LT(info.item, item_count());
        const u32 kind = info.flags & block_flag::kPlaceMask;
        if (kind == block_flag::kPlaceNone) continue;
        if (kind == block_flag::kPlaceTorch || kind == block_flag::kPlaceRedstoneTorch || kind == block_flag::kPlaceSign ||
            kind == block_flag::kPlaceHangingSign) {
            // A torch and its wall block share an item, which places either (StandingAndWallBlockItem);
            // so do a sign's two blocks, and a hanging sign's (HangingSignItem).
            const ItemInfo& item = item_info(info.item);
            ASSERT_TRUE(item.flags & item_flag::kStandingAndWall) << block_name(b);
            ASSERT_EQ(info.alt[0], block_info(item.block).default_state) << block_name(b);
            ASSERT_TRUE(block_of(info.alt[0]) == b || block_of(info.alt[1]) == b) << block_name(b);
            // facing: four walls - of a sign with and without water in it, of a redstone torch lit and not
            ASSERT_EQ(block_info_of(info.alt[1]).state_count, kind == block_flag::kPlaceTorch ? 4u : 8u) << block_name(b);
        } else if (kind == block_flag::kPlaceCoralFan) {
            // A coral fan and its wall fan share an item too; both have water in them first, and what each dies
            // into - the dead have none - has the states it has.
            const ItemInfo& item = item_info(info.item);
            ASSERT_TRUE(item.flags & item_flag::kStandingAndWall) << block_name(b);
            ASSERT_EQ(info.alt[0], block_info(item.block).first_state) << block_name(b);
            ASSERT_TRUE(block_of(info.alt[0]) == b || block_of(info.alt[1]) == b) << block_name(b);
            ASSERT_EQ(block_info_of(info.alt[0]).state_count, 2u) << block_name(b);
            ASSERT_EQ(block_info_of(info.alt[1]).state_count, 8u) << block_name(b);
            if (info.alt[2]) {
                ASSERT_EQ(block_info_of(info.alt[2]).state_count, info.state_count) << block_name(b);
            }
        } else if (kind == block_flag::kPlaceHead || kind == block_flag::kPlaceBanner) {
            // A head and its wall block share an item, and so do a banner's two: the standing block's first
            // state and the wall block's - sixteen turns (a head's with and without a signal), four walls.
            const ItemInfo& item = item_info(info.item);
            ASSERT_TRUE(item.flags & item_flag::kStandingAndWall) << block_name(b);
            ASSERT_EQ(info.alt[0], block_info(item.block).first_state) << block_name(b);
            ASSERT_TRUE(block_of(info.alt[0]) == b || block_of(info.alt[1]) == b) << block_name(b);
            const bool head = kind == block_flag::kPlaceHead;
            ASSERT_EQ(block_info_of(info.alt[0]).state_count, head ? 32u : 16u) << block_name(b);
            ASSERT_EQ(block_info_of(info.alt[1]).state_count, head ? 8u : 4u) << block_name(b);
        } else {
            // Placeable: its item is a plain block item that places exactly this block - or, of a block of
            // two halves, one that clears the block above first (DoubleHighBlockItem); powder snow's is its bucket
            // (SolidBucketItem).
            // (A cauldron with something in it has the empty one's item - Items.CAULDRON is registered for the four -
            // which places the empty one: a command sets the others.)
            if (info.kind == proto::gen::block_kind::kCauldron && item_info(info.item).block != b) {
                ASSERT_EQ(block_info(item_info(info.item).block).kind, proto::gen::block_kind::kCauldron) << block_name(b);
                continue;
            }
            ASSERT_EQ(item_info(info.item).block, b) << block_name(b);
            ASSERT_TRUE((item_info(info.item).flags & (item_flag::kPlainBlockItem | item_flag::kDoubleHigh)) ||
                        (item_info(info.item).kind == proto::gen::item_kind::kSolidBucket &&
                         info.kind == proto::gen::block_kind::kPowderSnow) ||
                        (item_info(info.item).kind == proto::gen::item_kind::kPlaceOnWater &&
                         (info.kind == proto::gen::block_kind::kLilyPad || info.kind == proto::gen::block_kind::kFrogspawn)) ||
                        (item_info(info.item).kind == proto::gen::item_kind::kScaffolding &&
                         info.kind == proto::gen::block_kind::kScaffolding))
                << block_name(b);
            if (item_info(info.item).flags & item_flag::kDoubleHigh) {
                ASSERT_TRUE(kind == block_flag::kPlaceDoor || kind == block_flag::kPlaceDoublePlant ||
                            kind == block_flag::kPlaceDripleaf)
                    << block_name(b);
            }
        }
        // (A block of a game master is placed only of a class that is ported, by a game master: Game::game_master.)
        if (info.flags & block_flag::kGameMaster) {
            ASSERT_TRUE(info.kind == proto::gen::block_kind::kJigsaw || info.kind == proto::gen::block_kind::kStructureBlock ||
                        info.kind == proto::gen::block_kind::kTestBlock || info.kind == proto::gen::block_kind::kTestInstance ||
                        info.kind == proto::gen::block_kind::kCommandBlock)
                << block_name(b);
        }
        // canBeReplaced(state, context) is its class's own: a slab's, which is ported (Game::slab_can_be_replaced),
        // that of what lies four to a block (SegmentableBlock: Game::can_be_replaced), the vine's, the sea pickle's
        // and the candle's (there too), and those of layers of snow, the blocks of faces and scaffolding
        // (Game::attached_replaceable) - and the pitcher crop's, which says no.
        ASSERT_EQ((info.flags & block_flag::kCustomReplace) != 0,
                  info.kind == proto::gen::block_kind::kSlab || info.kind == proto::gen::block_kind::kSegmented ||
                      info.kind == proto::gen::block_kind::kVine || info.kind == proto::gen::block_kind::kSeaPickle ||
                      info.kind == proto::gen::block_kind::kCandle || info.kind == proto::gen::block_kind::kSnowLayer ||
                      info.kind == proto::gen::block_kind::kMultiface || info.kind == proto::gen::block_kind::kScaffolding ||
                      info.kind == proto::gen::block_kind::kTurtleEgg || info.kind == proto::gen::block_kind::kPitcherCrop)
            << block_name(b);
        // A plant names the one rule of what it stands on.
        if (info.kind == proto::gen::block_kind::kPlant || info.kind == proto::gen::block_kind::kSegmented) {
            ASSERT_TRUE(std::has_single_bit(static_cast<u32>(info.alt[0]))) << block_name(b);
        }
        // A chest has the sounds of its lid, and a waxed one of copper the chest it is without the wax.
        if (info.kind == proto::gen::block_kind::kChest) {
            ASSERT_EQ(info.state_count, 24u) << block_name(b);
            ASSERT_TRUE(info.alt[0] && info.alt[1] && info.alt[0] != info.alt[1]) << block_name(b);
            if (info.alt[2]) {
                const BlockInfo& bare = block_info_of(info.alt[2]);
                ASSERT_EQ(bare.first_state, info.alt[2]) << block_name(b);
                ASSERT_TRUE(bare.kind == proto::gen::block_kind::kChest && bare.weather && !bare.alt[2] && !info.weather)
                    << block_name(b);
            }
        }
        if (info.next_stage) {
            const BlockInfo& next = block_info_of(info.next_stage);
            ASSERT_EQ(next.first_state, info.next_stage) << block_name(b);
            ASSERT_EQ(next.state_count, info.state_count) << block_name(b);
            ASSERT_EQ(next.weather, info.weather + 1) << block_name(b);
            ASSERT_NE(next.flags & block_flag::kPlaceMask, block_flag::kPlaceNone) << block_name(b);
        }
        // A block that answers a click, or keeps a block entity, is placeable only as a ported class.
        if ((info.flags & block_flag::kInteractive) || info.block_entity != proto::gen::kNoBlockEntity) {
            ASSERT_NE(info.kind, proto::gen::block_kind::kPlain) << block_name(b);
        }
        if (kind == block_flag::kPlaceAxis) {
            for (u32 k = 0; k < 3; ++k) ASSERT_EQ(block_of(info.alt[k]), b);
        }
    }
    EXPECT_EQ(block_name(block_of(blk::kStone)), "minecraft:stone");
    bool dynamic = true;
    const auto cube = collision_boxes(blk::kStone, dynamic);
    ASSERT_EQ(cube.size(), 1u);
    EXPECT_FALSE(dynamic);
    EXPECT_EQ(cube[0].min[1], 0.0);
    EXPECT_EQ(cube[0].max[1], 1.0);
    EXPECT_TRUE(collision_boxes(kAir, dynamic).empty());
    ASSERT_EQ(collision_boxes(blk::kOakSlab, dynamic).size(), 1u);
    EXPECT_EQ(collision_boxes(blk::kOakSlab, dynamic)[0].max[1], 0.5);
}

// What a fence, a pane and a wall read off the states around them (state::kConnect, kWallAbove).
TEST(Blocks, WhatAStateIsToWhatReachesForIt) {
    namespace st = state;
    const auto state_of = [](std::string_view name, u32 offset = 0) {
        return static_cast<BlockState>(block_info(find_block(name)).first_state + offset);
    };
    EXPECT_EQ(st::kConnect[blk::kStone], 0);
    EXPECT_EQ(st::kConnect[blk::kOakFence], st::kConnectFence | st::kConnectWoodenFence);
    EXPECT_EQ(st::kConnect[blk::kNetherBrickFence], st::kConnectFence);
    EXPECT_EQ(st::kConnect[blk::kCobblestoneWall], st::kConnectWall);
    EXPECT_EQ(st::kConnect[blk::kGlassPane], st::kConnectBars);
    EXPECT_EQ(st::kConnect[blk::kIronBars], st::kConnectBars);
    EXPECT_EQ(st::kConnect[blk::kWhiteStainedGlassPane], st::kConnectBars);
    // Block.isExceptionForConnection: whole faces nothing reaches for.
    for (const u32 s : {blk::kOakLeaves, blk::kBarrier, blk::kMelon, blk::kPumpkin, blk::kCarvedPumpkin, blk::kShulkerBox})
        EXPECT_EQ(st::kConnect[s], st::kConnectException) << s;
    // A gate joins what stands in line with it: facing north (its first states), what is west and east.
    // FenceGateBlock.connectsToDirection, and #unstable_bottom_center: nothing hangs under a gate.
    EXPECT_EQ(st::kConnect[state_of("minecraft:oak_fence_gate")], st::kConnectGateWE | st::kUnstableBottomCenter);
    EXPECT_EQ(st::kConnect[blk::kOakFenceGate], st::kConnectGateWE | st::kUnstableBottomCenter);
    const BlockInfo& gate = block_info(find_block("minecraft:oak_fence_gate"));
    EXPECT_EQ(st::kConnect[gate.first_state + gate.state_count - 1],
              st::kConnectGateNS | st::kUnstableBottomCenter);  // facing east

    // The block on a wall: which of the wall's parts its underside covers.
    const u32 all = st::kCoversNorth | st::kCoversSouth | st::kCoversWest | st::kCoversEast | st::kCoversPost;
    EXPECT_EQ(st::kWallAbove[kAir], 0);
    EXPECT_EQ(st::kWallAbove[blk::kStone], all);
    EXPECT_EQ(st::kWallAbove[blk::kGlass], all);
    EXPECT_EQ(st::kWallAbove[blk::kOakSlab], all);                    // a bottom slab lies on it
    EXPECT_EQ(st::kWallAbove[state_of("minecraft:oak_slab", 1)], 0);  // a top slab does not reach down to it
    EXPECT_EQ(st::kWallAbove[blk::kTorch], st::kPostOverride);        // #wall_post_override: no shape, and a post all the same
    EXPECT_EQ(st::kWallAbove[blk::kOakFence], st::kCoversPost);       // a fence post is wider than the test's column
    EXPECT_EQ(st::kWallAbove[blk::kLantern], st::kCoversPost);
    EXPECT_EQ(st::kWallAbove[blk::kWater], 0);
    // Honey is a pixel short of the block's side and no floor to a wall's column by the shape one walks into:
    // #wall_side_shape_override has it, whose outline counts.
    EXPECT_EQ(st::kWallAbove[blk::kHoneyBlock], all);
    // A wall with a post (the default state) covers the post under it and says it has one; a pane
    // that runs north-south covers those two arms.
    EXPECT_EQ(st::kWallAbove[blk::kCobblestoneWall], st::kCoversPost | st::kWallPost);
    const BlockInfo& pane = block_info(find_block("minecraft:glass_pane"));
    // (east, north, south, waterlogged, west: true before false)
    const BlockState north_south = static_cast<BlockState>(pane.first_state + 16 + 2 + 1);
    EXPECT_EQ(st::kWallAbove[north_south], st::kCoversNorth | st::kCoversSouth | st::kCoversPost);

    // (What breaks leaves what its loot table gives: tests/unit/loot_test.cpp.)
    EXPECT_EQ(block_info_of(blk::kOakSlab).kind, proto::gen::block_kind::kSlab);

    // Collision shapes are vanilla's grids, not the boxes cut again: stairs are two layers of
    // two rows, an outer corner two of four cells.
    namespace physics = proto::gen::physics;
    const physics::Shape& straight = physics::kShapes[st::collision_of(blk::kOakStairs)];
    EXPECT_EQ(straight.nx * 100 + straight.ny * 10 + straight.nz, 122);
    EXPECT_EQ(physics::kShapeCells[straight.cells],
              0b0111ull);  // (x * ny + y) * nz + z: the lower layer, and the upper's north row
    const physics::Shape& fence = physics::kShapes[st::collision_of(blk::kOakFence)];
    EXPECT_EQ(fence.nx * 100 + fence.ny * 10 + fence.nz, 111);
    EXPECT_EQ(physics::kShapeCoords[fence.coords + 3], 1.5);  // y: 0, 1.5 - a fence is a block and a half to what walks into it
}

// ---------------------------------------------------------------------------- boxes against blocks

TEST(Collide, WhatTheSectionsAroundHold) {
    // Dimension::holds is asked before any block is read: it may say "nothing but air" only of
    // sections that are, and must say "a shape that reaches out of its cell" of every section
    // that has one. The flat world fills the lowest section (y -64 .. -49) and nothing above.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    dim.ticking(1, 0);
    EXPECT_EQ(dim.holds(3, -60, 3, 4, -59, 4), Dimension::kBlocks);
    EXPECT_EQ(dim.holds(3, -48, 3, 4, 20, 4), 0u);  // the sections above the ground
    EXPECT_EQ(dim.holds(3, -49, 3, 4, -48, 4), Dimension::kBlocks) << "a range that reaches down into the first section";
    EXPECT_EQ(dim.holds(3, 400, 3, 4, 500, 4), 0u);  // above the world
    EXPECT_EQ(dim.holds(3, -90, 3, 4, -70, 4), 0u);  // below it
    EXPECT_EQ(dim.holds(3, -70, 3, 4, -64, 4), Dimension::kBlocks);
    EXPECT_EQ(dim.holds(1000, -60, 1000, 1001, -59, 1001), 0u) << "a chunk that is not loaded";

    const BlockState fence = static_cast<BlockState>(block_info(find_block("minecraft:oak_fence")).default_state);
    const BlockState web = static_cast<BlockState>(block_info(find_block("minecraft:cobweb")).default_state);
    ASSERT_TRUE(dim.set_block(20, 40, 5, fence));  // chunk (1, 0), the section of y 32 .. 47
    EXPECT_EQ(dim.holds(3, 40, 3, 4, 41, 4), 0u);  // not this chunk's
    EXPECT_EQ(dim.holds(15, 40, 5, 16, 41, 5), Dimension::kBlocks | Dimension::kLarge) << "a range across the chunks' border";
    EXPECT_EQ(dim.holds(20, 48, 5, 20, 49, 5), 0u);  // the section above the fence's
    EXPECT_EQ(dim.holds(20, 47, 5, 20, 48, 5), Dimension::kBlocks | Dimension::kLarge);
    ASSERT_TRUE(dim.set_block(20, 41, 5, web));
    EXPECT_EQ(dim.holds(20, 40, 5, 20, 40, 5),
              Dimension::kBlocks | Dimension::kLarge | Dimension::kEntityBlocks | Dimension::kFallBlocks);
    // Taken away again: the section is air and says so; what it once held it may hold again.
    ASSERT_TRUE(dim.set_block(20, 40, 5, kAir));
    ASSERT_TRUE(dim.set_block(20, 41, 5, kAir));
    EXPECT_EQ(dim.holds(20, 40, 5, 20, 40, 5) & Dimension::kBlocks, 0u);
}

TEST(Collide, ABoxAgainstTheGroundAndAWall) {
    // The flat world's top block is grass at y = -61: the ground is the plane y = -60.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    CollideScratch scratch;
    double out[3];
    // A box the size of a primed TNT, half a block up, falling a whole block: it stops on the ground,
    // and keeps what it moved sideways.
    const Aabb box{{8.01, -59.5, 8.01}, {8.99, -58.52, 8.99}};
    const double fall[3] = {0.1, -1.0, -0.2};
    collide(dim, box, fall, 0.0f, false, out, scratch);
    EXPECT_DOUBLE_EQ(out[0], 0.1);
    EXPECT_DOUBLE_EQ(out[1], -0.5);
    EXPECT_DOUBLE_EQ(out[2], -0.2);
    // Resting on it, gravity moves it nowhere; in the air nothing stops it.
    const Aabb resting{{8.01, -60.0, 8.01}, {8.99, -59.02, 8.99}};
    const double gravity[3] = {0.0, -0.04, 0.0}, up[3] = {0.0, 0.16, 0.0};
    collide(dim, resting, gravity, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], 0.0);
    collide(dim, resting, up, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], 0.16);
    // A wall two blocks to the east: one block and a hundredth of free way.
    ASSERT_TRUE(dim.set_block(10, -60, 8, static_cast<BlockState>(blk::kStone)));
    const double east[3] = {2.0, 0.0, 0.0};
    collide(dim, resting, east, 0.0f, false, out, scratch);
    EXPECT_NEAR(out[0], 1.01, 1e-12);
    // ...which a box one block higher passes over.
    Aabb above = resting;
    above.min[1] += 1.0, above.max[1] += 1.0;
    collide(dim, above, east, 0.0f, false, out, scratch);
    EXPECT_EQ(out[0], 2.0);

    // What it stands on: the block under its middle - and, hanging over an edge, the nearest one.
    Aabb feet = resting;
    feet.max[1] = feet.min[1];
    feet.min[1] -= 1.0e-6;
    i32 pos[3];
    ASSERT_TRUE(supporting_block(dim, feet, 8.5, -60.0, 8.5, pos));
    EXPECT_EQ(pos[0], 8);
    EXPECT_EQ(pos[1], -61);
    EXPECT_EQ(pos[2], 8);
    Aabb over_edge = feet;
    over_edge.min[0] += 0.4, over_edge.max[0] += 0.4;  // x 8.41 .. 9.39: two blocks under it
    ASSERT_TRUE(supporting_block(dim, over_edge, 8.9, -60.0, 8.5, pos));
    EXPECT_EQ(pos[0], 8);  // its middle is still over block 8
    ASSERT_TRUE(supporting_block(dim, over_edge, 9.1, -60.0, 8.5, pos));
    EXPECT_EQ(pos[0], 9);
    Aabb flying = feet;
    flying.min[1] += 1.0, flying.max[1] += 1.0;
    EXPECT_FALSE(supporting_block(dim, flying, 8.5, -59.0, 8.5, pos));

    // Lines of sight: through the air, into the ground, through the wall, and from inside a block.
    const double eye[3] = {8.5, -58.4, 8.5}, far[3] = {14.5, -58.4, 11.5}, below[3] = {8.5, -62.5, 8.5};
    const double behind[3] = {11.5, -59.5, 8.5}, low[3] = {8.5, -59.5, 8.5}, inside[3] = {10.5, -59.5, 8.5};
    EXPECT_FALSE(clip_hits(dim, eye, far));
    EXPECT_TRUE(clip_hits(dim, eye, below));
    EXPECT_TRUE(clip_hits(dim, low, behind));
    const double over[3] = {11.5, -58.9, 8.5};
    EXPECT_FALSE(clip_hits(dim, eye, over));   // above the wall's top
    EXPECT_TRUE(clip_hits(dim, eye, behind));  // down through its top face
    EXPECT_TRUE(clip_hits(dim, inside, eye));
    EXPECT_FALSE(clip_hits(dim, eye, eye));
}

// The same rays, each asked of the world step by step and what it takes put into a set: ServerExplosion's
// calculateExplodedPositions as it is written, of blocks that hold no fluid.
static std::set<std::tuple<i32, i32, i32>> rays_step_by_step(const Dimension& dim, double x, double y, double z, float radius,
                                                             std::span<const float, kBlastRays> strengths) {
    std::set<std::tuple<i32, i32, i32>> taken;
    u32 ray = 0;
    for (i32 xx = 0; xx < 16; ++xx)
        for (i32 yy = 0; yy < 16; ++yy)
            for (i32 zz = 0; zz < 16; ++zz) {
                if (xx % 15 != 0 && yy % 15 != 0 && zz % 15 != 0) continue;
                double d[3] = {static_cast<double>(static_cast<float>(xx) / 15.0f * 2.0f - 1.0f),
                               static_cast<double>(static_cast<float>(yy) / 15.0f * 2.0f - 1.0f),
                               static_cast<double>(static_cast<float>(zz) / 15.0f * 2.0f - 1.0f)};
                const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                double at[3] = {x, y, z};
                for (float left = radius * (0.7f + strengths[ray] * 0.6f); left > 0.0f; left -= 0.22500001f) {
                    const auto cell = [](double v) { return static_cast<i32>(std::floor(v)); };
                    const i32 bx = cell(at[0]), by = cell(at[1]), bz = cell(at[2]);
                    if (by < dim.min_y() || by > dim.max_y()) break;
                    const BlockState state = dim.block(bx, by, bz);
                    if (!is_air(state)) left -= (block_info_of(state).explosion_resistance + 0.3f) * 0.3f;
                    if (left > 0.0f) taken.insert({bx, by, bz});
                    for (int a = 0; a < 3; ++a) at[a] += d[a] / length * 0.30000001192092896;
                }
                ++ray;
            }
    return taken;
}

// PrimedTnt.USED_PORTAL_DAMAGE_CALCULATOR: "state.is(Blocks.NETHER_PORTAL) ? false : super.shouldBlockExplode(..)", and to a ray
// it is air ("? Optional.empty() : super.getBlockExplosionResistance(..)").
TEST(Collide, WhatCameThroughAPortalLeavesItStanding) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    for (i32 x = 7; x <= 9; ++x)
        for (i32 y = -60; y <= -58; ++y) ASSERT_TRUE(dim.set_block(x, y, 9, static_cast<BlockState>(blk::kNetherPortal)));
    float strengths[kBlastRays];
    for (float& s : strengths) s = 0.5f;
    BlastScratch scratch;
    std::vector<BlockAt> out;
    const auto reached = [&](BlastRule rule, i32 x, i32 y, i32 z) {
        blast_positions(dim, 8.5, -59.9375, 8.5, 3.0f, strengths, scratch, out, rule);
        return std::any_of(out.begin(), out.end(), [&](const BlockAt& b) { return b.x == x && b.y == y && b.z == z; });
    };
    for (i32 x = 7; x <= 9; ++x) {
        EXPECT_TRUE(reached(BlastRule::kPlain, x, -60, 9)) << x;
        EXPECT_FALSE(reached(BlastRule::kSparesPortals, x, -60, 9)) << x;
    }
    // (What is behind it goes, and so does the grass it stands on.)
    EXPECT_TRUE(reached(BlastRule::kSparesPortals, 8, -60, 10));
    EXPECT_TRUE(reached(BlastRule::kSparesPortals, 8, -61, 9));
}

// SimpleExplosionDamageCalculator with the immune blocks of an enchantment of a data pack's: those hold up any ray, and no other
// block does - what a wind charge has of the jar's list, here of another.
TEST(Collide, ABlastWithAListIsStoppedByWhatIsOnIt) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    ASSERT_TRUE(dim.set_block(9, -60, 8, static_cast<BlockState>(blk::kObsidian)));
    ASSERT_TRUE(dim.set_block(7, -60, 8, static_cast<BlockState>(blk::kGlass)));
    float strengths[kBlastRays];
    for (float& s : strengths) s = 0.5f;
    BlastScratch scratch;
    std::vector<BlockAt> out;
    std::vector<u64> immune(block_of(static_cast<BlockState>(blk::kGlass)) / 64 + 1);  // (no longer than its last block needs)
    immune.back() = 1ull << (block_of(static_cast<BlockState>(blk::kGlass)) % 64);
    // (What it has walked is what somebody pays for: some three points a place, and none of a blast that reaches nothing.)
    EXPECT_EQ(blast_positions(dim, 8.5, -59.5, 8.5, 0.0f, strengths, scratch, out, BlastRule::kListed, immune), 0u);
    EXPECT_TRUE(out.empty());
    const u64 points = blast_positions(dim, 8.5, -59.5, 8.5, 4.0f, strengths, scratch, out, BlastRule::kListed, immune);
    EXPECT_GT(points, 2 * out.size());
    const auto reached = [&](i32 x, i32 y, i32 z) {
        return std::any_of(out.begin(), out.end(), [&](const BlockAt& b) { return b.x == x && b.y == y && b.z == z; });
    };
    EXPECT_TRUE(reached(9, -60, 8));
    EXPECT_FALSE(reached(7, -60, 8));
    EXPECT_FALSE(reached(6, -60, 8));
    EXPECT_TRUE(reached(8, -64, 8));  // (bedrock is on no list)
}

TEST(Collide, APrimedCartOfTntLeavesRailsAndWhatIsUnderThem) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    for (i32 x = 4; x <= 12; ++x) ASSERT_TRUE(dim.set_block(x, -60, 8, static_cast<BlockState>(blk::kRail)));
    float strengths[kBlastRays];
    for (float& s : strengths) s = 0.5f;
    BlastScratch scratch;
    std::vector<BlockAt> out;
    const auto reached = [&](BlastRule rule, i32 x, i32 y, i32 z) {
        blast_positions(dim, 8.5, -59.9375, 8.5, 4.0f, strengths, scratch, out, rule);
        return std::any_of(out.begin(), out.end(), [&](const BlockAt& b) { return b.x == x && b.y == y && b.z == z; });
    };
    // Lit it spares the rail, the grass under it, and no more: the grass beside it goes, and so does the dirt below.
    EXPECT_FALSE(reached(BlastRule::kSparesRails, 9, -60, 8));
    EXPECT_FALSE(reached(BlastRule::kSparesRails, 9, -61, 8));
    EXPECT_TRUE(reached(BlastRule::kSparesRails, 9, -61, 9));
    EXPECT_TRUE(reached(BlastRule::kSparesRails, 8, -62, 8));
    EXPECT_TRUE(reached(BlastRule::kSparesRails, 9, -59, 8));  // (air: it counts, but under a rail)
    EXPECT_TRUE(reached(BlastRule::kPlain, 9, -60, 8));
    EXPECT_TRUE(reached(BlastRule::kPlain, 9, -61, 8));
    // As hard as a tag can have it (128, and 128 more for every block a tick, five of them, and a half): every place once, and
    // no memory of the size of the cube.
    blast_positions(dim, 8.5, -59.9375, 8.5, 1088.0f, strengths, scratch, out);
    EXPECT_GT(out.size(), 100000u);
    std::set<std::tuple<i32, i32, i32>> seen;
    for (const BlockAt& b : out) seen.insert({b.x, b.y, b.z});
    EXPECT_EQ(seen.size(), out.size());
    EXPECT_LE(scratch.reached.capacity(), usize{1} << 15);
}

TEST(Collide, TheRaysOfAnExplosion) {
    // A TNT's worth (radius 4) on flat ground: grass and dirt give way (resistance 0.6 and 0.5),
    // the bedrock under them stops every ray, and nothing beyond seven blocks is reached.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    float strengths[kBlastRays];
    for (float& s : strengths) s = 0.5f;  // every ray starts with radius * 1.0
    BlastScratch scratch;
    std::vector<BlockAt> out;
    blast_positions(dim, 8.5, -59.93875, 8.5, 4.0f, strengths, scratch, out);
    std::set<std::tuple<i32, i32, i32>> seen;
    u32 solid = 0;
    for (const BlockAt& b : out) {
        EXPECT_TRUE(seen.insert({b.x, b.y, b.z}).second) << "a position twice";
        EXPECT_LE(std::abs(b.x - 8), 7);
        EXPECT_LE(std::abs(b.y + 60), 7);
        EXPECT_GT(b.y, -64) << "bedrock";
        solid += !is_air(dim.block(b.x, b.y, b.z));
    }
    EXPECT_TRUE(seen.count({8, -61, 8}));   // the grass it lies on
    EXPECT_TRUE(seen.count({8, -63, 8}));   // ...and the dirt down to the bedrock
    EXPECT_TRUE(seen.count({8, -57, 8}));   // air counts too
    EXPECT_FALSE(seen.count({8, -52, 8}));  // 4 / 0.225 * 0.3 = 5.3 blocks through the air at most
    EXPECT_GT(solid, 40u);
    EXPECT_LT(solid, 400u);
    // Twice the strength reaches further; walls and a roof of obsidian around the centre let
    // nothing through above the ground - under them the rays still dig.
    for (float& s : strengths) s = 1.0f;
    std::vector<BlockAt> more;
    blast_positions(dim, 8.5, -59.93875, 8.5, 4.0f, strengths, scratch, more);
    EXPECT_GT(more.size(), out.size());
    for (i32 x = 6; x <= 10; ++x) {
        for (i32 y = -60; y <= -57; ++y) {
            for (i32 z = 6; z <= 10; ++z) {
                if (x == 6 || x == 10 || z == 6 || z == 10 || y == -57) {
                    ASSERT_TRUE(dim.set_block(x, y, z, static_cast<BlockState>(blk::kObsidian)));
                }
            }
        }
    }
    blast_positions(dim, 8.5, -59.93875, 8.5, 4.0f, strengths, scratch, more);
    u32 below = 0;
    for (const BlockAt& b : more) {
        if (b.y < -60) {
            ++below;
            continue;
        }
        EXPECT_TRUE(b.x > 6 && b.x < 10 && b.z > 6 && b.z < 10 && b.y < -57) << b.x << ' ' << b.y << ' ' << b.z;
    }
    EXPECT_GT(below, 20u);
    // As the rays are, whatever the size - one that keeps what it looked up, and one whose cube is too large for that: neither
    // leaves more behind than a blast of no absurd size needs. And at the bottom of the world, whose cube is cut there.
    for (const auto& [at_y, radius] : {std::pair{-59.93875, 4.0f}, {-63.5, 6.0f}, {-59.93875, 40.0f}}) {
        blast_positions(dim, 8.5, at_y, 8.5, radius, strengths, scratch, more);
        std::set<std::tuple<i32, i32, i32>> taken;
        for (const BlockAt& b : more) taken.insert({b.x, b.y, b.z});
        EXPECT_EQ(taken.size(), more.size()) << radius;
        EXPECT_TRUE(taken == rays_step_by_step(dim, 8.5, at_y, 8.5, radius, strengths)) << radius;
        EXPECT_LE(scratch.resistance.capacity(), usize{1} << 21) << radius;
        EXPECT_LE(scratch.reached.capacity(), usize{1} << 15) << radius;
    }
    blast_positions(dim, 8.5, 5000.0, 8.5, 4.0f, strengths, scratch, more);  // nowhere near the world
    EXPECT_TRUE(more.empty());
    // A creeper's radius is the byte its tag says, and twice that if it is charged: of nought or less no ray sets out.
    for (const float radius : {0.0f, -1.0f, -56.0f, -256.0f}) {
        more.assign(1, {1, 2, 3});
        blast_positions(dim, 8.5, -59.93875, 8.5, radius, strengths, scratch, more);
        EXPECT_TRUE(more.empty()) << radius;
    }
}
