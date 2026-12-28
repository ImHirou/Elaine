// SPDX-License-Identifier: GPL-3.0-or-later
// Chunks that are taller than an ordinary one (world/chunk_ways.hpp): the ways do the same.
//
// The oracle is the ordinary way, which has tests enough of its own. A tall world is given an ordinary one's blocks, some
// sections further up - over solid stone, so that nothing below can be seen from there -, both live the same life, and all that
// the one knows of its sections the other has to know of the same sections: light, masks, counts, heights, ticks, what a client
// is sent.
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>

#include "ai/path_type.hpp"
#include "base/live.hpp"
#include "proto/frame.hpp"
#include "proto/wire.hpp"
#include "world/chunk_codec.hpp"
#include "world/chunk_ways.hpp"
#include "world/dimension.hpp"
#include "world/poi.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_POI_HPP

using namespace world;

namespace {

namespace blk = proto::gen::block;
namespace dimension = proto::gen::dimension;

constexpr BlockState S(u32 id) { return static_cast<BlockState>(id); }

// The jar's dimension types, and behind them one for each height that a test asks for - put there as a data pack's are, for the
// tables are written by nobody else once a test has done so (base::LiveTables).
class Heights {
  public:
    u32 add(i32 min_y, u32 sections, bool sky = true) {
        std::vector<dimension::Type> rows(dimension::kTypes.begin(), dimension::kTypes.end());
        dimension::Type type = rows[proto::reg::dimension_type::kOverworld];
        type.min_y = min_y, type.height = type.logical_height = static_cast<i32>(sections * 16), type.has_skylight = sky;
        rows.push_back(type);
        base::LiveRows& made = *made_.emplace_back(std::make_unique<base::LiveRows>());
        made.take(dimension::kTypes, std::move(rows));
        tables_.apply(made.patches());
        return dimension::kTypes.size() - 1;
    }

  private:
    std::vector<std::unique_ptr<base::LiveRows>> made_;
    base::LiveTables tables_;  // (behind what it points into: undone first)
};

// Solid stone, and over it - from the section `lift` on - blocks of every kind in a few sections, air over those but for
// what is in the highest of all where `to_the_top`.
class LiftedGenerator final : public ChunkGenerator {
  public:
    LiftedGenerator(u32 seed, u32 lift, bool to_the_top) : seed_(seed), lift_(lift), to_the_top_(to_the_top) {}
    void generate(Chunk& c, SectionAllocator& a) override {
        fill_biome(c, 39);
        std::mt19937 random(seed_ ^ static_cast<u32>(c.x * 7919 + c.z * 104729));
        const auto some = [&](u32 n) { return static_cast<u32>(random() % n); };
        std::vector<BlockState> pool = {S(blk::kStone), S(blk::kStone),     S(blk::kDirt),  S(blk::kGrassBlock), S(blk::kWater),
                                        S(blk::kLava),  S(blk::kGlowstone), S(blk::kTorch), S(blk::kOakFence),   S(blk::kCactus)};
        for (u32 i = 0; i < 12; ++i) pool.push_back(static_cast<BlockState>(some(state::kCount)));
        const u32 top = kWindow - 1;  // of the window: the last of it is the world's
        BlockState states[Section::kVolume];
        for (u32 si = 0; si < c.sections_count; ++si) {
            const u32 k = si - lift_;
            if (si < lift_) {
                c.sections[si].fill(a, S(blk::kStone));
            } else if (k < 3 || (k == top && to_the_top_)) {
                const u32 dense = k == 0 ? 60 : 15 + some(20);
                for (BlockState& s : states) s = some(100) < dense ? pool[some(static_cast<u32>(pool.size()))] : kAir;
                states[some(Section::kVolume)] = S(blk::kStone);
                c.sections[si].assign(a, states);
            } else {
                c.sections[si].fill(a, kAir);
            }
        }
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }

    static constexpr u32 kWindow = 10;  // sections of a world that are looked at: the highest

