// SPDX-License-Identifier: GPL-3.0-or-later
// World generation computes much of what vanilla computes in another way: eight points at a time, a cell of sixteen chunks at
// once, only where something hangs on it. The golden tests hold what comes out to vanilla's own answers, for the places they were
// recorded at. Here each such way is held to the plain one beside it, bit for bit, at many places more.
#include <gtest/gtest.h>

#include <algorithm>
#include <barrier>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#include "world/block.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/bounds.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/locate.hpp"
#include "worldgen/material.hpp"
#include "worldgen/structure.hpp"
#include "worldgen/terrain.hpp"
#include "worldgen_twins.hpp"

namespace worldgen {
namespace {

namespace wg = proto::gen::worldgen;
using worldgen_twins::between;
using worldgen_twins::expect_same;
using worldgen_twins::some_beard;
using worldgen_twins::Twins;

constexpr i64 kSeed = -7319042;

// (A nought is a nought: which sign it has is where the two ways may differ, and nothing asks.)
u32 bits(float v) { return std::bit_cast<u32>(v == 0.0f ? 0.0f : v); }

// Every noise there is, one after the other - the registry's, and behind them old_blended_noise's three -, by the number that a
// node of the density program has for it.
constexpr u32 kEveryNoise = wg::noise::kCount + 3;
u32 number_of(u32 i) { return i < wg::noise::kCount ? i : wg::kBlendedNoise + i - wg::noise::kCount; }

TEST(WorldgenWays, EightPointsOfANoiseAreEachWhatItIsAlone) {
    const Noises noises(kSeed);
    std::mt19937 random(1);
    std::uniform_real_distribution<double> near(-3000.0, 3000.0), far(-4.0e7, 4.0e7);
    for (u32 id = 0; id < wg::noise::kCount; ++id) {
        const Noise& noise = noises[id];
        if (noise.count == 0) continue;  // (the nether's own)
        double x[21], y[21], z[21];
        float out[21];
        for (u32 i = 0; i < 21; ++i) {
            auto& of = i % 3 == 2 ? far : near;
            x[i] = of(random), y[i] = of(random), z[i] = of(random);
        }
        for (const u32 n : {1u, 8u, 21u}) {
            noise.get_points(out, x, y, z, n);
            for (u32 i = 0; i < n; ++i) ASSERT_EQ(bits(out[i]), bits(noise.get(x[i], y[i], z[i]))) << "noise " << id << ", " << i;
        }
    }
}

TEST(WorldgenWays, WhatIsWantedOfAColumnOfNoiseIsWhatAVolumeHasThere) {
    const Noises noises(kSeed);
    std::mt19937 random(2);
    for (u32 round = 0; round < 400; ++round) {
        const u32 id = number_of(static_cast<u32>(between(random, 0, static_cast<i32>(kEveryNoise) - 1)));
        const Noise& noise = noises.sampled(id);
        if (noise.count == 0) continue;
        static constexpr i32 kSteps[] = {1, 2, 4, 8};
        const i32 step_xz = kSteps[between(random, 0, 3)], step_y = kSteps[between(random, 0, 3)];
        const Volume v{between(random, 1, 5),
                       between(random, 4, 60),
                       between(random, 1, 5),
                       between(random, -99999, 99999),
                       between(random, -64, 200),
                       between(random, -99999, 99999),
                       step_xz,
                       step_y,
                       step_xz};
        const double xz_scale = round % 2 ? 1.0 : 0.25 * between(random, 1, 40),
                     y_scale = round % 3 ? 1.0 : 0.125 * between(random, 0, 40);
        std::vector<float> whole(v.size(), 0.0f);
        noise.add_to_volume(whole.data(), v, xz_scale, y_scale, 1.0f);
        std::vector<u64> need(static_cast<usize>(v.size_x * v.size_z));
        for (u64& n : need)
            n = (static_cast<u64>(random()) << 32 | random()) & ((u64{1} << v.size_y) - 1) & (random() % 4 ? ~u64{0} : 0);
        const Columns c{v.size_x, v.size_y, v.size_z, v.min_x, v.min_y, v.min_z, v.step_x, v.step_y, v.step_z, 64, need.data()};
        std::vector<float> some(need.size() * 64, 0.0f);
        noise.add_to_columns(some.data(), c, xz_scale, y_scale, 1.0f);
        for (usize column = 0; column < need.size(); ++column)
            for (i32 y = 0; y < v.size_y; ++y)
                if (need[column] >> y & 1) {
                    ASSERT_EQ(bits(some[column * 64 + static_cast<usize>(y)]),
                              bits(whole[column * static_cast<usize>(v.size_y) + static_cast<usize>(y)]))
                        << "noise " << id << ", round " << round;
                }
    }
}

// The functions of the climate, and those of the surface an aquifer and the material rule go by: what a cache holds, and so in
// which order they are asked, has no say in what they answer.
TEST(WorldgenWays, AFunctionOfTheSurfaceIsOneNumberHoweverItIsAsked) {
    std::mt19937 random(3);
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        const wg::Preset& p = world.preset();
        Sampler by_volume(world.noises()), by_value(world.noises(), false);
        std::vector<u32> nodes = {p.temperature, p.vegetation, p.continents, p.erosion, p.ridges, p.depth};
        if (p.aquifers) nodes.push_back(p.aquifer.surface_level);
        const Bounds& bounds = world.noises().bounds();
        for (const u32 node : nodes) {
            if (p.aquifers) {
                EXPECT_TRUE(bounds.same_either_way(node)) << node;
            }
            if (!bounds.same_either_way(node)) continue;
            for (u32 round = 0; round < 12; ++round) {
                const i32 step = round % 2 ? 4 : 1;
                const Volume v{between(random, 1, 6),
                               bounds.level(node) ? 1 : between(random, 1, 9),
                               between(random, 1, 6),
                               between(random, -9999, 9999) * 4,
                               bounds.level(node) ? 0 : between(random, -16, 60) * 4,
                               between(random, -9999, 9999) * 4,
                               step,
                               4,
                               step};
                std::vector<float> out(v.size());
                by_volume.volume(node, out.data(), v);
                for (i32 z = 0; z < v.size_z; ++z)
                    for (i32 x = 0; x < v.size_x; ++x)
                        for (i32 y = 0; y < v.size_y; ++y)
                            ASSERT_EQ(bits(out[v.index(x, y, z)]),
                                      bits(by_value.value(node, v.block_x(x), v.block_y(y), v.block_z(z))))
                                << "node " << node;
            }
        }
    }
}

TEST(WorldgenWays, TheNearestClimateIsTheTreesOwn) {
    std::mt19937 random(4);
    const auto parameter = [&]() -> i64 {
        // Nearly always within what the noises give; now and then far out; and on the faces of boxes, which lie at round numbers.
        switch (random() % 8) {
            case 0: return between(random, -40000, 40000);
            case 1:
            case 2: return between(random, -24, 24) * 500;
            case 3: return between(random, -120, 120) * 100;
            default: return between(random, -11000, 11000);
        }
    };
    for (const u32 preset : {settings::preset::kOverworld, settings::preset::kNether}) {
        const Generation of(preset);
        const u32 root = of.preset.climate_root;
        ASSERT_TRUE(climate_is_indexed(of));  // (else both of these go by the tree)
        i32 last = kNoLeaf;
        for (u32 i = 0; i < 60000; ++i) {
            ClimateTarget t{{parameter(), parameter(), parameter(), parameter(), parameter(), parameter(), 0}};
            if (preset == settings::preset::kNether) t.v[2] = t.v[3] = t.v[4] = t.v[5] = 0;
            const i32 want = climate_search_tree(t, last, root);
            ASSERT_EQ(climate_search(of, t, last), want) << "search " << i << " from leaf " << last;
            last = random() % 16 ? want : kNoLeaf;  // (what was found before stays where two are as near)
        }
    }
}

// A world's index of climates is made when it is first asked for, by whichever worker that is, while others ask as well: they all
// have the one, and nobody reads it half made. (That is for a build with ThreadSanitizer to say; here, that what they find is
// right.)
TEST(WorldgenWays, AClimateIsMadeOnceThoughAllAskAtOnce) {
    constexpr u32 kThreads = 8;
    for (u32 round = 0; round < 6; ++round) {
        const Generation of(round % 2 ? settings::preset::kNether : settings::preset::kOverworld);
        std::barrier together(kThreads);
        const ClimateIndex* had[kThreads] = {};
        u32 wrong[kThreads] = {};
        std::vector<std::thread> threads;
        for (u32 t = 0; t < kThreads; ++t)
            threads.emplace_back([&, t] {
                std::mt19937 random(t);
                together.arrive_and_wait();
                had[t] = &of.climate();
                for (u32 i = 0; i < 500; ++i) {
                    ClimateTarget at{};
                    for (u32 k = 0; k < 6; ++k) at.v[k] = between(random, -11000, 11000);
                    if (round % 2) at.v[2] = at.v[3] = at.v[4] = at.v[5] = 0;
                    wrong[t] += climate_search(of, at, kNoLeaf) != climate_search_tree(at, kNoLeaf, of.preset.climate_root);
                }
            });
        for (std::thread& thread : threads) thread.join();
        for (u32 t = 0; t < kThreads; ++t) {
            EXPECT_EQ(had[t], had[0]);
            EXPECT_EQ(wrong[t], 0u) << "thread " << t;
        }
    }
}

// CachedChunkBiomeResolver.getBiome, written out again from the jar: the eight corners in their order, the first of the nearest,
// "(Mth.square(distanceX + fiddleX) + Mth.square(distanceY + fiddleY)) + Mth.square(distanceZ + fiddleZ)".
u16 nearest_by_the_jar(const BiomeGrid& grid, i64 seed, i32 x, i32 y, i32 z) {
    const auto next = [](u64 rval, u64 c) { return rval * (rval * 6364136223846793005ull + 1442695040888963407ull) + c; };
    const auto fiddle = [](u64 rval) {
        return (static_cast<double>((static_cast<i64>(rval) >> 24) & 1023) / 1024.0 - 0.5) * 0.9;
    };
    const auto of = [](i32 v) { return static_cast<u64>(static_cast<i64>(v)); };
    const i32 at[3] = {x - 2, y - 2, z - 2};
    double least = std::numeric_limits<double>::infinity();
    u16 biome = 0;
    for (u32 i = 0; i < 8; ++i) {
        const u32 far[3] = {i >> 2 & 1, i >> 1 & 1, i & 1};
        i32 corner[3];
        double off[3];
        for (u32 a = 0; a < 3; ++a) {
            corner[a] = (at[a] >> 2) + static_cast<i32>(far[a]);
            off[a] = static_cast<double>(at[a] & 3) / 4.0 - static_cast<double>(far[a]);
        }
        u64 rval = static_cast<u64>(seed);
        for (const i32 c : {corner[0], corner[1], corner[2], corner[0], corner[1], corner[2]}) rval = next(rval, of(c));
        for (double& d : off) d += fiddle(rval), rval = next(rval, static_cast<u64>(seed));
        const double distance = off[0] * off[0] + off[1] * off[1] + off[2] * off[2];
        if (distance < least) least = distance, biome = grid.at(corner[0], corner[1], corner[2]);
    }
    return biome;
}

// The blocks of a chunk whose cells are of a few biomes, nearly every one beside another: a section is what each of its blocks is
// by itself, and so is what is packed of it.
TEST(WorldgenWays, TheBiomesOfAChunksBlocksAreThoseOfTheNearestCells) {
    constexpr u32 kSections = 3;
    std::mt19937 random(11);
    const auto grid = std::make_unique<BiomeGrid>();
    u32 of_one = 0, of_several = 0;
    for (u32 round = 0; round < 24; ++round) {
        grid->qx0 = between(random, -90000, 90000) * 4 - 1, grid->qz0 = between(random, -90000, 90000) * 4 - 1;
        grid->qy0 = -16, grid->height = kSections * 4;
        // (More and more of them: one, one with a cell of another here and there, ... a different one in every cell.)
        const u32 kinds = 1 + round * round / 3;
        for (i32 i = 0; i < BiomeGrid::kWidth * BiomeGrid::kWidth * grid->height; ++i)
            grid->cells[i] = static_cast<u16>(round < 12 && random() % 60 ? 7 : 100 + random() % kinds);
        if (round == 23)
            for (i32 i = 0; i < BiomeGrid::kWidth * BiomeGrid::kWidth * grid->height; ++i) grid->cells[i] = static_cast<u16>(i);
        const i64 seed = static_cast<i64>(random()) << 31 ^ random();
        const ZoomedBiomes zoomed(*grid, seed);
        world::ChunkArena arena;
        u16 biome[kSections] = {};
        world::BiomeSection* several = nullptr;
        base::Bits palettes;
        upscale_biomes(*grid, seed, kSections, arena, biome, several, &palettes);
        base::Bits expected;
        for (u32 si = 0; si < kSections; ++si) {
            expected.set(grid->cells[(BiomeGrid::kWidth + 1) * grid->height + static_cast<i32>(si) * 4]);
            const world::BiomeSection made = several ? several[si] : world::BiomeSection{};
            ++(made.bits ? of_several : of_one);
            for (u32 i = 0; i < 4096; ++i) {
                const i32 x = grid->qx0 * 4 + 4 + static_cast<i32>(i & 15), z = grid->qz0 * 4 + 4 + static_cast<i32>(i >> 4 & 15);
                const i32 y = grid->qy0 * 4 + static_cast<i32>(si * 16 + (i >> 8));
                const u16 want = nearest_by_the_jar(*grid, seed, x, y, z);
                ASSERT_EQ(zoomed.at(x, y, z), want) << "round " << round << ", " << x << ", " << y << ", " << z;
                ASSERT_EQ(made.bits ? made.at(i) : biome[si], want) << "round " << round << ", section " << si << ", block " << i;
                expected.set(want);
            }
            if (made.bits && made.bits <= 8) {
                EXPECT_EQ(made.bits, std::bit_width(made.count - 1u));
                std::set<u16> each;
                made.each([&](u16 id) { EXPECT_TRUE(each.insert(id).second) << id << " is twice in a palette"; });
            }
        }
        EXPECT_TRUE(palettes == expected) << "round " << round;
    }
    EXPECT_GE(of_one, 5u);
    EXPECT_GT(of_several, 40u);
}

TEST(WorldgenWays, TheBiomeOfABlockIsThatOfTheNearestCell) {
    const NoiseWorld world(kSeed);
    Sampler climate(world.noises());
    std::vector<u16> own(world.level_sections() * 64);
    std::mt19937 random(5);
    BiomeGrid grid;
    u32 several = 0;
    for (u32 round = 0; round < 12; ++round) {
        const i32 cx = between(random, -3000, 3000), cz = between(random, -3000, 3000);
        fill_biome_grid(climate, world.generation(), cx, cz, world.level_min_y(), world.level_sections(), grid, own.data());
        const ZoomedBiomes zoomed(grid, world.zoom_seed());
        for (u32 i = 0; i < 6000; ++i) {
            const i32 x = cx * 16 + between(random, 0, 15), z = cz * 16 + between(random, 0, 15);
            const i32 y = i % 8 ? between(random, -64, 320) : (i & 8 ? 320 : -64);
            ASSERT_EQ(zoomed.at(x, y, z), zoomed_biome(grid, world.zoom_seed(), x, y, z)) << x << ", " << y << ", " << z;
            several += zoomed.around(x, y, z) == ZoomedBiomes::kSeveral;
        }
    }
    EXPECT_GT(several, 1000u);
}

// The carvers ask the climate of one cell after another, each search from the leaf the one before it ended at - which is the
// answer where that one is as near as any. What is read off the chunk's grid is no search, so those are made up for before one
// that hangs on them.
TEST(WorldgenWays, ACarversBiomeIsTheSearchesAlsoWhereTwoAreAsNear) {
    const NoiseWorld world(kSeed);
    ASSERT_TRUE(world.one_climate());
    Sampler climate(world.noises()), by_value(world.noises(), false);
    std::vector<u16> own(world.level_sections() * 64);
    std::mt19937 random(14);
    BiomeGrid grid;
    constexpr i32 kW = BiomeGrid::kWidth;
    u32 columns = 0, hang_on_the_last = 0;
    for (u32 round = 0; round < 6000 && hang_on_the_last < 40; ++round) {
        climate.reset();
        fill_biome_grid(climate, world.generation(), between(random, -9000, 9000), between(random, -9000, 9000),
                        world.level_min_y(), world.level_sections(), grid, own.data());
        for (i32 column = 0; column < kW * kW; ++column) {
            if (grid.sure[column]) continue;
            ++columns;
            const i32 x = column / kW, z = column % kW, y = between(random, 0, grid.height - 1);
            const auto cell = [&](i32 at_x, i32 at_z, i32 at_y) {
                return QuartCell{grid.qx0 + at_x, grid.qy0 + at_y, grid.qz0 + at_z};
            };
            // The cell in which two are as near, behind each of those beside it: the two biomes meet there.
            i32 first = -1;
            for (const auto& [bx, bz] : {std::pair{x - 1, z}, {x + 1, z}, {x, z - 1}, {x, z + 1}}) {
                if (bx < 0 || bz < 0 || bx >= kW || bz >= kW) continue;
                CarverBiomes by_search{by_value, world.generation()}, by_grid{by_value, world.generation(), kNoLeaf, &grid};
                std::vector<QuartCell> asked;
                const auto height = [&] { return between(random, 0, grid.height - 1); };
                for (i32 i = between(random, 0, 5); i > 0; --i)
                    asked.push_back(cell(between(random, 0, kW - 1), between(random, 0, kW - 1), height()));
                asked.push_back(cell(bx, bz, y));
                asked.push_back(cell(x, z, y));
                asked.push_back(cell(bx, bz, y));
                asked.push_back(cell(x, z, height()));
                for (usize i = 0; i < asked.size(); ++i) {
                    const u16 want = by_search.at(asked[i]);
                    ASSERT_EQ(by_grid.at(asked[i]), want)
                        << asked[i].x << ", " << asked[i].y << ", " << asked[i].z << ", as number " << i;
                    if (i + 3 != asked.size()) continue;
                    if (first < 0) first = want;
                    hang_on_the_last += want != first;
                }
            }
        }
    }
    EXPECT_GE(hang_on_the_last, 5u) << "of " << columns << " columns";
}

TEST(WorldgenWays, WhatAStructureAddsToAChunkIsTheSameByItsParts) {
    std::mt19937 random(6);
    constexpr i32 kLow = -64, kHigh = 160;
    std::vector<float> sums(static_cast<usize>(kHigh - kLow) * 256 + 8);
    float* aligned = sums.data();
    while (reinterpret_cast<uintptr_t>(aligned) % 32 != 0) ++aligned;
    std::vector<Beard::Part> parts;
    for (u32 round = 0; round < 60; ++round) {
        const i32 cx = between(random, -500, 500), cz = between(random, -500, 500);
        const Beard beard = some_beard(random, cx, cz);
        const Volume v{16, kHigh - kLow, 16, cx * 16, kLow, cz * 16};
        std::vector<float> want(v.size());
        beard.volume(want.data(), v);
        beard.parts({v.min_x, v.min_y, v.min_z, v.min_x + 15, kHigh - 1, v.min_z + 15}, parts);
        std::fill(sums.begin(), sums.end(), 0.0f);
        beard.add_parts(parts, v.min_x, kLow, v.min_z, v.size_y, aligned);
        for (i32 z = 0; z < 16; ++z)
            for (i32 x = 0; x < 16; ++x)
                for (i32 y = 0; y < v.size_y; ++y)
                    ASSERT_EQ(bits(aligned[y << 8 | z << 4 | x]), bits(want[v.index(x, y, z)]))
                        << "round " << round << ": " << x << ", " << y + kLow << ", " << z;
    }
}

// The most that comes of one layer of a noise, whatever the seed: a cell of it is gone through, and at every point each of its
// eight corners has that of the sixteen gradients which says the most there.
double most_of_a_cell(double fudge_y_scale) {
    Perlin p{};
    p.fudge_y_scale = fudge_y_scale;
    // A permutation by hand (sample_and_lerp): the corners of the cell at nought each read a number of their own.
    p.perms[0] = 10, p.perms[1] = 20;
    p.perms[10] = 40, p.perms[11] = 50, p.perms[20] = 60, p.perms[21] = 70;
    static constexpr u32 kCorner[8] = {40, 41, 50, 51, 60, 61, 70, 71};
    const auto at = [&](double x, double y, double z) {
        return static_cast<double>(fudge_y_scale != 0.0 ? p.get_smeared(x, y, z) : p.get(x, y, z));
    };
    // (What a corner says is added to what the others say.)
    const auto most = [&](double x, double y, double z) {
        for (const u32 corner : kCorner) {
            double best = -1e9;
            u8 gradient = 0;
            for (u8 g = 0; g < 16; ++g) {
                p.perms[corner] = g;
                if (const double v = at(x, y, z); v > best) best = v, gradient = g;
            }
            p.perms[corner] = gradient;
        }
        return at(x, y, z);
    };
    double found = 0.0, where[3] = {0.5, 0.5, 0.5}, half = 0.5;
    for (const i32 steps : {8, 8, 8, 8, 8}) {  // (nearer and nearer around the best)
        const double from[3] = {where[0] - half, where[1] - half, where[2] - half}, step = 2.0 * half / steps;
        for (i32 i = 0; i <= steps; ++i)
            for (i32 j = 0; j <= steps; ++j)
                for (i32 k = 0; k <= steps; ++k) {
                    const double x = from[0] + i * step, y = from[1] + j * step, z = from[2] + k * step;
                    if (x < 0.0 || y < 0.0 || z < 0.0 || x >= 1.0 || y >= 1.0 || z >= 1.0) continue;
                    if (const double v = most(x, y, z); v > found) found = v, where[0] = x, where[1] = y, where[2] = z;
                }
        half = step;
    }
    return found;
}

// What a noise can come to is what a noise in the terrain is left out by: nothing may ever lie beyond.
TEST(WorldgenWays, NoNoiseComesToMoreThanItCan) {
    const double plain = most_of_a_cell(0.0), pulled_down = most_of_a_cell(1e-6);
    EXPECT_NEAR(plain, 1.036354, 1e-4);
    EXPECT_NEAR(pulled_down, 1.535276, 1e-3);  // (a smeared noise's worst: every point is taken for one at the cell's bottom)
    std::map<double, double> by_scale;
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        u32 smeared = 0;
        for (u32 n = 0; n < kEveryNoise; ++n) {
            const u32 id = number_of(n);
            const Noise& noise = world.noises().sampled(id);
            double most = 0.0, amplitudes = 0.0;
            for (u32 i = 0; i < noise.count; ++i) {
                const Layer& layer = noise.layers[i];
                double of_the_cell = plain;
                if (noise.smeared) {
                    const auto [it, is_new] = by_scale.try_emplace(layer.noise.fudge_y_scale, 0.0);
                    if (is_new) it->second = most_of_a_cell(layer.noise.fudge_y_scale);
                    of_the_cell = it->second;
                }
                amplitudes += std::fabs(static_cast<double>(layer.amplitude));
                most += std::fabs(static_cast<double>(layer.amplitude)) * of_the_cell;
            }
            const double bound = static_cast<double>(world.noises().bounds().noise_most(id));
            ASSERT_LE(most, bound) << "noise " << id;
            ASSERT_LE(bound, amplitudes * (noise.smeared ? pulled_down : plain) * 1.005) << "noise " << id;  // (no idle bound)
            smeared += noise.smeared;
        }
        EXPECT_EQ(smeared, 3u);
    }
}

