// SPDX-License-Identifier: GPL-3.0-or-later
// Light engine tests.
//
// The engine is a port of vanilla's incremental algorithm. What that algorithm is supposed to
// reach is simple to state: sky light is 15 wherever the column is open to the sky, an emitting
// block has at least its emission, and every other cell has the best of its six neighbours minus
// max(1, its own dampening), unless the two touching faces close the gap. `Reference` computes that
// fixed point the slow, obvious way; the engine - after first lighting, and after any sequence of
// block edits - has to agree with it everywhere light is stored. (Where vanilla's sparse storage
// makes light differ from the fixed point is covered by the tests that do not use Reference.)
#include <gtest/gtest.h>

#include <functional>
#include <random>
#include <vector>

#include "proto/frame.hpp"
#include "proto/wire.hpp"
#include "temp_dir.hpp"
#include "world/chunk_codec.hpp"
#include "world/chunk_io.hpp"
#include "world/dimension.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/generator.hpp"

using namespace world;
namespace blk = proto::gen::block;

namespace {

constexpr BlockState S(unsigned id) { return static_cast<BlockState>(id); }

class Reference {
  public:
    Reference(const Dimension& d, i32 x0, i32 x1, i32 y0, i32 y1, i32 z0, i32 z1)
        : d_(d), x0_(x0), y0_(y0), z0_(z0), nx_(x1 - x0), ny_(y1 - y0), nz_(z1 - z0) {
        const usize n = static_cast<usize>(nx_) * ny_ * nz_;
        state_.resize(n);
        sky_.assign(n, 0);
        block_.assign(n, 0);
        lowest_.assign(static_cast<usize>(nx_) * nz_, INT32_MIN);
        for (i32 x = 0; x < nx_; ++x)
            for (i32 z = 0; z < nz_; ++z) {
                for (i32 y = 0; y < ny_; ++y) state_[at(x, y, z)] = d.block(x0 + x, y0 + y, z0 + z);
                // ChunkSkyLightSources: walking down from above the world, full sky light ends at
                // the first block that dampens it or whose top face closes against the one above.
                BlockState top = kAir;
                for (i32 y = d.max_y(); y >= d.min_y(); --y) {
                    const BlockState bottom = d.block(x0 + x, y, z0 + z);
                    if (dampening(bottom) != 0 || shape_occludes(top, bottom, kDown)) {
                        lowest_[static_cast<usize>(x) * nz_ + z] = y + 1;
                        break;
                    }
                    top = bottom;
                }
            }
    }

    // `outside_sky(y)`: sky light of cells beyond the box (the caller keeps edits far from its walls).
    void compute(const std::function<u32(i32)>& outside_sky) {
        for (i32 x = 0; x < nx_; ++x)
            for (i32 z = 0; z < nz_; ++z)
                for (i32 y = 0; y < ny_; ++y) {
                    const usize i = at(x, y, z);
                    sky_[i] = (y0_ + y >= lowest_[static_cast<usize>(x) * nz_ + z]) ? 15 : 0;
                    block_[i] = static_cast<u8>(emission(state_[i]));
                }
        relax(sky_, true, outside_sky);
        relax(block_, false, [](i32) { return 0u; });
    }

    u32 sky(i32 x, i32 y, i32 z) const { return sky_[at(x - x0_, y - y0_, z - z0_)]; }
    u32 block(i32 x, i32 y, i32 z) const { return block_[at(x - x0_, y - y0_, z - z0_)]; }
    i32 lowest_source(i32 x, i32 z) const { return lowest_[static_cast<usize>(x - x0_) * nz_ + (z - z0_)]; }

  private:
    usize at(i32 x, i32 y, i32 z) const { return (static_cast<usize>(x) * nz_ + z) * ny_ + y; }

    void relax(std::vector<u8>& light, bool is_sky, const std::function<u32(i32)>& outside) {
        for (bool changed = true; changed;) {
            changed = false;
            for (int pass = 0; pass < 2; ++pass) {  // forwards then backwards: converges in a few sweeps
                for (i32 xi = 0; xi < nx_; ++xi)
                    for (i32 zi = 0; zi < nz_; ++zi)
                        for (i32 yi = 0; yi < ny_; ++yi) {
                            const i32 x = pass ? nx_ - 1 - xi : xi, z = pass ? nz_ - 1 - zi : zi, y = pass ? ny_ - 1 - yi : yi;
                            const usize i = at(x, y, z);
                            if (is_sky && y0_ + y >= lowest_[static_cast<usize>(x) * nz_ + z]) continue;  // a source stays 15
                            const BlockState to = state_[i];
                            u32 best = light[i];
                            for (u32 dir = 0; dir < 6; ++dir) {  // dir = the way the light travels, from neighbour to here
                                const i32 fx = x - kStepX[dir], fy = y - kStepY[dir], fz = z - kStepZ[dir];
                                const bool inside = fx >= 0 && fx < nx_ && fy >= 0 && fy < ny_ && fz >= 0 && fz < nz_;
                                const u32 from_level = inside ? light[at(fx, fy, fz)] : outside(y0_ + fy);
                                const BlockState from = inside ? state_[at(fx, fy, fz)] : d_.block(x0_ + fx, y0_ + fy, z0_ + fz);
                                if (from_level <= opacity(to) || shape_occludes(from, to, dir)) continue;
                                best = std::max(best, from_level - opacity(to));
                            }
                            if (best != light[i]) {
                                light[i] = static_cast<u8>(best);
                                changed = true;
                            }
                        }
            }
        }
    }