  private:
    u32 seed_, lift_;
    bool to_the_top_;
};

// A world of so many sections, of which the highest kWindow are what they are in any other.
struct Lifted {
    u32 lift;
    LiftedGenerator gen;
    Dimension dim;
    Lifted(Heights& heights, i32 min_y, u32 sections, bool sky, u32 seed, bool to_the_top)
        : lift(sections - LiftedGenerator::kWindow),
          gen(seed, lift, to_the_top),
          dim(heights.add(min_y, sections, sky), "minecraft:lifted", gen, proto::kNoCompression) {
        for (i32 z = -1; z <= 1; ++z)
            for (i32 x = -1; x <= 1; ++x) dim.ticking(x, z);
        for (i32 z = -1; z <= 1; ++z)
            for (i32 x = -1; x <= 1; ++x) dim.simulate(*dim.find(x, z), 1, 1);
        dim.update_light();
        dim.end_tick();
    }
    // The y of a block of the window, counted from its lowest.
    i32 y(i32 up) const { return dim.min_y() + static_cast<i32>(lift) * 16 + up; }
};

struct Height {
    i32 min_y;
    u32 sections;
};
// One of 24 sections, as nearly every world. Then, of each way, what is next to its ends - 62 of the masks of one word, 63 and
// as many as there may be of those of four -, one that is taller by little, and one whose window lies across two words of a mask,
// and across the 32 sections that ai::Cells::danger_near is told of.
constexpr Height kOrdinaryHeight{-64, 24};
constexpr Height kTallHeights[] = {{-128, 40}, {0, 62}, {-512, 63}, {-256, 70}, {-2032, 254}};

// What of a mask lies in the window, the lowest section first. `up`: sections that come before those it is of (light: one).
template <class S>
u32 window(const typename S::Mask& mask, u32 lift, u32 n) {
    u32 out = 0;
    for (u32 i = 0; i < n; ++i) out |= S::has(mask, lift + i) ? 1u << i : 0;
    return out;
}

// All that a chunk says of the sections of the window, in numbers.
std::vector<u32> said(const Lifted& w, i32 cx, i32 cz) {
    const Chunk& chunk = *w.dim.find(cx, cz);
    std::vector<u32> out;
    with_way(w.dim.sections(), [&]<class S>(S) {
        const typename S::Chunk& c = S::of(chunk);
        constexpr u32 n = LiftedGenerator::kWindow;
        for (const typename S::Mask* m : {&c.filled_sections, &c.large_sections, &c.entity_sections, &c.fall_sections,
                                          &c.fluid_sections, &c.danger_sections, &c.poi_sections, &c.ticking_sections,
                                          &c.always_sections, &c.dying_sections, &c.target_sections, &c.active_sections})
            out.push_back(window<S>(*m, w.lift, n));
        // (Light: from the section under the window, which is stone and stores some, to the one over the world.)
        for (const typename S::Mask* m : {&c.sky_changed, &c.block_changed}) out.push_back(window<S>(*m, w.lift + 1, n + 1));
        for (u32 si = w.lift; si < w.dim.sections(); ++si)
            out.insert(out.end(), {c.random[si].always, c.random[si].dying, c.random[si].targets, u32{c.biome[si]}});
        for (u32 li = w.lift + 1; li < w.dim.sections() + 2; ++li) {
            out.push_back(c.light_state[li]);
            for (const LightLayer* l : {&c.sky_layer(li), &c.block_layer(li)})
                out.push_back(l->present() + 2u * l->vanilla_empty());
        }
        const u32 base = w.lift * 16;
        for (u32 i = 0; i < 256; ++i)
            out.insert(out.end(),
                       {c.world_surface.get(i) - base, c.motion_blocking.get(i) - base, c.motion_blocking_no_leaves.get(i) - base,
                        w.dim.has_skylight() ? c.sky_sources.get(i) - base : 0});
    });
    EXPECT_EQ(static_cast<u32>(chunk.highest_filled()) - w.lift, 31 - static_cast<u32>(std::countl_zero(out[0])));
    out.push_back(chunk.random_slot != Chunk::kUnlisted);
    return out;
}

void expect_same(const Lifted& a, const Lifted& b, u32 step) {
    for (i32 cz = -1; cz <= 1; ++cz)
        for (i32 cx = -1; cx <= 1; ++cx) {
            ASSERT_EQ(said(a, cx, cz), said(b, cx, cz)) << "step " << step << ", chunk " << cx << ", " << cz;
            const Chunk& c = *b.dim.find(cx, cz);
            for (u32 column = 0; column < 256; ++column) {
                const Chunk& p = *a.dim.find(cx, cz);
                ASSERT_EQ(p.world_surface_at(column) - a.lift * 16, c.world_surface_at(column) - b.lift * 16);
                ASSERT_EQ(p.motion_blocking_at(column) - a.lift * 16, c.motion_blocking_at(column) - b.lift * 16);
                ASSERT_EQ(p.motion_blocking_no_leaves_at(column) - a.lift * 16,
                          c.motion_blocking_no_leaves_at(column) - b.lift * 16);
            }
        }
    for (i32 up = 0; up < static_cast<i32>(LiftedGenerator::kWindow + 2) * 16; ++up)
        for (i32 z = -16; z < 32; ++z)
            for (i32 x = -16; x < 32; ++x) {
                const auto of = [&](const Lifted& w) {
                    const LightEngine& light = w.dim.light();
                    return u32{w.dim.block(x, w.y(up), z)} << 8 | light.light(LightEngine::kSky, x, w.y(up), z) << 4 |
                           light.light(LightEngine::kBlock, x, w.y(up), z);
                };
                if (const u32 p = of(a), q = of(b); UNLIKELY(p != q))
                    FAIL() << "step " << step << " at " << x << ", " << up << ", " << z << std::hex
                           << ": state, sky and block light " << p << " and " << q;
            }
}

}  // namespace