// What a function can come to that is sampled at the corners of cells, or lies over such: worked out here again from the noises,
// for the ends the choices of those are made by. (`kAny`: of what depends on x and z alone nothing is said.)
struct Ends {
    double least, most;
};
constexpr double kAny = 1e30;
Ends ends_of(const NoiseWorld& world, u32 node) {
    const wg::Node& n = wg::kNodes[node];
    const auto of = [&](u32 at) { return ends_of(world, at); };
    const auto product = [](Ends a, Ends b) {
        const double all[4] = {a.least * b.least, a.least * b.most, a.most * b.least, a.most * b.most};
        return Ends{*std::min_element(all, all + 4), *std::max_element(all, all + 4)};
    };
    const auto each = [](Ends a, auto&& f) { return Ends{std::min(f(a.least), f(a.most)), std::max(f(a.least), f(a.most))}; };
    const double f0 = static_cast<double>(n.f0), f1 = static_cast<double>(n.f1);
    using Op = wg::Op;
    switch (n.op) {
        case Op::kConstant: return {f0, f0};
        case Op::kNoise: {
            const double most = static_cast<double>(world.noises().bounds().noise_most(n.noise));
            return {-most, most};
        }
        case Op::kGradient: {
            if (n.axis != 1) return {-kAny, kAny};
            const auto at = [&](i32 y) { return f0 + (std::clamp(y, n.i1, n.i2) - n.i0) * f1; };
            return {std::min(at(world.min_y()), at(world.min_y() + world.height())),
                    std::max(at(world.min_y()), at(world.min_y() + world.height()))};
        }
        case Op::kUpscale:
        case Op::kUpscaleNearest:
        case Op::kBlendDensity:
        case Op::kCache: return of(n.a);
        case Op::kConstAdd: return each(of(n.a), [&](double v) { return v + f0; });
        case Op::kConstSub: return each(of(n.a), [&](double v) { return f0 - v; });
        case Op::kConstMul: return each(of(n.a), [&](double v) { return v * f0; });
        case Op::kConstMin: return each(of(n.a), [&](double v) { return std::min(v, f0); });
        case Op::kConstMax: return each(of(n.a), [&](double v) { return std::max(v, f0); });
        case Op::kNegate: return each(of(n.a), [](double v) { return -v; });
        case Op::kCube: return each(of(n.a), [](double v) { return v * v * v; });
        case Op::kLeakyRelu: return each(of(n.a), [&](double v) { return v > 0.0 ? v : v * f0; });
        case Op::kClamp: return each(of(n.a), [&](double v) { return std::clamp(v, f0, f1); });
        case Op::kAbs: {
            const Ends a = of(n.a);
            return {std::max({0.0, a.least, -a.most}), std::max(a.most, -a.least)};
        }
        case Op::kAdd: return {of(n.a).least + of(n.b).least, of(n.a).most + of(n.b).most};
        case Op::kSub: return {of(n.a).least - of(n.b).most, of(n.a).most - of(n.b).least};
        case Op::kMul: return product(of(n.a), of(n.b));
        case Op::kMin: return {std::min(of(n.a).least, of(n.b).least), std::min(of(n.a).most, of(n.b).most)};
        case Op::kMax: return {std::max(of(n.a).least, of(n.b).least), std::max(of(n.a).most, of(n.b).most)};
        case Op::kRangeChoice: return {std::min(of(n.b).least, of(n.c).least), std::max(of(n.b).most, of(n.c).most)};
        case Op::kIntervalSelect: {
            Ends all{kAny, -kAny};
            for (u32 k = 0; k < n.count; ++k) {
                const Ends one = of(wg::kSelect[n.list + k]);
                all = {std::min(all.least, one.least), std::max(all.most, one.most)};
            }
            return all;
        }
        default: return {-kAny, kAny};
    }
}

