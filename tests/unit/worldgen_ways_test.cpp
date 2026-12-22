// SPDX-License-Identifier: GPL-3.0-or-later
// World generation computes much of what vanilla computes in another way: eight points at a time, a cell of sixteen chunks at
// once, only where something hangs on it. The golden tests hold what comes out to vanilla's own answers, for the places they were
// recorded at. Here each such way is held to the plain one beside it, bit for bit, at many places more.
#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "world/block.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/material.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {
namespace {

namespace wg = proto::gen::worldgen;

constexpr i64 kSeed = -7319042;

i32 between(std::mt19937& random, i32 low, i32 high) { return std::uniform_int_distribution<i32>(low, high)(random); }

// (A nought is a nought: which sign it has is where the two ways may differ, and nothing asks.)
u32 bits(float v) { return std::bit_cast<u32>(v == 0.0f ? 0.0f : v); }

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
        const u32 id = static_cast<u32>(between(random, 0, static_cast<i32>(wg::noise::kCount) + 2));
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
        if (p.aquifers) nodes.push_back(wg::root::kAquiferSurfaceLevel);
        for (const u32 node : nodes) {
            if (p.aquifers) {
                EXPECT_TRUE(same_either_way(node)) << node;
            }
            if (!same_either_way(node)) continue;
            for (u32 round = 0; round < 12; ++round) {
                const i32 step = round % 2 ? 4 : 1;
                const Volume v{between(random, 1, 6),
                               uniform_in_y(node) ? 1 : between(random, 1, 9),
                               between(random, 1, 6),
                               between(random, -9999, 9999) * 4,
                               uniform_in_y(node) ? 0 : between(random, -16, 60) * 4,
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
        const u32 root = settings::kPresets[preset].climate_root;
        i32 last = kNoLeaf;
        for (u32 i = 0; i < 60000; ++i) {
            ClimateTarget t{{parameter(), parameter(), parameter(), parameter(), parameter(), parameter(), 0}};
            if (preset == settings::preset::kNether) t.v[2] = t.v[3] = t.v[4] = t.v[5] = 0;
            const i32 want = climate_search_tree(t, last, root);
            ASSERT_EQ(climate_search(t, last, root), want) << "search " << i << " from leaf " << last;
            last = random() % 16 ? want : kNoLeaf;  // (what was found before stays where two are as near)
        }
    }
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
        fill_biome_grid(climate, world.preset(), cx, cz, world.level_min_y(), world.level_sections(), grid, own.data());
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

Beard some_beard(std::mt19937& random, i32 cx, i32 cz) {
    Beard beard;
    const auto near = [&](i32 chunk) { return chunk * 16 + between(random, -20, 30); };
    const i32 ground = between(random, -40, 90);
    for (i32 i = between(random, 1, 8); i > 0; --i) {
        const i32 x = near(cx), y = ground + between(random, -12, 12), z = near(cz);
        beard.add({x, y, z, x + between(random, 0, 14), y + between(random, 0, 20), z + between(random, 0, 14)},
                  static_cast<Beard::Adjustment>(between(random, 0, 4)), between(random, -2, 6));
    }
    for (i32 i = between(random, 0, 9); i > 0; --i) beard.add_junction(near(cx), ground + between(random, -8, 8), near(cz));
    return beard;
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

void expect_same(const Terrain& a, const Terrain& b) {
    ASSERT_EQ(std::memcmp(a.blocks, b.blocks, usize{a.sections} * 4096 * 2), 0);
    ASSERT_EQ(std::memcmp(a.world_surface_wg, b.world_surface_wg, sizeof a.world_surface_wg), 0);
    ASSERT_EQ(std::memcmp(a.ocean_floor_wg, b.ocean_floor_wg, sizeof a.ocean_floor_wg), 0);
    for (u32 si = 0; si < a.sections; ++si) ASSERT_EQ(a.post_process[si], b.post_process[si]) << "marks of section " << si;
}

// A chunk's blocks by its cells, and in a square with others, are what they are if the density of each is sampled and each
// is asked of the aquifer in vanilla's order.
// What a noise can come to is what a noise in the terrain is left out by: nothing may ever lie beyond.
TEST(WorldgenWays, NoNoiseComesToMoreThanItCan) {
    std::mt19937 random(11);
    std::uniform_real_distribution<double> anywhere(-500.0, 500.0);
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        float nearest = 0.0f;
        for (u32 id = 0; id < wg::noise::kCount + 3; ++id) {
            const Noise& noise = world.noises().sampled(id);
            for (u32 round = 0; round < 3000; ++round) {
                const float v = std::fabs(noise.get(anywhere(random), anywhere(random), anywhere(random)));
                ASSERT_LE(v, world.cells().noise_most(id)) << "noise " << id;
                if (noise.count) nearest = std::max(nearest, v / world.cells().noise_most(id));
            }
        }
        EXPECT_GT(nearest, 0.5f);  // (and it is no idle bound)
    }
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
            const i32 around = area.corners.around(), count = area.corners.corners();
            const u32 stride = area.corners.limits_stride();
            std::vector<u64> need(static_cast<usize>(around * around), (u64{1} << count) - 1);
            for (u32 input = 0; input < plans.inputs; ++input) {
                std::vector<float> least(need.size() * stride), most(need.size() * stride);
                area.corners.limits(input, cx, cz, need.data(), least.data(), most.data());
                area.corners.want(input, cx, cz, need.data());
                for (i32 z = 0; z < around; ++z)
                    for (i32 x = 0; x < around; ++x)
                        for (i32 y = 0; y < count; ++y) {
                            const usize at = static_cast<usize>(x + z * around) * stride + static_cast<usize>(y);
                            const float is = area.corners.column(input, cx, cz, x, z)[y];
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

TEST(WorldgenWays, TerrainByCellsIsTerrainByBlocks) {
    std::mt19937 random(7);
    const auto by_blocks = std::make_unique<Terrain>(), by_cells = std::make_unique<Terrain>();
    const auto area = std::make_unique<TerrainArea>();
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        ASSERT_TRUE(world.cells().whole);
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
                    fill_from_noise(chunk, *by_cells);
                }
                {
                    by_blocks->begin(world, cx, cz);
                    NoiseChunk chunk(world, sampler, cx, cz, bends);
                    fill_from_every_density(chunk, *by_blocks);
                }
                ASSERT_NO_FATAL_FAILURE(expect_same(*by_cells, *by_blocks))
                    << "preset " << preset << ", chunk " << cx << ", " << cz << (bends ? ", bent" : "");
            }
        }
    }
}

// A chunk for every biome that is come across: the surface is a list a biome, and what is left out of it, each its own.
TEST(WorldgenWays, TheSurfaceIsWhatTheRuleMakesOfEachBlock) {
    std::mt19937 random(9);
    const auto quick = std::make_unique<Terrain>(), plain = std::make_unique<Terrain>();
    const auto area = std::make_unique<TerrainArea>();
    std::vector<u16> own(Terrain::kMaxSections * 64);
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        const NoiseWorld world(kSeed, preset);
        Sampler climate(world.noises()), sampler(world.noises());
        u64 seen[2] = {};
        u32 tested = 0;
        for (u32 tried = 0; tried < (preset == settings::preset::kOverworld ? 1500 : 60); ++tried) {
            const i32 cx = between(random, -4000, 4000), cz = between(random, -4000, 4000);
            climate.reset();
            BiomeColumns columns;
            columns.begin(climate, world.preset(), cx, cz, 1, world.level_min_y(), world.level_sections());
            BiomeGrid grid;
            columns.grid(climate, cx, cz, grid, own.data());
            if (tried >= 6 && !(grid.present[0] & ~seen[0]) && !(grid.present[1] & ~seen[1])) continue;
            seen[0] |= grid.present[0], seen[1] |= grid.present[1];
            ++tested;
            {
                quick->begin(world, cx, cz);
                area->begin(world, sampler, cx, cz, 1);
                NoiseChunk chunk(world, sampler, cx, cz, nullptr, area.get());
                fill_from_noise(chunk, *quick);
                build_surface(world, chunk, grid, *quick);
            }
            {
                plain->begin(world, cx, cz);
                NoiseChunk chunk(world, sampler, cx, cz, nullptr);
                fill_from_every_density(chunk, *plain);
                build_surface_by_blocks(world, chunk, grid, *plain);
            }
            ASSERT_NO_FATAL_FAILURE(expect_same(*quick, *plain)) << "preset " << preset << ", chunk " << cx << ", " << cz;
        }
        const int biomes = std::popcount(seen[0]) + std::popcount(seen[1]);
        EXPECT_GE(biomes, preset == settings::preset::kOverworld ? 45
                          : preset == settings::preset::kNether  ? 5
                                                                 : 4)
            << tested << " chunks";
    }
}

TEST(WorldgenWays, WhatIsCarvedOfAChunkIsTheSameInAnySquare) {
    const NoiseWorld world(kSeed);
    const auto alone = std::make_unique<CarvingMask>(), beside = std::make_unique<CarvingMask>();
    std::mt19937 random(8);
    CarverArea area;
    u32 carved = 0;
    for (u32 round = 0; round < 8; ++round) {
        const i32 x0 = between(random, -9000, 9000), z0 = between(random, -9000, 9000);
        area.begin(world, x0, z0, 4);
        for (i32 i = 0; i < 16; ++i) {
            const i32 cx = x0 + (i & 3), cz = z0 + (i >> 2);
            mark_carved(world, cx, cz, *alone);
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