// Blocks are put and taken away, in both worlds the same: what each chunk knows of its sections stays the same, and the light.
TEST(TallWorld, IsAnOrdinaryOneFurtherUp) {
    Heights heights;
    u32 seed = 7;
    for (const Height& height : kTallHeights) {
        SCOPED_TRACE("sections " + std::to_string(height.sections));
        const bool sky = ++seed % 3 != 0, to_the_top = seed % 3 == 1;
        Lifted a(heights, kOrdinaryHeight.min_y, kOrdinaryHeight.sections, sky, seed, to_the_top);
        Lifted b(heights, height.min_y, height.sections, sky, seed, to_the_top);
        ASSERT_FALSE(a.dim.tall());
        ASSERT_TRUE(b.dim.tall());
        ASSERT_NO_FATAL_FAILURE(expect_same(a, b, 0));
        std::mt19937 random(seed);
        const auto some = [&](u32 n) { return static_cast<i32>(random() % n); };
        for (u32 step = 1; step <= 2; ++step) {
            for (u32 i = 0; i < 60; ++i) {
                const i32 x = some(40) - 12, z = some(40) - 12;
                const i32 up = some(4) == 0 ? some(LiftedGenerator::kWindow * 16 + 8) : some(60);
                const BlockState s = some(3) == 0   ? BlockState{kAir}
                                     : some(3) == 0 ? S(blk::kGlowstone)
                                                    : static_cast<BlockState>(some(state::kCount));
                ASSERT_EQ(a.dim.set_block(x, a.y(up), z, s), b.dim.set_block(x, b.y(up), z, s)) << up;
            }
            a.dim.update_light(), b.dim.update_light();
            // The chunks the light engine lists, and what it says has changed in them (`said` has it).
            const auto listed = [](Lifted& w) {
                std::set<std::pair<i32, i32>> out;
                for (const Chunk* c : w.dim.light_changes()) out.insert({c->x, c->z});
                return out;
            };
            ASSERT_EQ(listed(a), listed(b));
            ASSERT_NO_FATAL_FAILURE(expect_same(a, b, step));
            ASSERT_EQ(a.dim.block_changes().size(), b.dim.block_changes().size());
            // A box of any size, within the world and beyond its ends. (Of the stone below there is more in the one than the
            // other.)
            for (u32 i = 0; i < 300; ++i) {
                const i32 x = some(60) - 20, z = some(60) - 20, up = some(LiftedGenerator::kWindow * 16 + 40);
                const i32 wide = some(20), high = some(4) ? some(3) : some(100);
                ASSERT_EQ(a.dim.holds(x, a.y(up), z, x + wide, a.y(up + high), z + wide),
                          b.dim.holds(x, b.y(up), z, x + wide, b.y(up + high), z + wide))
                    << up << " to " << up + high;
            }
            a.dim.end_tick(), b.dim.end_tick();
        }
        EXPECT_FALSE(b.dim.set_block(0, b.dim.max_y() + 1, 0, S(blk::kStone)));
        EXPECT_FALSE(b.dim.set_block(0, b.dim.min_y() - 1, 0, S(blk::kStone)));
        EXPECT_EQ(b.dim.holds(0, b.dim.max_y() + 1, 0, 3, b.dim.max_y() + 40, 3), 0u);
        EXPECT_EQ(b.dim.holds(0, b.dim.min_y() - 40, 0, 3, b.dim.min_y() - 1, 3), 0u);
        EXPECT_EQ(b.dim.light().light(LightEngine::kSky, 0, b.dim.max_y() + 40, 0), sky ? 15u : 0u);
    }
}

// Whether there is anything near a cell that a path keeps away from: a tall chunk tells it of its sections folded into 32 bits,
// so it may say yes for what is 512 blocks above, and must never say no where there is something. In a world whose sections but
// these few are stone and air it says what an ordinary one says - but of a section behind the first of a round of 32, which is
// said to have what that one has.
TEST(TallWorld, APathIsToldOfWhatIsNear) {
    Heights heights;
    for (const Height& height : {Height{-128, 40}, Height{-256, 70}, Height{-2032, 254}}) {
        SCOPED_TRACE("sections " + std::to_string(height.sections));
        Lifted a(heights, kOrdinaryHeight.min_y, kOrdinaryHeight.sections, true, 3, false);
        Lifted b(heights, height.min_y, height.sections, true, 3, false);
        for (i32 round = 0; round < 2; ++round) {
            ai::Cells p(a.dim), q(b.dim);
            u32 yes = 0, no = 0;
            for (i32 up = 1; up < static_cast<i32>(LiftedGenerator::kWindow) * 16 + 4; ++up)
                for (i32 z = -8; z < 24; z += 3)
                    for (i32 x = -8; x < 24; x += 3) {
                        const bool there = p.danger_near(x, a.y(up), z), said = q.danger_near(x, b.y(up), z);
                        const u32 section = (b.lift + static_cast<u32>(up + 1) / 16) % 32;
                        ASSERT_TRUE(said || !there) << x << ", " << up << ", " << z;
                        if (section > 2) {
                            ASSERT_EQ(said, there) << x << ", " << up << ", " << z;
                        }
                        yes += there, no += !there;
                    }
            EXPECT_GT(yes, 100u);
            EXPECT_GT(no, 100u);
            // ...and of what is put there while it is loaded: one cactus in the air, one of water.
            for (Lifted* w : {&a, &b}) {
                w->dim.set_block(4, w->y(100), 4, S(blk::kCactus));
                w->dim.set_block(20, w->y(130), 20, S(blk::kWater));
            }
        }
    }
}