// Every min and max of a function, and whether it is sampled at the corners of cells.
template <class F>
void each_min(u32 node, bool at_corners, F&& f) {
    const wg::Node& n = wg::kNodes[node];
    using Op = wg::Op;
    if (n.op == Op::kMin || n.op == Op::kMax) f(node, at_corners);
    switch (n.op) {
        case Op::kConstant:
        case Op::kNoise:
        case Op::kGradient:
        case Op::kContextBound:
        case Op::kSliceY:
        case Op::kSliceXz: return;  // (of one layer or one column: sampled as such)
        case Op::kUpscale: return each_min(n.a, true, f);
        case Op::kIntervalSelect:
            for (u32 k = 0; k < n.count; ++k) each_min(wg::kSelect[n.list + k], at_corners, f);
            return each_min(n.a, at_corners, f);
        case Op::kRangeChoice:
        case Op::kLerp: each_min(n.c, at_corners, f); [[fallthrough]];
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kLerpConstFirst: each_min(n.b, at_corners, f); [[fallthrough]];
        default: return each_min(n.a, at_corners, f);
    }
}

// The right side of a min is not asked for where the left one is no more than the least it can be. That is a bound here - which
// the figure vanilla has for it (Node::f0) is not: of a noise it is six deviations, and some can come to half as much again.
TEST(WorldgenWays, WhereAMinStopsAtItsLeftSideTheRightOneIsNoLess) {
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        const CellPlans& plans = world.cells();
        u32 at_corners = 0, by_blocks = 0;
        const auto look = [&](u32 node, bool corners) {
            const wg::Node& n = wg::kNodes[node];
            const bool min = n.op == wg::Op::kMin;
            const Ends right = ends_of(world, n.b);
            const double end = min ? right.least : right.most, room = 1e-5 * std::fabs(end);
            // What CornerGrid::eval goes by, and ChunkCells::bound.
            const double used = static_cast<double>(min ? plans.least(n.b) : plans.most(n.b));
            if (std::fabs(end) >= kAny) {
                // (Nothing is said here of what depends on x and z alone.)
            } else if (min) {
                EXPECT_LE(used, end + room) << "node " << node << (corners ? ", at corners" : ", by blocks");
            } else {
                EXPECT_GE(used, end - room) << "node " << node << (corners ? ", at corners" : ", by blocks");
            }
            ++(corners ? at_corners : by_blocks);
        };
        each_min(world.preset().final_density, false, look);
        if (!plans.veins.empty())
            for (const wg::OreVein& vein : wg::kOreVeins) {
                each_min(vein.density, false, look);
                each_min(vein.richness, false, look);
            }
        if (preset == settings::preset::kOverworld) {
            EXPECT_GT(at_corners, 0u);
            EXPECT_GT(by_blocks, 0u);
        }
    }
}