    const Dimension& d_;
    i32 x0_, y0_, z0_, nx_, ny_, nz_;
    std::vector<BlockState> state_;
    std::vector<u8> sky_, block_;
    std::vector<i32> lowest_;
};

struct FlatWorld {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    explicit FlatWorld(i32 radius = 0) {
        for (i32 x = -radius; x <= radius; ++x)
            for (i32 z = -radius; z <= radius; ++z) dim.frame(x, z);
    }
    u32 sky(i32 x, i32 y, i32 z) const { return dim.light().light(LightEngine::kSky, x, y, z); }
    u32 block(i32 x, i32 y, i32 z) const { return dim.light().light(LightEngine::kBlock, x, y, z); }
    void settle() {
        dim.update_light();
        dim.end_tick();
    }
};

u32 flat_sky(i32 y) { return y >= -60 ? 15 : 0; }

// Compare the engine with the fixed point in a box of blocks around the origin chunk.
void expect_fixed_point(FlatWorld& w, i32 lo, i32 hi, i32 y0, i32 y1, const char* what) {
    Reference ref(w.dim, lo, hi, y0, y1, lo, hi);
    ref.compute(flat_sky);
    u32 bad = 0;
    for (i32 x = lo; x < hi; ++x)
        for (i32 z = lo; z < hi; ++z) {
            const Chunk& c = *w.dim.find(x >> 4, z >> 4);
            const i32 lowest = w.dim.light().lowest_source_y(c, static_cast<u32>(x & 15), static_cast<u32>(z & 15));
            if (lowest != ref.lowest_source(x, z) && ++bad < 6)
                ADD_FAILURE() << what << ": lowest source at " << x << "," << z << " is " << lowest << ", expected "
                              << ref.lowest_source(x, z);
            for (i32 y = y0; y < y1; ++y) {
                if (w.sky(x, y, z) != ref.sky(x, y, z) && ++bad < 6)
                    ADD_FAILURE() << what << ": sky light at " << x << "," << y << "," << z << " is " << w.sky(x, y, z)
                                  << ", expected " << ref.sky(x, y, z);
                if (w.block(x, y, z) != ref.block(x, y, z) && ++bad < 6)
                    ADD_FAILURE() << what << ": block light at " << x << "," << y << "," << z << " is " << w.block(x, y, z)
                                  << ", expected " << ref.block(x, y, z);
            }
        }
    EXPECT_EQ(bad, 0u) << what;
}

}  // namespace

TEST(Light, FlatWorldIsLitFromTheSurfaceUp) {
    FlatWorld w;
    for (i32 x : {0, 7, 15})
        for (i32 z : {0, 9, 15}) {
            EXPECT_EQ(w.sky(x, -60, z), 15u);
            EXPECT_EQ(w.sky(x, -49, z), 15u);
            EXPECT_EQ(w.sky(x, -33, z), 15u);
            EXPECT_EQ(w.sky(x, 100, z), 15u);  // no storage up there: implied
            EXPECT_EQ(w.sky(x, 319, z), 15u);
            EXPECT_EQ(w.sky(x, -61, z), 0u);  // inside the grass block
            EXPECT_EQ(w.sky(x, -64, z), 0u);
            EXPECT_EQ(w.sky(x, -70, z), 0u);  // the stored section below the world
            EXPECT_EQ(w.block(x, -60, z), 0u);
            EXPECT_EQ(w.dim.light().lowest_source_y(*w.dim.find(0, 0), static_cast<u32>(x), static_cast<u32>(z)), -60);
        }
    const Chunk& c = *w.dim.find(0, 0);
    // Light is stored only next to blocks: the section with the ground and the ones touching it.
    for (u32 li = 0; li < 26; ++li) {
        EXPECT_EQ(c.sky[li].present(), li <= 2) << li;
        EXPECT_EQ(c.block[li].present(), li <= 2) << li;
    }
    EXPECT_TRUE(c.sky[0].vanilla_empty());
    EXPECT_FALSE(c.sky[2].vanilla_empty());
    EXPECT_EQ(c.sky_top, -2);  // highest stored section (-3) + 1
    expect_fixed_point(w, -8, 24, -80, -16, "untouched flat world");
}