namespace {

// level_chunk_with_light as a client reads it, by the layout in world/chunk_codec.hpp and nothing of the encoder's.
struct Told {
    i32 x = 0, z = 0;
    std::map<u32, std::vector<u64>> heightmaps;
    usize sections_bytes = 0;
    struct Section {
        u32 non_air = 0, fluids = 0;
        std::vector<u32> states, biomes;
    };
    std::vector<Section> sections;
    u32 block_entities = 0;
    std::set<u32> sky, block, empty_sky, empty_block;
    std::map<u32, std::vector<u8>> sky_layers, block_layers;
};

std::vector<u32> container(proto::Reader& r, u32 cells, u32 most_palette_bits, u32 least_bits) {
    const u32 bits = r.u8v();
    if (bits == 0) return std::vector<u32>(cells, r.varint());
    std::vector<u32> palette;
    if (bits <= most_palette_bits)
        for (u32 n = r.varint(); n && r.ok; --n) palette.push_back(r.varint());
    EXPECT_GE(bits, least_bits);
    const u32 per = 64 / bits;
    std::vector<u32> out;
    for (u32 w = 0; w < (cells + per - 1) / per && r.ok; ++w) {
        u64 word = r.be64();
        for (u32 k = 0; k < per && out.size() < cells; ++k, word >>= bits) {
            const u32 v = static_cast<u32>(word & ((u64{1} << bits) - 1));
            if (!palette.empty() && v >= palette.size()) ADD_FAILURE() << "an index past the palette";
            out.push_back(palette.empty() ? v : palette[v]);
        }
    }
    return out;
}

std::set<u32> bit_set(proto::Reader& r) {
    std::set<u32> out;
    const auto bytes = r.byte_array(32);  // (256 sections of light, no more)
    EXPECT_TRUE(bytes.empty() || bytes.back() != 0) << "a bit set with a trailing nought";
    for (u32 i = 0; i < bytes.size() * 8; ++i)
        if (bytes[i / 8] >> (i % 8) & 1) out.insert(i);
    return out;
}

void light_of(proto::Reader& r, Told& t) {
    t.sky = bit_set(r), t.block = bit_set(r), t.empty_sky = bit_set(r), t.empty_block = bit_set(r);
    for (const bool sky : {true, false}) {
        const std::set<u32>& which = sky ? t.sky : t.block;
        ASSERT_EQ(r.varint(), which.size());
        for (const u32 li : which) {
            const auto bytes = r.byte_array(2048);
            ASSERT_EQ(bytes.size(), 2048u);
            (sky ? t.sky_layers : t.block_layers)[li].assign(bytes.begin(), bytes.end());
        }
    }
}

void read_told(const base::ByteBuf& body, u32 sections, Told& t) {
    proto::Reader r(body.data, body.len);
    r.varint();  // the packet's id
    t.x = static_cast<i32>(r.be32()), t.z = static_cast<i32>(r.be32());
    for (u32 n = r.varint(); n && r.ok; --n) {
        std::vector<u64>& map = t.heightmaps[r.varint()];
        for (u32 words = r.varint(); words && r.ok; --words) map.push_back(r.be64());
    }
    t.sections_bytes = r.varint();
    const u8* const first = r.p;
    for (u32 si = 0; si < sections; ++si) {
        Told::Section& s = t.sections.emplace_back();
        s.non_air = r.be16(), s.fluids = r.be16();
        s.states = container(r, 4096, 8, 4);
        s.biomes = container(r, 4096, 8, 1);
    }
    ASSERT_EQ(static_cast<usize>(r.p - first), t.sections_bytes);
    t.block_entities = r.varint();
    for (u32 i = 0; i < t.block_entities && r.ok; ++i) {
        r.u8v(), r.be16(), r.varint();
        ASSERT_EQ(r.u8v(), 0);  // (none in these tests has a tag)
    }
    light_of(r, t);
    ASSERT_TRUE(r.ok);
    ASSERT_TRUE(r.done());
}

std::vector<u32> blocks_of(const Section& s) {
    BlockState states[Section::kVolume];
    s.unpack(states);
    return {std::begin(states), std::end(states)};
}

u32 height_told(const std::vector<u64>& map, u32 bits, u32 i) {
    return static_cast<u32>(map[i / (64 / bits)] >> (i % (64 / bits) * bits) & ((u64{1} << bits) - 1));
}

}  // namespace