// An interpolated function at the corners of a chunk's cells is what a volume over just those has, which is how vanilla comes to
// it: every part of it sampled everywhere.
TEST(WorldgenWays, ACornerIsWhatAVolumeOfThemHas) {
    struct Place {
        i64 seed;
        u32 preset;
        i32 cx, cz;
    };
    // The first is a place where an entrance of the caves lies further down than vanilla's figure for its noise says there is
    // (-0.87 of it): 23362464, 136, 127992. A sampler that stops at the figure has -1.67 there, a volume -1.74.
    std::vector<Place> places = {{0, settings::preset::kOverworld, 23362464 >> 4, 127992 >> 4}};
    std::mt19937 random(13);
    for (u32 i = 0; i < 90; ++i)
        places.push_back({kSeed + i / 30,
                          i % 5 == 3   ? settings::preset::kNether
                          : i % 5 == 4 ? settings::preset::kEnd
                                       : settings::preset::kOverworld,
                          between(random, i % 2 ? -1800000 : -3000, i % 2 ? 1800000 : 3000),
                          between(random, i % 2 ? -1800000 : -3000, i % 2 ? 1800000 : 3000)});
    bool beyond = false;
    for (const Place& place : places) {
        const NoiseWorld world(place.seed, place.preset);
        const CellPlans& plans = world.cells();
        ASSERT_TRUE(plans.whole);
        Sampler sampler(world.noises()), by_volume(world.noises()), by_value(world.noises(), false);
        TerrainArea area;
        area.begin(world, sampler, place.cx, place.cz, 1);
        CornerGrid& grid = area.slabs[0].corners;
        const i32 around = grid.around(), count = grid.corners();
        const std::vector<u64> need(static_cast<usize>(around * around), (u64{1} << count) - 1);
        const Volume v{around,        count,         around,       place.cx * 16, world.min_y(),
                       place.cz * 16, plans.cell_xz, plans.cell_y, plans.cell_xz};
        for (u32 input = 0; input < plans.input.size(); ++input) {
            const u32 node = wg::kNodes[plans.input[input]].a;
            grid.want(input, place.cx, place.cz, need.data());
            std::vector<float> whole(v.size());
            by_volume.volume(node, whole.data(), v);
            for (i32 z = 0; z < around; ++z)
                for (i32 x = 0; x < around; ++x)
                    for (i32 y = 0; y < count; ++y) {
                        const float want = whole[v.index(x, y, z)];
                        ASSERT_EQ(bits(grid.column(input, place.cx, place.cz, x, z)[y]), bits(want))
                            << "seed " << place.seed << ", preset " << place.preset << ", input " << input << ", corner "
                            << v.block_x(x) << ", " << v.block_y(y) << ", " << v.block_z(z);
                        if (&place == &places[0] && v.block_x(x) == 23362464 && v.block_y(y) == 136 && v.block_z(z) == 127992)
                            beyond |= by_value.value(node, v.block_x(x), v.block_y(y), v.block_z(z)) - want > 0.01f;
                    }
        }
    }
    EXPECT_TRUE(beyond);  // (the place is still what it is here for)
}

