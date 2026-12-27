// SPDX-License-Identifier: GPL-3.0-or-later
// Chunks that are taller than an ordinary one (world/chunk_ways.hpp): the ways do the same.
//
// The oracle is the ordinary way, which has tests enough of its own. A tall world is given an ordinary one's blocks, some
// sections further up - over solid stone, so that nothing below can be seen from there -, both live the same life, and all that
// the one knows of its sections the other has to know of the same sections: light, masks, counts, heights, ticks, what a client
// is sent.
#include <gtest/gtest.h>

#include <random>
#include <set>

#include "base/rows.hpp"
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

// The jar's dimension types, and behind them one for each height that a test asks for.
class Heights {
  public:
    Heights() : was_(dimension::kTypes), rows_(was_.begin(), was_.end()) {}
    ~Heights() { dimension::kTypes = was_; }
    u32 add(i32 min_y, u32 sections, bool sky = true) {
        dimension::Type type = was_[proto::reg::dimension_type::kOverworld];
        type.min_y = min_y, type.height = type.logical_height = static_cast<i32>(sections * 16), type.has_skylight = sky;
        rows_.push_back(type);
        dimension::kTypes = {rows_.data(), static_cast<u32>(rows_.size())};
        return static_cast<u32>(rows_.size()) - 1;
    }

  private:
    base::Rows<dimension::Type> was_;
    std::vector<dimension::Type> rows_;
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
            } else if (k < 4 || (k == top && to_the_top_)) {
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
        for (i32 z = -2; z <= 2; ++z)
            for (i32 x = -2; x <= 2; ++x) dim.ticking(x, z);
        for (i32 z = -2; z <= 2; ++z)
            for (i32 x = -2; x <= 2; ++x) dim.simulate(*dim.find(x, z), 1, 1);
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
// One of 24 sections, as nearly every world; then of each way what is next to its ends: 25, 40, 62 of the masks of one word, 63
// and as many as there may be of those of four - and one whose window lies across two words, and across the 32 that
// ai::Cells::danger_near is told of.
constexpr Height kOrdinaryHeight{-64, 24};
constexpr Height kTallHeights[] = {{-64, 25}, {-128, 40}, {0, 62}, {-512, 63}, {-256, 70}, {-1024, 135}, {-2032, 254}};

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
            out.insert(out.end(), {c.world_surface.get(i) - base, c.motion_blocking.get(i) - base,
                                   c.motion_blocking_no_leaves.get(i) - base, c.sky_sources.get(i) - base});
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
        for (i32 z = -16; z < 32; z += 1)
            for (i32 x = -16; x < 32; x += 1) {
                ASSERT_EQ(a.dim.block(x, a.y(up), z), b.dim.block(x, b.y(up), z));
                for (const LightEngine::Kind k : {LightEngine::kSky, LightEngine::kBlock})
                    ASSERT_EQ(a.dim.light().light(k, x, a.y(up), z), b.dim.light().light(k, x, b.y(up), z))
                        << "step " << step << ", " << (k == LightEngine::kSky ? "sky" : "block") << " at " << x << ", " << up
                        << ", " << z;
            }
}

}  // namespace

// Blocks are put and taken away, in both worlds the same: what each chunk knows of its sections stays the same, and the light.
TEST(TallWorld, IsAnOrdinaryOneFurtherUp) {
    Heights heights;
    u32 seed = 7;
    for (const Height& height : kTallHeights) {
        SCOPED_TRACE("sections " + std::to_string(height.sections));
        const bool sky = ++seed % 3 != 0, to_the_top = seed % 2 == 0;
        Lifted a(heights, kOrdinaryHeight.min_y, kOrdinaryHeight.sections, sky, seed, to_the_top);
        Lifted b(heights, height.min_y, height.sections, sky, seed, to_the_top);
        ASSERT_FALSE(a.dim.tall());
        ASSERT_TRUE(b.dim.tall());
        ASSERT_NO_FATAL_FAILURE(expect_same(a, b, 0));
        std::mt19937 random(seed);
        const auto some = [&](u32 n) { return static_cast<i32>(random() % n); };
        for (u32 step = 1; step <= 4; ++step) {
            for (u32 i = 0; i < 60; ++i) {
                const i32 x = some(40) - 12, z = some(40) - 12;
                const i32 up = some(4) == 0 ? some(LiftedGenerator::kWindow * 16 + 8) : some(70);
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