// What a client is sent of a chunk, in a world of any height: heights as wide as its own Heightmap of that level reads them
// ("Mth.ceillog2(chunk.getHeight() + 1)": five bits to twelve), every section, and the light of each.
TEST(TallWorld, AClientIsToldOfEverySection) {
    Heights heights;
    struct Case {
        i32 min_y;
        u32 sections, bits;
    };
    for (const Case& k :
         {Case{0, 11, 8}, Case{0, 15, 8}, Case{0, 16, 9}, Case{-64, 24, 9}, Case{-64, 31, 9}, Case{-64, 32, 10},
          Case{-128, 40, 10}, Case{-512, 63, 10}, Case{-512, 64, 11}, Case{-1024, 128, 12}, Case{-2032, 254, 12}}) {
        SCOPED_TRACE("sections " + std::to_string(k.sections));
        Lifted w(heights, k.min_y, k.sections, true, 11, false);
        w.dim.set_block(3, w.y(90), 3, S(blk::kGlowstone));
        w.dim.set_block(4, w.dim.max_y(), 4, S(blk::kStone));
        w.dim.set_block(5, w.dim.min_y(), 5, S(blk::kWater));
        w.dim.update_light();
        const Chunk& chunk = *w.dim.find(0, 0);
        base::ByteBuf body;
        const TagCut cut = write_chunk_body(body, chunk, proto::kMaxBody);
        EXPECT_FALSE(cut.any());
        EXPECT_LE(body.len, chunk_body_bound(chunk));
        Told t;
        ASSERT_NO_FATAL_FAILURE(read_told(body, k.sections, t));
        ASSERT_EQ(t.heightmaps.size(), 3u);
        for (const auto& [type, map] : t.heightmaps) {
            ASSERT_EQ(map.size(), (256 + 64 / k.bits - 1) / (64 / k.bits)) << type;
            for (u32 i = 0; i < 256; ++i) {
                const u32 is = type == 1   ? chunk.world_surface_at(i)
                               : type == 4 ? chunk.motion_blocking_at(i)
                                           : chunk.motion_blocking_no_leaves_at(i);
                ASSERT_EQ(height_told(map, k.bits, i), is) << "map " << type << " column " << i;
            }
        }
        EXPECT_EQ(height_told(t.heightmaps[1], k.bits, 4 + 4 * 16), k.sections * 16);  // (a block in the highest place there is)
        for (u32 si = 0; si < k.sections; ++si) {
            const Told::Section& s = t.sections[si];
            ASSERT_EQ(s.non_air, chunk.sections[si].non_air) << si;
            ASSERT_TRUE(s.states == blocks_of(chunk.sections[si])) << si;
            ASSERT_EQ(s.biomes, std::vector<u32>(4096, 39));
        }
        // Light section i is the one of y = lowest section - 1 + i, and the last is over the world.
        u32 lit = 0;
        for (u32 li = 0; li < k.sections + 2; ++li) {
            const i32 y0 = w.dim.min_y() - 16 + static_cast<i32>(li) * 16;
            for (const auto& [kind, layers] :
                 {std::pair{LightEngine::kSky, &t.sky_layers}, std::pair{LightEngine::kBlock, &t.block_layers}}) {
                const auto at = layers->find(li);
                if (at == layers->end()) continue;
                ++lit;
                for (u32 i = 0; i < 4096; i += 13)
                    ASSERT_EQ(at->second[i / 2] >> (i % 2 * 4) & 15,
                              w.dim.light().light(kind, static_cast<i32>(i & 15), y0 + static_cast<i32>(i >> 8),
                                                  static_cast<i32>(i >> 4 & 15)))
                        << li;
            }
        }
        EXPECT_GT(lit, 6u);
        EXPECT_TRUE(t.sky.contains(k.sections + 1)) << "the light over the highest section, which holds a block";
        w.dim.end_tick();

        // light_update: the sections that have changed since, and no others.
        w.dim.set_block(8, w.y(92), 8, S(blk::kGlowstone));
        w.dim.update_light();
        base::ByteBuf framed;
        if (chunk.tall())
            write_light_update_tall(framed, proto::kNoCompression, chunk);
        else
            write_light_update(framed, proto::kNoCompression, chunk, chunk.sky_changed, chunk.block_changed);
        proto::Reader r(framed.data, framed.len);
        r.varint(), r.varint();
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_EQ(r.varint(), 0u);
        Told update;
        ASSERT_NO_FATAL_FAILURE(light_of(r, update));
        EXPECT_TRUE(r.done());
        const u32 li = w.lift + 1 + 92 / 16;
        EXPECT_TRUE(update.block.contains(li) && update.block.contains(li + 1) && !update.block.contains(li + 2));
        EXPECT_EQ(update.block_layers[li][((92 % 16) << 8 | 8 << 4 | 8) / 2] & 15, 15);
    }
}

namespace {

// More kinds of blocks in every section than a palette has room for, any of them anywhere, and shulker boxes among them.
class FullGenerator final : public ChunkGenerator {
  public:
    void generate(Chunk& c, SectionAllocator& a) override {
        fill_biome(c, 39);
        std::mt19937 random(static_cast<u32>(c.x * 7919 + c.z * 104729));
        BlockState states[Section::kVolume];
        for (u32 si = 0; si < c.sections_count; ++si) {
            for (BlockState& s : states) s = static_cast<BlockState>(random() % state::kCount);
            c.sections[si].assign(a, states);
        }
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }
};

}  // namespace

// No frame holds such a chunk of 254 sections: a client is told of the highest as they are, and that the others are air.
TEST(TallWorld, WhatNoPacketHoldsIsToldFromTheTop) {
    FullGenerator gen;
    const Layout layout{-2032, -127, 254, false};
    const std::unique_ptr<LoadedChunk> made(LoadedChunk::make(254));
    std::string err;
    ASSERT_TRUE(load_chunk({}, 0, 0, layout, gen, *made, err)) << err;
    std::vector<BlockEntityRef> all(300000, BlockEntityRef{0, 1, 0, 0});
    made->chunk.block_entities = all.data(), made->chunk.block_entity_count = static_cast<u32>(all.size());
    for (const usize most : {usize{proto::kMaxFrame} - 1, usize{proto::kMaxBody}}) {
        base::ByteBuf body;
        write_chunk_body(body, made->chunk, most);
        ASSERT_LE(body.len, most);
        Told t;
        ASSERT_NO_FATAL_FAILURE(read_told(body, 254, t));
        EXPECT_LE(t.sections_bytes, usize{2} << 20);
        u32 from = 0;
        while (from < 254 && t.sections[from].non_air == 0) ++from;
        EXPECT_EQ(from == 0, most == proto::kMaxBody);  // (that has room for all of it: it is what comes of it that has none)
        EXPECT_LT(from, 100u);
        for (u32 si = from; si < 254; ++si) {
            ASSERT_EQ(t.sections[si].non_air, made->chunk.sections[si].non_air);
            ASSERT_TRUE(t.sections[si].states == blocks_of(made->chunk.sections[si])) << si;
        }
        for (const std::set<u32>* m : {&t.sky, &t.block, &t.empty_block})
            if (!m->empty()) {
                EXPECT_GE(*m->begin(), from == 0 ? 0 : from + 1);
            }
    }
    // Framed: with no compression, and with - what does not deflate to a frame's worth is told from the top as well.
    for (const i32 threshold : {proto::kNoCompression, 256}) {
        base::ByteBuf out;
        write_chunk_packet(out, threshold, made->chunk);
        EXPECT_GT(out.len, 1u << 20);
        EXPECT_LE(out.len, usize{proto::kMaxFrame} + 3);
    }
    // Of more block entities than are told every tag is left out, and the caller knows of each that it was: of those behind the
    // last that was told as well.
    u8 text[9] = {};
    std::vector<BlockEntityTag> tags(all.size());
    for (usize i = 0; i < tags.size(); ++i) tags[i].bytes = text, tags[i].len = i % 3 == 0 ? 2 : i % 3 == 1 ? 5 : 9;
    made->chunk.block_entity_tags = tags.data();
    base::ByteBuf body;
    TagCut cut = write_chunk_body(body, made->chunk, usize{proto::kMaxFrame} - 1);
    Told t;
    ASSERT_NO_FATAL_FAILURE(read_told(body, 254, t));  // (which finds no tag in it)
    EXPECT_EQ(t.block_entities, 32768u);
    EXPECT_TRUE(cut.any());
    for (const BlockEntityTag& tag : tags) ASSERT_EQ(cut.takes(tag.len), tag.len <= 2);
    made->chunk.block_entity_tags = nullptr;
    made->chunk.block_entities = nullptr, made->chunk.block_entity_count = 0;
}