TEST(WorldgenWays, ACornerIsWithinWhatItCanBe) {
    std::mt19937 random(12);
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        const CellPlans& plans = world.cells();
        ASSERT_TRUE(plans.whole);
        Sampler sampler(world.noises());
        u32 known = 0, corners = 0;
        for (u32 round = 0; round < 40; ++round) {
            const i32 cx = between(random, -2000, 2000), cz = between(random, -2000, 2000);
            TerrainArea area;
            area.begin(world, sampler, cx, cz, 1);
            CornerGrid& grid = area.slabs[0].corners;
            const i32 around = grid.around(), count = grid.corners();
            const u32 stride = grid.stride();
            std::vector<u64> need(static_cast<usize>(around * around), (u64{1} << count) - 1);
            for (u32 input = 0; input < plans.input.size(); ++input) {
                std::vector<float> least(need.size() * stride), most(need.size() * stride);
                grid.limits(input, cx, cz, need.data(), least.data(), most.data());
                grid.want(input, cx, cz, need.data());
                for (i32 z = 0; z < around; ++z)
                    for (i32 x = 0; x < around; ++x)
                        for (i32 y = 0; y < count; ++y) {
                            const usize at = static_cast<usize>(x + z * around) * stride + static_cast<usize>(y);
                            const float is = grid.column(input, cx, cz, x, z)[y];
                            ASSERT_LE(least[at], is) << "preset " << preset << ", input " << input << ", corner " << y;
                            ASSERT_GE(most[at], is) << "preset " << preset << ", input " << input << ", corner " << y;
                            known += most[at] < 0.0f || least[at] > 0.0f;
                            ++corners;
                        }
            }
        }
        EXPECT_GT(known, preset == settings::preset::kNether ? 0 : corners / 20) << preset;
    }
}

