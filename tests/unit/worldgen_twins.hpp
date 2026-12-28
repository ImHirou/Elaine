// SPDX-License-Identifier: GPL-3.0-or-later
// A world and its plain twin: a chunk made the quick ways and as vanilla makes it (NoiseWorld::quick), held against each other
// step by step - whatever preset they are of, the jar's or a data pack's.
#pragma once

#include <gtest/gtest.h>

#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "worldgen/beard.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/material.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen_twins {

using namespace worldgen;

inline i32 between(std::mt19937& random, i32 low, i32 high) { return std::uniform_int_distribution<i32>(low, high)(random); }

// What some structures about a chunk would add to its density.
inline Beard some_beard(std::mt19937& random, i32 cx, i32 cz) {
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

inline void expect_same(const Terrain& a, const Terrain& b) {
    ASSERT_EQ(std::memcmp(a.blocks, b.blocks, usize{a.sections} * 4096 * 2), 0);
    ASSERT_EQ(std::memcmp(a.world_surface_wg, b.world_surface_wg, sizeof a.world_surface_wg), 0);
    ASSERT_EQ(std::memcmp(a.ocean_floor_wg, b.ocean_floor_wg, sizeof a.ocean_floor_wg), 0);
    for (u32 si = 0; si < a.sections; ++si) ASSERT_EQ(a.post_process[si], b.post_process[si]) << "marks of section " << si;
}

// A chunk of both, by itself: its biomes, its blocks, its surface, its caves; and how high the ground of some of its columns is.
class Twins {
  public:
    Twins(const NoiseWorld& quick, const NoiseWorld& plain) : of_{&quick, &plain} {
        for (u32 i = 0; i < 2; ++i) made_[i] = std::make_unique<Terrain>(), grid_[i] = std::make_unique<BiomeGrid>();
    }
    const Terrain& terrain() const { return *made_[0]; }

    void expect_same_chunk(std::mt19937& random, i32 cx, i32 cz, bool bent) {
        const NoiseWorld& world = *of_[0];
        if (world.height() <= 0) return;
        const Beard beard = some_beard(random, cx, cz);
        const u32 sections = world.level_sections();
        std::vector<u16> own[2];
        Sampler climate[2] = {Sampler(of_[0]->noises()), Sampler(of_[1]->noises())};
        for (u32 i = 0; i < 2; ++i) {
            own[i].resize(sections * 64);
            fill_biome_grid(climate[i], of_[i]->generation(), cx, cz, world.level_min_y(), sections, *grid_[i], own[i].data());
            made_[i]->begin(*of_[i], cx, cz);
        }
        ASSERT_EQ(own[0], own[1]) << "its biomes";
        Sampler sampler[2] = {Sampler(of_[0]->noises()), Sampler(of_[1]->noises())};
        NoiseChunk quick(*of_[0], sampler[0], cx, cz, bent ? &beard : nullptr);
        // (Each has what a thread works with to itself: the one is done before the other begins.)
        const auto rest = [&](u32 i, NoiseChunk& chunk) {
            fill_from_noise(chunk, *made_[i]);
            *filled_[i] = *made_[i];
            build_surface(*of_[i], chunk, *grid_[i], *made_[i]);
            *surfaced_[i] = *made_[i];
            Sampler uncached(of_[i]->noises(), false);
            CarverBiomes biomes{uncached, of_[i]->generation()};
            carve(*of_[i], chunk, biomes, *mask_, *made_[i]);
        };
        rest(0, quick);
        NoiseChunk plain(*of_[1], sampler[1], cx, cz, bent ? &beard : nullptr);
        rest(1, plain);
        ASSERT_NO_FATAL_FAILURE(expect_same(*filled_[0], *filled_[1])) << "when it is filled";
        ASSERT_NO_FATAL_FAILURE(expect_same(*surfaced_[0], *surfaced_[1])) << "when its surface is built";
        ASSERT_NO_FATAL_FAILURE(expect_same(*made_[0], *made_[1])) << "when its caves are carved";
        for (u32 k = 0; k < 4; ++k) {
            const i32 x = cx * 16 + between(random, 0, 15), z = cz * 16 + between(random, 0, 15);
            for (const u8 heightmap : {proto::gen::worldgen::kWorldSurfaceWg, proto::gen::worldgen::kOceanFloorWg})
                ASSERT_EQ(base_height(*of_[0], sampler[0], x, z, heightmap), base_height(*of_[1], sampler[1], x, z, heightmap))
                    << "the ground at " << x << ", " << z;
        }
    }

    // Chunks of a square, that are made from what they share (TerrainArea, CarverArea), each with other structures about it or
    // with none: the ones that each is by itself.
    void expect_same_square(std::mt19937& random, i32 cx, i32 cz, i32 side) {
        const NoiseWorld& world = *of_[0];
        if (world.height() <= 0) return;
        const u32 sections = world.level_sections();
        std::vector<u16> own(sections * 64);
        Sampler climate(world.noises()), sampler[2] = {Sampler(of_[0]->noises()), Sampler(of_[1]->noises())};
        TerrainArea area;
        area.begin(world, sampler[0], cx, cz, side);
        Sampler uncached[2] = {Sampler(of_[0]->noises(), false), Sampler(of_[1]->noises(), false)};
        CarverArea carvers;
        carvers.begin(world, uncached[0], cx, cz, side);
        for (i32 i = 0; i < side * side; ++i) {
            const i32 x = cx + i % side, z = cz + i / side;
            const Beard beard = some_beard(random, x, z);
            const bool bent = i % 2 == 0;  // (every other one, so that each has a neighbour of the other kind made before it)
            fill_biome_grid(climate, world.generation(), x, z, world.level_min_y(), sections, *grid_[0], own.data());
            for (u32 k = 0; k < 2; ++k) {
                made_[k]->begin(*of_[k], x, z);
                NoiseChunk chunk(*of_[k], sampler[k], x, z, bent ? &beard : nullptr, k == 0 ? &area : nullptr);
                fill_from_noise(chunk, *made_[k]);
                build_surface(*of_[k], chunk, *grid_[0], *made_[k]);
                CarverBiomes biomes{uncached[k], of_[k]->generation()};
                if (k == 0)
                    carve(*of_[k], chunk, carvers, biomes, *mask_, *made_[k]);
                else
                    carve(*of_[k], chunk, biomes, *mask_, *made_[k]);
            }
            ASSERT_NO_FATAL_FAILURE(expect_same(*made_[0], *made_[1])) << "chunk " << i << " of a square";
        }
    }

  private:
    const NoiseWorld* of_[2];
    std::unique_ptr<Terrain> made_[2], filled_[2] = {std::make_unique<Terrain>(), std::make_unique<Terrain>()},
                                       surfaced_[2] = {std::make_unique<Terrain>(), std::make_unique<Terrain>()};
    std::unique_ptr<BiomeGrid> grid_[2];
    std::unique_ptr<CarvingMask> mask_ = std::make_unique<CarvingMask>();
};

}  // namespace worldgen_twins