// ---------------------------------------------------------------------------- what is kept of it

namespace {

// All blocks of a chunk that was read, by their own y; and what else it came with.
struct Kept {
    std::unique_ptr<LoadedChunk> made;
    Layout l;
    Kept(const base::ByteBuf& bytes, const Layout& layout) : made(LoadedChunk::make(layout.sections)), l(layout) {
        LiftedGenerator gen(1, 1, false);
        std::string err;
        ok = load_chunk({bytes.data, bytes.len}, 0, 0, layout, gen, *made, err);
        EXPECT_TRUE(ok) << err;
    }
    // The blocks of the section that begins at y; of one that is not in the world, air.
    std::vector<u32> blocks(i32 y) const {
        const u32 si = static_cast<u32>((y - l.min_y) >> 4);
        return si < l.sections ? blocks_of(made->chunk.sections[si]) : std::vector<u32>(4096, kAir);
    }
    bool ok = false;
};

Layout layout_of(i32 min_y, u32 sections) { return {min_y, min_y >> 4, sections, true}; }

}  // namespace

// A chunk's file, of a world of any height: the same chunk comes back. Of one like the game's three it is byte for byte what it
// always was; any other says where it begins.
TEST(TallWorld, AChunkComesBackAsItWas) {
    Heights heights;
    for (const Height& height : {Height{-64, 24}, Height{0, 16}, Height{-64, 16}, Height{0, 24}, Height{0, 8 + 4},
                                 Height{-128, 40}, Height{-512, 63}, Height{-2032, 254}}) {
        SCOPED_TRACE("from " + std::to_string(height.min_y) + ", sections " + std::to_string(height.sections));
        Lifted w(heights, height.min_y, height.sections, true, 21, false);
        Chunk& c = *w.dim.find(0, 0);
        w.dim.set_time(100);
        const i32 top = w.dim.max_y(), bottom = w.dim.min_y();
        w.dim.schedule_tick(1, top, 2, 700, 5), w.dim.schedule_tick(3, bottom, 4, 1285, 6),
            w.dim.schedule_fluid_tick(5, top - 3, 6, 2, 7);
        base::ByteBuf ticks, fluid_ticks, bytes;
        const bool high = ticks_need_height(height.sections);
        LevelTicks::write(c.block_ticks, 100, ticks, high), LevelTicks::write(c.fluid_ticks, 100, fluid_ticks, high);
        encode_chunk(c, {{}, {}, {ticks.data, ticks.len}, {fluid_ticks.data, fluid_ticks.len}}, bytes, height.min_y >> 4);
        const bool like_the_games =
            (height.min_y == -64 && height.sections == 24) || (height.min_y == 0 && height.sections == 16);
        EXPECT_EQ(bytes.data[1] >> 7, like_the_games ? 0 : 1);
        EXPECT_EQ(bytes.data[12], height.sections);
        EXPECT_EQ(bytes.data[13], static_cast<u8>(like_the_games ? static_cast<i32>(height.sections) + 2 : height.min_y / 16));
        EXPECT_EQ(ticks.data[0], height.sections > 32 ? 2 : 1);

        const Kept back(bytes, w.dim.layout());
        ASSERT_TRUE(back.ok);
        const Chunk& r = back.made->chunk;
        EXPECT_FALSE(r.dirty);
        EXPECT_TRUE(r.loaded_lit);
        for (u32 si = 0; si < height.sections; ++si)
            ASSERT_TRUE(back.blocks(bottom + static_cast<i32>(si) * 16) == blocks_of(c.sections[si])) << si;
        with_way(height.sections, [&]<class S>(S) {
            const typename S::Chunk &p = S::of(c), &q = S::of(r);
            for (u32 li = 0; li < height.sections + 2; ++li)
                for (u32 i = 0; i < 4096; i += 17) {
                    ASSERT_EQ(p.sky_layer(li).present(), q.sky[li].present());
                    ASSERT_EQ(p.block_layer(li).present(), q.block[li].present());
                    if (q.sky[li].present()) {
                        ASSERT_EQ(p.sky_layer(li).get(i), q.sky[li].get(i));
                    }
                    if (q.block[li].present()) {
                        ASSERT_EQ(p.block_layer(li).get(i), q.block[li].get(i));
                    }
                }
            ASSERT_TRUE(p.filled_sections == q.filled_sections);
            for (u32 i = 0; i < 256; ++i) ASSERT_EQ(p.world_surface.get(i), q.world_surface.get(i));
        });
        // The ticks, in a level of their own: where they were, of the type they were.
        LevelTicks blocks(state::kBlockCount, bottom, height.sections * 16),
            fluids(kFluidTickTypes, bottom, height.sections * 16, &Chunk::fluid_ticks);
        Chunk& home = back.made->chunk;
        blocks.read(home, back.made->parts.ticks), fluids.read(home, back.made->parts.fluid_ticks);
        EXPECT_TRUE(blocks.has(home, 1, top, 2, 700) && blocks.has(home, 3, bottom, 4, 1285) &&
                    fluids.has(home, 5, top - 3, 6, 2));
        EXPECT_FALSE(blocks.has(home, 1, bottom, 2, 700) || blocks.has(home, 1, top - 512, 2, 700));
        home.ticking = true, home.block_refs = 1;
        blocks.unpack(home, 0);
        blocks.collect(5);
        LevelTicks::Due due;
        ASSERT_TRUE(blocks.next(due));
        EXPECT_EQ((std::array<i32, 3>{due.x, due.y, due.z}), (std::array<i32, 3>{1, top, 2}));
        EXPECT_EQ(due.type, 700u);
        blocks.finish();
        blocks.release(home), fluids.release(home);
    }
}