// A chunk's blocks by its cells, and in a square with others, are what they are if the density of each is sampled and each
// is asked of the aquifer in vanilla's order.
TEST(WorldgenWays, TerrainByCellsIsTerrainByBlocks) {
    std::mt19937 random(7);
    const auto by_blocks = std::make_unique<Terrain>(), by_cells = std::make_unique<Terrain>();
    const auto area = std::make_unique<TerrainArea>();
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        ASSERT_TRUE(world.quick()) << world.not_quick();
        Sampler sampler(world.noises());
        for (u32 round = 0; round < 14; ++round) {
            const i32 x0 = between(random, -2000, 2000), z0 = between(random, -2000, 2000), side = between(random, 1, 4);
            area->begin(world, sampler, x0, z0, side);
            for (u32 of = 0; of < 2; ++of) {
                const i32 cx = x0 + between(random, 0, side - 1), cz = z0 + between(random, 0, side - 1);
                const Beard beard = some_beard(random, cx, cz);
                const Beard* const bends = round % 2 ? &beard : nullptr;
                {
                    by_cells->begin(world, cx, cz);
                    NoiseChunk chunk(world, sampler, cx, cz, bends, area.get());
                    terrain_steps::noise_alone(world, chunk, *by_cells, world.default_block());
                }
                {
                    by_blocks->begin(world, cx, cz);
                    NoiseChunk chunk(world, sampler, cx, cz, bends);
                    fill_from_every_density(chunk, *by_blocks, world.default_block());
                    by_blocks->finish();
                }
                ASSERT_NO_FATAL_FAILURE(expect_same(*by_cells, *by_blocks))
                    << "preset " << preset << ", chunk " << cx << ", " << cz << (bends ? ", bent" : "");
            }
        }
    }
}