// SkyLightSectionStorage.getLightValue: where no light is kept it is that of the first section above that has some - of whoever
// is far under the world, the world's lowest, which is found without going through all that is between.
TEST(Light, FarUnderTheWorldItIsAsDarkAsUnderIt) {
    FlatWorld w;
    w.settle();
    for (const i32 y : {-81, -1000, -20'000'000, -2'000'000'000}) {
        EXPECT_EQ(w.sky(8, y, 8), w.sky(8, -80, 8)) << y;
        EXPECT_EQ(w.block(8, y, 8), 0u) << y;
    }
    u32 lit = 0;
    for (u32 i = 0; i < 100'000; ++i) lit += w.sky(8, -2'000'000'000, 8);
    EXPECT_EQ(lit, 0u);
    EXPECT_EQ(w.sky(8, 2'000'000'000, 8), 15u);
}

TEST(Light, GlowstoneLightsUpAndGoesDarkAgain) {
    FlatWorld w(1);
    ASSERT_TRUE(w.dim.set_block(8, -55, 8, S(blk::kGlowstone)));
    w.settle();
    EXPECT_EQ(w.block(8, -55, 8), 15u);
    EXPECT_EQ(w.block(8, -54, 8), 14u);
    EXPECT_EQ(w.block(9, -54, 8), 13u);
    EXPECT_EQ(w.block(8, -60, 8), 10u);
    EXPECT_EQ(w.block(8, -61, 8), 0u);   // the ground does not take light
    EXPECT_EQ(w.block(22, -55, 8), 1u);  // 14 blocks away, in the next chunk
    EXPECT_EQ(w.block(23, -55, 8), 0u);
    EXPECT_EQ(w.sky(8, -56, 8), 14u);  // and it shades the column below itself
    expect_fixed_point(w, -16, 32, -80, -16, "glowstone placed");

    ASSERT_TRUE(w.dim.set_block(8, -55, 8, kAir));
    w.settle();
    expect_fixed_point(w, -16, 32, -80, -16, "glowstone removed");
    EXPECT_EQ(w.block(8, -55, 8), 0u);
    EXPECT_EQ(w.sky(8, -56, 8), 15u);
    // The layer was written and is dark again: vanilla keeps the array, so it is no longer "empty".
    const Chunk& c = *w.dim.find(0, 0);
    EXPECT_TRUE(c.block[1].present());
    EXPECT_FALSE(c.block[1].vanilla_empty());
    EXPECT_TRUE(c.block[0].vanilla_empty());  // never touched
}

TEST(Light, RoofShadesWhatIsUnderIt) {
    FlatWorld w(1);
    for (i32 x = 6; x <= 10; ++x)
        for (i32 z = 6; z <= 10; ++z) ASSERT_TRUE(w.dim.set_block(x, -50, z, S(blk::kStone)));
    w.settle();
    EXPECT_EQ(w.sky(8, -49, 8), 15u);  // on top
    EXPECT_EQ(w.sky(8, -50, 8), 0u);   // inside
    EXPECT_EQ(w.sky(8, -51, 8), 12u);  // centre: three steps from the open sky
    EXPECT_EQ(w.sky(6, -51, 6), 14u);  // corner: one step
    EXPECT_EQ(w.sky(8, -60, 8), 12u);  // the same all the way down
    EXPECT_EQ(w.sky(5, -51, 8), 15u);  // beside the roof
    expect_fixed_point(w, -16, 32, -80, -16, "stone roof");
    // Glass lets the sky through.
    for (i32 x = 6; x <= 10; ++x)
        for (i32 z = 6; z <= 10; ++z) ASSERT_TRUE(w.dim.set_block(x, -50, z, S(blk::kGlass)));
    w.settle();
    EXPECT_EQ(w.sky(8, -51, 8), 15u);
    EXPECT_EQ(w.sky(8, -50, 8), 15u);
    expect_fixed_point(w, -16, 32, -80, -16, "glass roof");
    // Leaves take one level and stop the direct sky light.
    for (i32 x = 6; x <= 10; ++x)
        for (i32 z = 6; z <= 10; ++z) ASSERT_TRUE(w.dim.set_block(x, -50, z, S(blk::kOakLeaves)));
    w.settle();
    EXPECT_EQ(w.sky(8, -50, 8), 14u);
    EXPECT_EQ(w.sky(8, -51, 8), 13u);
    expect_fixed_point(w, -16, 32, -80, -16, "leaf roof");
}

TEST(Light, BlockInTheSkyCreatesAndReleasesStorage) {
    FlatWorld w(1);
    const Chunk& c = *w.dim.find(0, 0);
    const Chunk& east = *w.dim.find(1, 0);
    ASSERT_TRUE(w.dim.set_block(8, 100, 8, S(blk::kStone)));  // section y = 6, light section 11
    w.settle();
    // Its section and the 26 around it now store light, in this chunk and in the neighbours.
    for (u32 li = 3; li < 26; ++li) {
        EXPECT_EQ(c.sky[li].present(), li >= 10 && li <= 12) << li;
        EXPECT_EQ(east.block[li].present(), li >= 10 && li <= 12) << li;
    }
    EXPECT_EQ(c.sky_top, 8);
    EXPECT_EQ(w.sky(8, 101, 8), 15u);
    EXPECT_EQ(w.sky(8, 100, 8), 0u);
    EXPECT_EQ(w.sky(8, 99, 8), 14u);   // stored
    EXPECT_EQ(w.sky(8, 81, 8), 14u);   // stored (section 5)
    EXPECT_EQ(w.sky(8, 50, 8), 14u);   // not stored: the bottom layer of the first stored section above
    EXPECT_EQ(w.sky(8, -40, 8), 14u);  // stored again near the ground
    EXPECT_EQ(w.sky(8, -60, 8), 14u);
    EXPECT_EQ(w.sky(9, 50, 8), 15u);
    EXPECT_EQ(w.dim.light().lowest_source_y(c, 8, 8), 101);

    ASSERT_TRUE(w.dim.set_block(8, 100, 8, kAir));
    w.settle();
    for (u32 li = 3; li < 26; ++li) {
        EXPECT_FALSE(c.sky[li].present()) << li;
        EXPECT_FALSE(c.block[li].present()) << li;
        EXPECT_FALSE(east.sky[li].present()) << li;
    }
    EXPECT_EQ(c.sky_top, -2);
    EXPECT_EQ(w.sky(8, 99, 8), 15u);
    EXPECT_EQ(w.sky(8, 50, 8), 15u);
    EXPECT_EQ(w.sky(8, -60, 8), 15u);
    EXPECT_EQ(w.dim.light().lowest_source_y(c, 8, 8), -60);
    expect_fixed_point(w, -16, 32, -80, -16, "after the block in the sky is gone");
    // All light arrays went back to the pool except the ones the flat world itself needs.
    w.dim.frame(0, 0);
}

TEST(Light, ChangesAreRecordedForTheSectionsTheyTouch) {
    FlatWorld w(1);
    Chunk& c = *w.dim.find(0, 0);
    Chunk& east = *w.dim.find(1, 0);
    ASSERT_TRUE(w.dim.set_block(8, -55, 8, S(blk::kTorch)));  // light 14: reaches into section y = -3 above
    w.dim.update_light();
    EXPECT_EQ(c.block_changed, 0b110u);
    EXPECT_EQ(c.sky_changed, 0u);  // a torch does not dampen sky light
    EXPECT_TRUE(c.light_listed);
    EXPECT_FALSE(c.frame_valid);
    // 14 - 8 = light 6 at the east border: crosses into the next chunk. The lit cell at (15, -49, 8)
    // touches the section above AND the chunk to the east, so (as SectionPos.aroundAndAtBlockPos has
    // it) the eastern chunk's upper section counts as affected too. To the west the light at that
    // height stops one block short of the border.
    EXPECT_EQ(east.block_changed, 0b110u);
    EXPECT_EQ(w.dim.find(-1, 0)->block_changed, 0b010u);
    EXPECT_EQ(w.dim.light_changes().size(), 5u);  // this chunk and its four side neighbours; the corners stay dark
    w.dim.end_tick();
    EXPECT_EQ(c.block_changed, 0u);
    EXPECT_FALSE(c.light_listed);
    EXPECT_TRUE(w.dim.light_changes().empty());

    // Stone next to it changes sky light only where it stands, and block light where it shadows.
    ASSERT_TRUE(w.dim.set_block(8, -55, 9, S(blk::kStone)));
    w.dim.update_light();
    EXPECT_EQ(c.sky_changed, 0b010u);
    EXPECT_NE(c.block_changed, 0u);
    w.dim.end_tick();
    expect_fixed_point(w, -16, 32, -80, -16, "torch and stone");
}

TEST(Light, RandomEditsStayOnTheFixedPoint) {
    // Opaque, clear, dampening, shaped (slabs, stairs, paths, snow layers) and emitting states.
    std::vector<BlockState> pool = {kAir,
                                    kAir,
                                    kAir,
                                    S(blk::kStone),
                                    S(blk::kStone),
                                    S(blk::kGlass),
                                    S(blk::kIce),
                                    S(blk::kOakLeaves),
                                    S(blk::kWater),
                                    S(blk::kCobweb),
                                    S(blk::kTintedGlass),
                                    S(blk::kGlowstone),
                                    S(blk::kSeaLantern),
                                    S(blk::kTorch),
                                    S(blk::kLantern),
                                    S(blk::kMagmaBlock),
                                    S(blk::kEndRod),
                                    S(blk::kFarmland),
                                    S(blk::kDirtPath),
                                    S(blk::kOakFence),
                                    S(blk::kIronBars)};
    // Every state of a slab, a stair and the snow layer block: all the face shapes there are.
    for (unsigned b : {blk::kOakSlab, blk::kOakStairs, blk::kSnow}) {
        const BlockInfo& info = block_info_of(S(b));
        for (u32 i = 0; i < info.state_count; ++i) pool.push_back(S(info.first_state + i));
    }
    for (u32 seed : {1u, 2u, 3u}) {
        FlatWorld w(2);
        std::mt19937 rng(seed);
        std::vector<std::array<i32, 3>> placed;
        for (int round = 0; round < 12; ++round) {
            const int edits = round < 4 ? 120 : 25;
            for (int n = 0; n < edits; ++n) {
                if (!placed.empty() && rng() % 3 == 0) {  // remove or replace something that is there
                    const auto p = placed[rng() % placed.size()];
                    w.dim.set_block(p[0], p[1], p[2], rng() % 2 ? kAir : pool[rng() % pool.size()]);
                    continue;
                }
                // Dense around the chunk corner at (16, 16) so that light keeps crossing borders.
                const i32 x = 8 + static_cast<i32>(rng() % 16), z = 8 + static_cast<i32>(rng() % 16);
                const i32 y = -61 + static_cast<i32>(rng() % 14);  // digs into the grass layer too
                w.dim.set_block(x, y, z, pool[rng() % pool.size()]);
                placed.push_back({x, y, z});
            }
            if (round % 3 == 2) w.dim.frame(1, 1);  // re-encoding folds uniform arrays: must not change a value
            w.settle();
            expect_fixed_point(w, -16, 48, -80, -16,
                               ("seed " + std::to_string(seed) + " round " + std::to_string(round)).c_str());
            if (::testing::Test::HasFailure()) return;
        }
        // Take everything out again: the world must be exactly as lit as an untouched one.
        for (const auto& p : placed) w.dim.set_block(p[0], p[1], p[2], p[1] == -61 ? S(blk::kGrassBlock) : kAir);
        w.settle();
        expect_fixed_point(w, -16, 48, -80, -16, "everything removed");
        FlatWorld fresh(2);
        for (i32 x = -16; x < 48; x += 3)
            for (i32 z = -16; z < 48; z += 3)
                for (i32 y = -80; y < 0; ++y) {
                    ASSERT_EQ(w.sky(x, y, z), fresh.sky(x, y, z));
                    ASSERT_EQ(w.block(x, y, z), fresh.block(x, y, z));
                }
    }
}

namespace {

// A world whose chunks around the origin come out of the generator with light sources, overhangs
// and shaped blocks right at the chunk borders: first lighting has to carry light across them.
struct PatternGenerator final : ChunkGenerator {
    FlatGenerator flat{-64, 24, FlatGenerator::default_layers(), 39};
    void generate(Chunk& c, SectionAllocator& a) override {
        flat.generate(c, a);
        if (std::abs(c.x) > 1 || std::abs(c.z) > 1) return;
        const auto put = [&](u32 x, i32 y, u32 z, unsigned s) {
            c.sections[static_cast<u32>(y + 64) >> 4].set(a, Section::index(x, static_cast<u32>(y & 15), z), S(s));
        };
        std::mt19937 rng(static_cast<u32>(c.x * 31 + c.z * 17 + 100));
        for (u32 i = 0; i < 16; ++i) {
            put(i, -52, 0, blk::kStone);  // a roof along the north edge, continued by the neighbour's south edge
            put(i, -52, 15, blk::kStone);
            put(0, -50, i, blk::kOakLeaves);
            put(15, -50, i, blk::kOakSlab);
        }
        put(15, -58, 15, blk::kGlowstone);  // in the corner: lights four chunks
        put(0, -56, 7, blk::kSeaLantern);
        put(8, -40, 8, blk::kStone);  // reaches into the next section up
        for (int n = 0; n < 40; ++n)
            put(rng() % 16, -60 + static_cast<i32>(rng() % 6), rng() % 16, rng() % 4 ? blk::kStone : blk::kTorch);
    }
    i32 sea_level() const override { return -63; }
    i32 spawn_height() const override { return -60; }
    bool is_flat() const override { return true; }
};

}  // namespace

TEST(Light, FirstLightingCrossesChunkBordersInAnyOrder) {
    // The same world lit in two different chunk orders must end up identical, and on the fixed point.
    std::vector<std::pair<i32, i32>> order;
    for (i32 x = -2; x <= 2; ++x)
        for (i32 z = -2; z <= 2; ++z) order.push_back({x, z});
    std::vector<std::vector<u8>> results;
    for (int variant = 0; variant < 3; ++variant) {
        PatternGenerator gen;
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
        if (variant == 1) std::reverse(order.begin(), order.end());
        if (variant == 2) std::shuffle(order.begin(), order.end(), std::mt19937(5));
        for (const auto& [x, z] : order) dim.frame(x, z);

        Reference ref(dim, -32, 48, -80, -16, -32, 48);
        ref.compute(flat_sky);
        u32 bad = 0;
        std::vector<u8> values;
        for (i32 x = -32; x < 48; ++x)
            for (i32 z = -32; z < 48; ++z)
                for (i32 y = -80; y < -16; ++y) {
                    const u32 sky = dim.light().light(LightEngine::kSky, x, y, z),
                              block = dim.light().light(LightEngine::kBlock, x, y, z);
                    values.push_back(static_cast<u8>(sky << 4 | block));
                    if ((sky != ref.sky(x, y, z) || block != ref.block(x, y, z)) && ++bad < 6)
                        ADD_FAILURE() << "variant " << variant << " at " << x << "," << y << "," << z << ": sky " << sky << "/"
                                      << ref.sky(x, y, z) << " block " << block << "/" << ref.block(x, y, z);
                }
        EXPECT_EQ(bad, 0u);
        results.push_back(std::move(values));
    }
    EXPECT_EQ(results[0], results[1]);
    EXPECT_EQ(results[0], results[2]);
}

TEST(Light, WireMasksFollowVanillaLayerStates) {
    FlatWorld w(1);
    const auto masks = [&](const Chunk& c) {
        std::vector<u8> buf(light_wire_bound(c, ~0u, ~0u) + 64);
        const u8* end = put_light(buf.data(), c, ~0u, ~0u);
        proto::Reader r(buf.data(), static_cast<usize>(end - buf.data()));
        std::array<u64, 4> m{};
        for (u64& x : m) {  // ByteBufCodecs.BIT_SET: VarInt byte count, little-endian bytes
            const auto bytes = r.byte_array(8);
            EXPECT_TRUE(bytes.empty() || bytes.back() != 0) << "bit set with a trailing zero byte";
            x = 0;
            for (usize i = 0; i < bytes.size(); ++i) x |= u64{bytes[i]} << (8 * i);
        }
        return m;  // sky, block, empty sky, empty block
    };
    const Chunk& c = *w.dim.find(0, 0);
    EXPECT_EQ(masks(c), (std::array<u64, 4>{0b110, 0, 0b001, 0b111}));
    // A light source: its section and the one above get block light arrays.
    w.dim.set_block(8, -50, 8, S(blk::kGlowstone));
    w.settle();
    EXPECT_EQ(masks(c), (std::array<u64, 4>{0b110, 0b110, 0b001, 0b001}));
    // Gone again: the arrays stay (all zero) - written layers are not "empty" in vanilla.
    w.dim.set_block(8, -50, 8, kAir);
    w.settle();
    EXPECT_EQ(masks(c), (std::array<u64, 4>{0b110, 0b110, 0b001, 0b001}));
    // Re-encoding folds the all-zero arrays away but must keep reporting them as written.
    w.dim.frame(0, 0);
    EXPECT_FALSE(c.block[1].has_array());
    EXPECT_EQ(masks(c), (std::array<u64, 4>{0b110, 0b110, 0b001, 0b001}));
    EXPECT_EQ(w.block(8, -50, 8), 0u);
}

// What world/light_alone.hpp takes for granted of the blocks there are: a new version of the game may bring one that is neither.
TEST(Light, AStateLetsLightThroughOrStopsIt) {
    for (u32 s = 0; s < state::kCount; ++s) {
        const u32 dims = dampening(static_cast<BlockState>(s));
        ASSERT_TRUE(dims == 0 || dims == 1 || dims == 15) << "state " << s << " dampens light by " << dims;
    }
}

namespace {

// Blocks no terrain has so many of: caves, lamps of every brightness, stairs and slabs, layers of snow. Where it floats, half the
// chunks have islands with nothing for a while under them. No block is over the lowest `most` sections.
class ScatterGenerator final : public ChunkGenerator {
  public:
    ScatterGenerator(u32 seed, bool floats, u32 most = kMaxSections) : seed_(seed), most_(most), floats_(floats) {}
    void generate(Chunk& c, SectionAllocator& a) override {
        std::mt19937 random(seed_ ^ static_cast<u32>(c.x * 7919 + c.z * 104729));
        std::vector<BlockState> pool = {S(blk::kStone), S(blk::kStone), S(blk::kStone), kAir, kAir, kAir, kAir};
        const auto some = [&](u32 n) { return static_cast<u32>(random() % n); };
        for (u32 i = 0; i < 30; ++i) {  // (any state there is: what shines, what has a shape)
            BlockState s = static_cast<BlockState>(some(state::kCount));
            for (u32 k = 0; k < 4000 && !(emission(s) || !has_empty_shape(s)); ++k)
                s = static_cast<BlockState>(some(state::kCount));
            pool.push_back(s);
        }
        const bool floats = floats_ && some(2);
        const u32 top = 4 + some(std::min<u32>(c.sections_count, most_) - 4);
        u32 airy =
            floats ? 0 : 2;  // sections of air one over the other: the light sections beside two are three, and leave no gap
        BlockState states[Section::kVolume];
        for (u32 si = 0; si < c.sections_count; ++si) {
            c.biome[si] = 39;
            u32 kind = si >= top ? 1 : some(floats ? 9 : 6);
            if (kind >= 6) kind = 1;
            if (kind == 1 || kind == 2) {
                if (floats || si >= top || airy < 2) {
                    ++airy;
                    c.sections[si].fill(a, kAir);
                    continue;
                }
                kind = 0;
            }
            airy = 0;
            if (kind == 0) {
                c.sections[si].fill(a, S(blk::kStone));
                continue;
            }
            const u32 dense = some(100);  // of a hundred blocks, those that are any but air
            for (BlockState& s : states) s = some(100) < dense ? pool[some(static_cast<u32>(pool.size()))] : kAir;
            states[some(Section::kVolume)] = S(blk::kStone);
            c.sections[si].assign(a, states);
        }
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }

  private:
    u32 seed_, most_;
    bool floats_;
};

// A square of chunks and an engine of their own, lit from nothing - with the light a worker made for each, or without.
struct Lit {
    static constexpr i32 kSide = 6;
    ChunkMap map;
    Layout layout;
    LightEngine engine;
    SectionAllocator alloc;
    std::vector<std::unique_ptr<Chunk>> chunks;

    Lit(const Layout& l, const std::vector<std::unique_ptr<LoadedChunk>>& made, bool alone, std::mt19937 random)
        : layout(l), engine(map, layout) {
        std::vector<usize> order(made.size());
        for (usize i = 0; i < order.size(); ++i) order[i] = i;
        chunks.resize(made.size());
        const auto at = [&](i32 x, i32 z) {
            return x < 0 || z < 0 || x >= kSide || z >= kSide ? nullptr : chunks[static_cast<usize>(x + z * kSide)].get();
        };
        std::shuffle(order.begin(), order.end(), random);
        for (const usize i : order) {
            // (As Dimension::adopt has it, and Dimension::promote_around.)
            const Chunk& from = made[i]->chunk;
            chunks[i] = std::make_unique<Chunk>(from);
            Chunk& c = *chunks[i];
            for (u32 si = 0; si < layout.sections; ++si) {
                c.sections[si] = Section{};
                c.sections[si].copy_from(alloc, from.sections[si]);
            }
            for (u32 li = 0; li < kMaxLightSections; ++li) c.sky[li].v = c.block[li].v = 0;
            if (alone)
                for (u32 li = 0; li < layout.sections + 2; ++li) {
                    engine.queue_layer(c, LightEngine::kSky, li, from.sky[li]);
                    engine.queue_layer(c, LightEngine::kBlock, li, from.block[li]);
                }
            else
                c.lit_alone = 0;
            c.biomes = nullptr;
            c.status = ChunkStatus::Generated;
            map.insert(&c);
            engine.init_chunk(c);
            const i32 cx = static_cast<i32>(i) % kSide, cz = static_cast<i32>(i) / kSide;
            for (i32 z = cz - 1; z <= cz + 1; ++z)
                for (i32 x = cx - 1; x <= cx + 1; ++x) {
                    Chunk* n = at(x, z);
                    if (!n || n->status != ChunkStatus::LightReady) continue;
                    bool all = true;
                    for (i32 dz = -1; dz <= 1; ++dz)
                        for (i32 dx = -1; dx <= 1; ++dx) {
                            const Chunk* o = at(x + dx, z + dz);
                            all = all && o && o->status >= ChunkStatus::LightReady;
                        }
                    if (all) engine.light_chunk(*n);
                }
        }
        for (auto& c : chunks) engine.fold_layers(*c);
    }
    ~Lit() {
        for (auto& c : chunks) {
            engine.release_chunk(*c);
            for (u32 si = 0; si < layout.sections; ++si) c->sections[si].release(alloc);
        }
    }
};

void expect_same_layers(const Chunk& a, const Chunk& b, u32 light_sections) {
    for (u32 li = 0; li < light_sections; ++li)
        for (const bool sky : {true, false}) {
            const LightLayer &p = sky ? a.sky[li] : a.block[li], &q = sky ? b.sky[li] : b.block[li];
            ASSERT_EQ(p.present(), q.present()) << (sky ? "sky" : "block") << " section " << li;
            if (!p.present()) continue;
            for (u32 i = 0; i < 4096; ++i)
                ASSERT_EQ(p.get(i), q.get(i)) << (sky ? "sky" : "block") << " section " << li << " at " << (i & 15) << ", "
                                              << (i >> 8) << ", " << (i >> 4 & 15);
            ASSERT_EQ(p.vanilla_empty(), q.vanilla_empty()) << (sky ? "sky" : "block") << " section " << li;
        }
}

// `alone`: how many of the chunks looked at came with light of their own.
void expect_same_light(const Layout& layout, const std::vector<std::unique_ptr<LoadedChunk>>& made, u32 round, u32& alone) {
    const Lit plain(layout, made, false, std::mt19937(round)), own(layout, made, true, std::mt19937(round));
    // (The chunks all of whose neighbours are lit: no light comes to them any more.)
    for (i32 z = 2; z < Lit::kSide - 2; ++z)
        for (i32 x = 2; x < Lit::kSide - 2; ++x) {
            const Chunk& a = *plain.chunks[static_cast<usize>(x + z * Lit::kSide)];
            const Chunk& b = *own.chunks[static_cast<usize>(x + z * Lit::kSide)];
            ASSERT_EQ(a.status, ChunkStatus::Lit);
            ASSERT_EQ(b.status, ChunkStatus::Lit);
            alone += b.lit_alone != 0;
            ASSERT_NO_FATAL_FAILURE(expect_same_layers(a, b, layout.sections + 2))
                << "round " << round << ", chunk " << x << ", " << z << (b.lit_alone ? " with its own light" : "");
        }
}

}  // namespace

// The light a worker makes for a chunk by itself, and what the chunks then give each other, is the light that comes of
// following it from block to block through all of them, as vanilla does.
TEST(Light, WhatAChunkHasByItselfAndItsNeighboursGiveItIsItsLight) {
    std::string err;
    u32 others = 0;
    // (Half the height of a world: the engine takes a second for a square of it, these blocks being what they are.)
    for (u32 round = 0; round < 12; ++round) {
        const bool floats = round % 3 == 2;
        const Layout layout{-64, -4, 12, round % 4 != 3};
        ScatterGenerator gen(round * 31 + 5, floats);
        std::vector<std::unique_ptr<LoadedChunk>> made;
        for (i32 z = 0; z < Lit::kSide; ++z)
            for (i32 x = 0; x < Lit::kSide; ++x) {
                made.push_back(std::make_unique<LoadedChunk>());
                ASSERT_TRUE(load_chunk({}, x, z, layout, gen, *made.back(), err)) << err;
            }
        u32 own = 0;
        ASSERT_NO_FATAL_FAILURE(expect_same_light(layout, made, round, own));
        if (!floats) {
            EXPECT_EQ(own, 4u) << "round " << round;
        }
        others += 4 - own;
    }
    EXPECT_GT(others, 0u);  // (what floats under a sky is lit by the engine, beside chunks that came with their light)
}

TEST(Light, TheLightOfTerrainIsTheSameEitherWay) {
    static constexpr i32 kWhere[][3] = {{0, 0, 0}, {0, 900, 1300}, {0, -2000, 700}, {2, 60, -80},
                                        {2, 0, 0}, {2, -4, -3},    {1, 40, 40}};
    std::string err;
    for (u32 round = 0; round < std::size(kWhere); ++round) {
        const u32 preset = static_cast<u32>(kWhere[round][0]);
        worldgen::NoiseGenerator gen(20261204, {}, preset);
        const auto& of = proto::gen::worldgen::kPresets[preset];
        const Layout layout{of.level_min_y, of.level_min_y >> 4, static_cast<u32>(of.level_height) / 16, preset != 1};
        std::vector<std::unique_ptr<LoadedChunk>> made;
        for (i32 z = 0; z < Lit::kSide; ++z)
            for (i32 x = 0; x < Lit::kSide; ++x) {
                const i32 cx = kWhere[round][1] + x, cz = kWhere[round][2] + z;
                made.push_back(std::make_unique<LoadedChunk>());
                ASSERT_TRUE(load_chunk({}, cx, cz, layout, gen, *made.back(), err)) << err;
                GenChunk base;
                gen.make_base(cx, cz, {}, base);
                made_chunk(base, layout, *made.back());
            }
        u32 own = 0;
        ASSERT_NO_FATAL_FAILURE(expect_same_light(layout, made, round, own));
        if (preset != 2) {
            EXPECT_EQ(own, 4u) << "round " << round;
        }
    }
}

namespace {

// Those blocks, low over the bottom of the world for the time it takes to put them there, and now and then a chunk without any:
// it stores light for the sake of the chunks beside it alone.
class PatchyGenerator final : public ChunkGenerator {
  public:
    explicit PatchyGenerator(u32 seed) : blocks_(seed, false, 8) {}
    static bool bare(i32 x, i32 z) { return ((x * 5 + z * 3) % 7 + 7) % 7 == 0; }
    void generate(Chunk& c, SectionAllocator& a) override {
        if (!bare(c.x, c.z)) return blocks_.generate(c, a);
        for (u32 si = 0; si < c.sections_count; ++si) c.sections[si].fill(a, kAir), c.biome[si] = 39;
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }

  private:
    ScatterGenerator blocks_;
};

// The chunks within `r` of the middle are there with this, those around it from its file or made.
void load_square(Dimension& dim, i32 r) {
    for (i32 x = -r; x <= r; ++x)
        for (i32 z = -r; z <= r; ++z)
            if (!dim.find(x, z)) dim.request(x, z);
    const usize all = static_cast<usize>(2 * r + 1) * static_cast<usize>(2 * r + 1);
    for (u64 tick = 0; dim.chunk_count() < all && tick < 100000; ++tick) dim.pump(tick);
    ASSERT_EQ(dim.chunk_count(), all);
    dim.ready().clear();
    dim.update_light();
    dim.end_tick();
}

// The ring of a square of `r` has the light it was made with, or none; what is within is lit.
void expect_unlit_ring(const Dimension& dim, i32 r) {
    for (i32 x = -r; x <= r; ++x)
        for (i32 z = -r; z <= r; ++z) {
            const Chunk& c = *dim.find(x, z);
            const bool ring = std::max(std::abs(x), std::abs(z)) == r;
            ASSERT_EQ(c.status, ring ? ChunkStatus::LightReady : ChunkStatus::Lit) << x << ", " << z;
            if (!ring) continue;
            ASSERT_FALSE(c.loaded_lit) << x << ", " << z;
            ASSERT_EQ(c.lit_alone == 0, PatchyGenerator::bare(x, z)) << x << ", " << z;
        }
}

void expect_same_light(Dimension& a, Dimension& b, i32 r) {
    for (i32 x = -r; x <= r; ++x)
        for (i32 z = -r; z <= r; ++z) {
            const Chunk &p = *a.find(x, z), &q = *b.find(x, z);
            ASSERT_EQ(p.status, ChunkStatus::Lit);
            ASSERT_EQ(q.status, ChunkStatus::Lit);
            ASSERT_NO_FATAL_FAILURE(expect_same_layers(p, q, a.layout().sections + 2)) << "chunk " << x << ", " << z;
        }
}

constexpr u32 kType = proto::reg::dimension_type::kOverworld;

}  // namespace

// The chunks at the edge of what is loaded are not lit, and are saved so. Read again they have the light they had by themselves;
// and the lit ones beside them, which are not lit again, give them of their light and take of theirs all the same.
TEST(Light, AChunkThatWasSavedUnlitMeetsThoseThatWereSavedLit) {
    PatchyGenerator gen(20261222);
    Dimension at_once(kType, "minecraft:overworld", gen, proto::kNoCompression);
    ASSERT_NO_FATAL_FAILURE(load_square(at_once, 4));
    TempDir dir;
    {
        Dimension dim(kType, "minecraft:overworld", gen, proto::kNoCompression, nullptr, dir.path);
        ASSERT_NO_FATAL_FAILURE(load_square(dim, 2));
        ASSERT_NO_FATAL_FAILURE(expect_unlit_ring(dim, 2));
        std::vector<Chunk*> all;
        dim.for_each([&](Chunk& c) { all.push_back(&c); });
        for (Chunk* c : all) dim.save(*c, {});
    }
    Dimension dim(kType, "minecraft:overworld", gen, proto::kNoCompression, nullptr, dir.path);
    ASSERT_NO_FATAL_FAILURE(load_square(dim, 2));
    ASSERT_NO_FATAL_FAILURE(expect_unlit_ring(dim, 2));
    EXPECT_TRUE(dim.find(1, 0)->loaded_lit);
    ASSERT_NO_FATAL_FAILURE(load_square(dim, 4));
    ASSERT_NO_FATAL_FAILURE(expect_same_light(dim, at_once, 3));
}

// One leaves the world when it has the light it came with and has met no more than the lit ones on one side of it, or nobody;
// it comes back with its own, from the file or made again, and what it had been given is given to it once more.
TEST(Light, AChunkThatLeavesBeforeItIsLitMeetsAllOfThemWhenItIsBack) {
    PatchyGenerator gen(20261223);
    Dimension at_once(kType, "minecraft:overworld", gen, proto::kNoCompression);
    ASSERT_NO_FATAL_FAILURE(load_square(at_once, 4));
    for (const bool saved : {false, true}) {
        TempDir dir;
        Dimension dim(kType, "minecraft:overworld", gen, proto::kNoCompression, nullptr, saved ? dir.path : std::string());
        ASSERT_NO_FATAL_FAILURE(load_square(dim, 2));
        ASSERT_NO_FATAL_FAILURE(expect_unlit_ring(dim, 2));
        // (Corners, sides, two beside each other, and one without a block in it.)
        for (const auto& [x, z] : {std::pair{2, 2}, {-2, 2}, {2, 0}, {2, -1}, {0, -2}, {1, -2}, {-2, -1}}) {
            Chunk& c = *dim.find(x, z);
            if (saved) dim.save(c, {});
            dim.unload(c);
        }
        dim.stopped().clear();
        dim.update_light();
        dim.end_tick();
        ASSERT_NO_FATAL_FAILURE(load_square(dim, 2));
        ASSERT_NO_FATAL_FAILURE(expect_unlit_ring(dim, 2));
        ASSERT_NO_FATAL_FAILURE(load_square(dim, 4));
        ASSERT_NO_FATAL_FAILURE(expect_same_light(dim, at_once, 3)) << (saved ? "saved" : "made again");
    }
}