// A world whose dimension begins elsewhere now, or ends (a data pack that came, or went): each section is where it was, what is
// outside is left out, what is new is air and plains - and its light, its ticks and its marks go with it. (SerializableChunkData,
// read: "if (y >= levelHeight.getMinSectionY() && y <= levelHeight.getMaxSectionY()) ... else section = null".)
TEST(TallWorld, AChunkIsReadToTheHeightOfItsWorld) {
    Heights heights;
    const std::pair<Height, Height> kMoves[] = {{{-64, 24}, {-128, 40}},   {{-64, 24}, {-2032, 254}}, {{-128, 40}, {-64, 24}},
                                                {{-2032, 254}, {-64, 24}}, {{0, 16}, {-64, 16}},      {{-64, 24}, {0, 24}},
                                                {{-512, 63}, {-256, 70}}};
    for (const auto& [was, is] : kMoves) {
        SCOPED_TRACE(std::to_string(was.min_y) + " (" + std::to_string(was.sections) + ") to " + std::to_string(is.min_y) + " (" +
                     std::to_string(is.sections) + ")");
        Lifted w(heights, was.min_y, was.sections, true, 33, false);
        Chunk& c = *w.dim.find(0, 0);
        const i32 top = w.dim.max_y(), bottom = w.dim.min_y(), middle = w.y(8);
        std::vector<u8> marks(12);
        const auto mark = [&](u32 k, i32 y) {
            const u32 up = static_cast<u32>(y - bottom);
            store_le<u32>(marks.data() + 4 * k, (up / 16) << 12 | 5 | (up % 16) << 4 | 6 << 8);
        };
        mark(0, bottom), mark(1, middle), mark(2, top);
        c.post_process = {12, marks.data()};
        base::ByteBuf ticks, bytes;
        w.dim.schedule_tick(1, top, 2, 700, 5), w.dim.schedule_tick(1, middle, 2, 701, 5),
            w.dim.schedule_tick(1, bottom, 2, 702, 5);
        LevelTicks::write(c.block_ticks, 0, ticks, ticks_need_height(was.sections));
        encode_chunk(c, {{}, {}, {ticks.data, ticks.len}}, bytes, was.min_y >> 4);
        c.post_process = {};

        const Layout now = layout_of(is.min_y, is.sections);
        const Kept back(bytes, now);
        ASSERT_TRUE(back.ok);
        Chunk& r = back.made->chunk;
        EXPECT_FALSE(r.dirty) << "nothing of it has changed: its file has all of it until something does";
        const i32 highest = is.min_y + static_cast<i32>(is.sections) * 16 - 1;
        // ...and is written with others in it as it was: back in a world as high as its own, all of it is there.
        ASSERT_EQ(back.made->other_height != nullptr, bottom < is.min_y || top > highest);
        if (back.made->other_height) {
            const std::vector<u8> cow = {7, 1, 2, 3, 4};
            for (const std::span<const u8> who : {std::span<const u8>(cow), std::span<const u8>()}) {
                base::ByteBuf again;
                encode_other_height(*back.made->other_height, who, again);
                const Kept whole(again, w.dim.layout());
                ASSERT_TRUE(whole.ok);
                EXPECT_FALSE(whole.made->other_height);
                EXPECT_TRUE(std::ranges::equal(whole.made->parts.entities, who));
                EXPECT_EQ(whole.made->chunk.post_process.len, 12u);
                EXPECT_EQ(whole.made->parts.ticks.size(), ticks.len);
                for (i32 y = bottom; y <= top; y += 16)
                    ASSERT_TRUE(whole.blocks(y) == blocks_of(c.sections[static_cast<u32>(y - bottom) / 16])) << y;
            }
        }
        const auto stays = [&](i32 y) { return y >= is.min_y && y <= highest; };
        for (i32 y = is.min_y; y <= highest; y += 16) {
            const u32 si = static_cast<u32>((y - bottom) >> 4);
            ASSERT_TRUE(back.blocks(y) == (si < was.sections ? blocks_of(c.sections[si]) : std::vector<u32>(4096, kAir))) << y;
        }
        for (i32 y = is.min_y; y <= highest; y += 16) {
            const bool had = y >= bottom && y <= top;
            ASSERT_EQ(r.biome_of(static_cast<u32>(y - is.min_y) / 16), had ? 39 : proto::reg::worldgen_biome::kPlains) << y;
        }
        with_way(is.sections, [&]<class S>(S) {
            for (u32 li = 0; li < is.sections + 2; ++li) {
                const i32 y = is.min_y - 16 + static_cast<i32>(li) * 16;
                const bool had = y >= bottom - 16 && y <= top + 16;
                const LightLayer& l = S::of(r).sky[li];
                if (!had) {
                    ASSERT_FALSE(l.present()) << y;
                } else if (l.present()) {
                    for (u32 i = 0; i < 4096; i += 5)
                        ASSERT_EQ(l.get(i), w.dim.light().light(LightEngine::kSky, static_cast<i32>(i & 15),
                                                                y + static_cast<i32>(i >> 8), static_cast<i32>(i >> 4 & 15)));
                }
            }
        });
        std::set<i32> marked, want;
        for (u32 i = 0; i < r.post_process.len; i += 4) {
            const u32 m = load_le<u32>(r.post_process.bytes + i);
            EXPECT_EQ(m & 0xF0F, 5u | 6 << 8);
            marked.insert(is.min_y + static_cast<i32>(m >> 12) * 16 + static_cast<i32>(m >> 4 & 15));
        }
        LevelTicks blocks(state::kBlockCount, is.min_y, is.sections * 16);
        blocks.read(r, back.made->parts.ticks);
        u32 type = 700;
        for (const i32 y : {top, middle, bottom}) {
            if (stays(y)) want.insert(y);
            EXPECT_EQ(blocks.has(r, 1, y, 2, type), stays(y)) << y;
            ++type;
        }
        EXPECT_EQ(marked, want);
        blocks.release(r);
    }
}