// Nine tenths of the overworld's stone lie deeper than any surface: they are laid row by row, and a rule that a new version ends
// in another way must not cost that.
TEST(WorldgenWays, TheDepthsOfTheOverworldAreLaidInBulk) {
    const NoiseWorld world(kSeed);
    ASSERT_TRUE(world.quick());
    u32 in_bulk = 0, asked = 0;
    for (const u16 biome : possible_biomes(world.preset())) {
        const Deep deep = deep_under(world, biome);
        EXPECT_NE(deep, Deep::kBlockByBlock) << world::biome_name(biome);
        (deep == Deep::kInBulk ? in_bulk : asked) += 1;
    }
    EXPECT_GE(in_bulk, 50u);
    EXPECT_LE(asked, 3u);  // (the sulfur caves, the ice caves)
}

// A chunk for every biome that is come across: the surface is a list a biome, and what is left out of it, each its own. Every
// other one has its caves in it.
TEST(WorldgenWays, TheSurfaceIsWhatTheRuleMakesOfEachBlock) {
    std::mt19937 random(9);
    const auto quick = std::make_unique<Terrain>(), plain = std::make_unique<Terrain>();
    const auto area = std::make_unique<TerrainArea>();
    const auto mask = std::make_unique<CarvingMask>();
    std::vector<u16> own(world::kMaxSections * 64);
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        Sampler climate(world.noises()), sampler(world.noises()), uncached(world.noises(), false);
        base::Bits seen;
        u32 tested = 0;
        for (u32 tried = 0; tried < (preset == settings::preset::kOverworld ? 1500 : 60); ++tried) {
            const i32 cx = between(random, -4000, 4000), cz = between(random, -4000, 4000);
            climate.reset();
            BiomeColumns columns;
            columns.begin(climate, world.generation(), cx, cz, 1, world.level_min_y(), world.level_sections());
            BiomeGrid grid;
            columns.grid(climate, cx, cz, grid, own.data());
            bool fresh = false;
            grid.present.each([&](u32 biome) { fresh |= !seen.has(biome); });
            if (tried >= 6 && !fresh) continue;
            seen.add(grid.present);
            const CarvingMask* const carved = tested++ % 2 ? mask.get() : nullptr;
            if (carved) mark_carved(world, uncached, cx, cz, *mask);
            {
                quick->begin(world, cx, cz);
                area->begin(world, sampler, cx, cz, 1);
                NoiseChunk chunk(world, sampler, cx, cz, nullptr, area.get());
                build_terrain(world, chunk, grid, carved, *quick);
            }
            {
                plain->begin(world, cx, cz);
                NoiseChunk chunk(world, sampler, cx, cz, nullptr);
                build_terrain_by_blocks(world, chunk, grid, carved, *plain);
            }
            ASSERT_NO_FATAL_FAILURE(expect_same(*quick, *plain)) << "preset " << preset << ", chunk " << cx << ", " << cz;
        }
        u32 biomes = 0;
        seen.each([&](u32) { ++biomes; });
        EXPECT_GE(biomes, preset == settings::preset::kOverworld ? 45u
                          : preset == settings::preset::kNether  ? 5u
                                                                 : 4u)
            << tested << " chunks";
    }
}

// A world that is not made the quick ways - a data pack's functions may be such - has an aquifer a chunk, asks for everything
// where vanilla asks, and samples every block. One of the jar's comes out the same.
TEST(WorldgenWays, AChunkIsTheSameWhenItIsMadeAsVanillaMakesIt) {
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset), as_vanilla(kSeed, preset, true);
        ASSERT_TRUE(world.quick() && !as_vanilla.quick());
        Twins twins(world, as_vanilla);
        std::mt19937 random(15 + preset);
        u32 of_veins = 0;
        for (u32 round = 0; round < 8; ++round) {
            const i32 cx = between(random, -4000, 4000), cz = between(random, -4000, 4000);
            ASSERT_NO_FATAL_FAILURE(twins.expect_same_chunk(random, cx, cz, round % 2))
                << "preset " << preset << ", chunk " << cx << ", " << cz;
            const Terrain& t = twins.terrain();
            for (u32 i = 0; i < t.sections * 4096; ++i)
                for (const wg::OreVein& vein : wg::kOreVeins) of_veins += t.blocks[i] == vein.filler;
        }
        if (preset == settings::preset::kOverworld) {
            EXPECT_GT(of_veins, 0u);
        }
    }
}

void expect_same(const world::GenChunk& a, const world::GenChunk& b) {
    ASSERT_EQ(a.x, b.x);
    ASSERT_EQ(a.z, b.z);
    ASSERT_EQ(a.sections_count, b.sections_count);
    for (u32 si = 0; si < a.sections_count; ++si)
        for (u32 at = 0; at < 4096; ++at)
            ASSERT_EQ(a.sections[si].get(at), b.sections[si].get(at)) << "section " << si << ", block " << at;
    for (u32 at = 0; at < a.sections_count * 4096u; ++at) ASSERT_EQ(a.biome_at(at), b.biome_at(at)) << "block " << at;
    ASSERT_TRUE(a.biomes_present == b.biomes_present);
    ASSERT_EQ(std::memcmp(a.height, b.height, sizeof a.height), 0);
    ASSERT_EQ(a.marks, b.marks);
}