// What is known of a tall chunk's beds and bells as it comes, and of one of them that is gone.
TEST(TallWorld, PointsOfInterestAreFoundAtAnyHeight) {
    namespace poi = world::poi;
    LiftedGenerator gen(1, 1, false);
    const Layout layout = layout_of(-1024, 130);
    const std::unique_ptr<LoadedChunk> made(LoadedChunk::make(130));
    std::string err;
    ASSERT_TRUE(load_chunk({}, 0, 0, layout, gen, *made, err)) << err;
    Chunk& c = made->chunk;
    for (u32 si = 0; si < 130; ++si) c.sections[si].fill(made->alloc, kAir);
    for (const u32 si : {0u, 31u, 32u, 63u, 64u, 129u}) c.sections[si].set(made->alloc, Section::index(1, 2, 3), S(blk::kBell));
    fill_section_masks(c);
    poi::Index index(-64, 130);
    index.adopt(c);
    for (const i32 y : {0, 31, 32, 63, 64, 129}) EXPECT_NE(index.type_at({1, -1024 + y * 16 + 2, 3}), poi::kNoType) << y;
    EXPECT_EQ(index.type_at({1, -1024 + 65 * 16 + 2, 3}), poi::kNoType);
    c.sections[64].fill(made->alloc, kAir);
    index.adopt(c);
    EXPECT_EQ(index.type_at({1, 2, 3}), poi::kNoType);
    EXPECT_NE(index.type_at({1, -1024 + 129 * 16 + 2, 3}), poi::kNoType);
}

// The index's file says where its sections are counted from, wherever that is not what it always was: read by a world that begins
// elsewhere by now, each is where it was, and what is outside is left out.
TEST(TallWorld, PointsOfInterestKeepTheirPlacesWhenAWorldGrows) {
    namespace poi = world::poi;
    const u32 bell = proto::gen::poi::kOfState[S(blk::kBell)];
    ASSERT_NE(bell, 0u);
    poi::Index was(-4, 24, -4);
    const auto put = [](poi::Index& index, i32 y) { index.changed({5, y, 6}, kAir, S(blk::kBell)); };
    put(was, -60), put(was, 70), put(was, 319);
    base::ByteBuf file;
    was.write(file);
    EXPECT_EQ(static_cast<i8>(file.data[3]), -4);  // (behind the version and the data version)
    poi::Index taller(-127, 254, -4);
    ASSERT_TRUE(taller.read({file.data, file.len}));
    for (const i32 y : {-60, 70, 319}) EXPECT_NE(taller.type_at({5, y, 6}), poi::kNoType) << y;
    EXPECT_EQ(taller.type_at({5, -60 - 123 * 16, 6}), poi::kNoType);

    // Written by and by, and at once: the same bytes. Back in the old world, those above it and below it are gone.
    put(taller, 2000), put(taller, -2032);
    base::ByteBuf now;
    taller.write(now);
    EXPECT_EQ(now.data[0], 3);
    EXPECT_EQ(static_cast<i8>(now.data[3]), -127);
    taller.begin_file();
    ASSERT_TRUE(taller.write_some(100));
    proto::Reader whole(taller.file().data, taller.file().len), short_one(now.data, now.len);
    for (proto::Reader* r : {&whole, &short_one}) r->be32();
    EXPECT_EQ(whole.varint(), short_one.varint());
    EXPECT_EQ(std::vector<u8>(whole.p, whole.end), std::vector<u8>(short_one.p, short_one.end));
    for (const base::ByteBuf* bytes : std::initializer_list<const base::ByteBuf*>{&now, &taller.file()}) {
        poi::Index back(-4, 24, -4);
        ASSERT_TRUE(back.read({bytes->data, bytes->len}));
        for (const i32 y : {-60, 70, 319}) EXPECT_NE(back.type_at({5, y, 6}), poi::kNoType) << y;
        base::ByteBuf again;
        back.write(again);
        EXPECT_EQ(std::vector<u8>(again.data, again.data + again.len), std::vector<u8>(file.data, file.data + file.len));
    }
}