// Sixteen chunks that are made from one area - its corners, its aquifers, its climate, its tunnels - are the sixteen that are
// made each from its own: with what bends the ground under a village and around a city of the depths, and where there is nothing.
TEST(WorldgenWays, AChunkOfAnAreaIsTheChunkByItself) {
    struct Case {
        u32 preset;
        const char* structure;
        i32 cx, cz;
    };
    for (const Case& at : {Case{settings::preset::kOverworld, "village_plains", 0, 0},
                           {settings::preset::kOverworld, "ancient_city", 0, 0},
                           {settings::preset::kOverworld, nullptr, -1236, 5012},
                           {settings::preset::kNether, nullptr, 44, -80},
                           {settings::preset::kEnd, nullptr, 0, 0},
                           {settings::preset::kEnd, nullptr, 1200, -936}}) {
        NoiseGenerator generator(kSeed, ported_structures(), at.preset);
        i32 cx = at.cx, cz = at.cz;
        if (at.structure) {
            Search search;
            search.wanted.push_back(static_cast<u16>(find_structure(at.structure)));
            while (!search.done) generator.locate(search);
            ASSERT_TRUE(search.found) << at.structure;
            cx = search.start.cx, cz = search.start.cz;
        }
        const i32 x0 = (cx >> 2) * 4, z0 = (cz >> 2) * 4;
        std::vector<std::unique_ptr<world::GenStarts>> squares;
        world::GenAround around;
        around.sx0 = (x0 - 8) >> world::kStartsShift, around.sz0 = (z0 - 8) >> world::kStartsShift;
        for (i32 sz = around.sz0; sz <= (z0 + 11) >> world::kStartsShift; ++sz)
            for (i32 sx = around.sx0; sx <= (x0 + 11) >> world::kStartsShift; ++sx) {
                squares.emplace_back(generator.make_starts(sx, sz));
                around.squares[(sx - around.sx0) + (sz - around.sz0) * 3] = squares.back().get();
            }
        std::unique_ptr<world::GenChunk> together[16];
        world::GenChunk* area[16];
        for (u32 i = 0; i < 16; ++i) {
            together[i] = std::make_unique<world::GenChunk>();
            area[i] = together[i].get();
        }
        generator.make_bases(x0, z0, around, area);
        for (i32 i = 0; i < 16; ++i) {
            world::GenChunk alone;
            generator.make_base(x0 + (i & 3), z0 + (i >> 2), around, alone);
            ASSERT_NO_FATAL_FAILURE(expect_same(*together[i], alone))
                << "preset " << at.preset << ", chunk " << alone.x << ", " << alone.z;
        }
    }
}

TEST(WorldgenWays, WhatIsCarvedOfAChunkIsTheSameInAnySquare) {
    const NoiseWorld world(kSeed);
    const auto alone = std::make_unique<CarvingMask>(), beside = std::make_unique<CarvingMask>();
    std::mt19937 random(8);
    CarverArea area;
    Sampler uncached(world.noises(), false);
    u32 carved = 0;
    for (u32 round = 0; round < 8; ++round) {
        const i32 x0 = between(random, -9000, 9000), z0 = between(random, -9000, 9000);
        area.begin(world, uncached, x0, z0, 4);
        for (i32 i = 0; i < 16; ++i) {
            const i32 cx = x0 + (i & 3), cz = z0 + (i >> 2);
            mark_carved(world, uncached, cx, cz, *alone);
            beside->begin(world);
            area.mark(cx, cz, *beside);
            ASSERT_EQ(alone->bits, beside->bits);
            ASSERT_EQ(std::memcmp(alone->words, beside->words, (static_cast<usize>(alone->bits) + 63) / 64 * 8), 0)
                << cx << ", " << cz;
            carved += !alone->empty();
        }
    }
    EXPECT_GT(carved, 30u);
}

// An ore for which nothing is drawn block by block is laid by rows - but for whoever keeps a log of what is set, who has it
// done one block after the other: how the golden decorations are held to vanilla's.
TEST(WorldgenWays, AnOreByRowsIsTheOreByBlocks) {
    for (const u32 preset : {settings::preset::kOverworld, settings::preset::kNether}) {
        NoiseGenerator generator(kSeed, 0, preset);
        const NoiseWorld world(kSeed, preset);
        const auto spread = std::make_unique<RegionWork>();
        const auto work = std::make_unique<FeatureWork>();
        for (const auto& [x0, z0] : {std::pair{0, 0}, {404, -1200}, {-3000, 88}}) {
            std::unique_ptr<world::GenChunk> made[2][16];
            u64 log = 0;
            for (const u32 which : {0u, 1u}) {
                world::GenChunk* area[16];
                for (u32 i = 0; i < 16; ++i) {
                    made[which][i] = std::make_unique<world::GenChunk>();
                    area[i] = made[which][i].get();
                }
                generator.make_bases(x0, z0, {}, area);
                Region region(*spread, world, area, x0, z0, 4, 4);
                if (which == 1) region.set_log(&log);
                for (i32 i = 0; i < 4; ++i) {
                    region.begin(x0 + 1 + (i & 1), z0 + 1 + (i >> 1));
                    Decorator(region, *work).decorate();
                }
                region.commit();
            }
            EXPECT_NE(log, 0u);
            for (u32 i = 0; i < 16; ++i)
                for (u32 si = 0; si < made[0][i]->sections_count; ++si)
                    for (u32 at = 0; at < 4096; ++at)
                        ASSERT_EQ(made[0][i]->sections[si].get(at), made[1][i]->sections[si].get(at))
                            << "preset " << preset << ", area " << x0 << ", " << z0 << ", chunk " << i << ", section " << si;
        }
    }
}

}  // namespace
}  // namespace worldgen
