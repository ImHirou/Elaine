// SPDX-License-Identifier: GPL-3.0-or-later
// terrain_dump <seed> <out>, the chunks to make on stdin ("x z" a line): the overworld's terrain
// as src/worldgen makes it, a chunk as the last step of vanilla's `terrain` status leaves it -
// for tools/vanilla/terrain_probe.py, which holds it against what a vanilla server saved.
//
// --pack <a folder or a .zip>, any number of them: with those data packs, as a server that starts with them (packs_of.hpp).
//
// The file, little-endian: "TERRDMP3", i64 seed, u32 chunks, u32 biomes and the name of each by its number (u32 length, the
// bytes); of each chunk
//   i32 x, z
//   u16 biome[sections * 64]      a cell's, by section and in it y << 4 | z << 2 | x
//   u8  tied[sections * 64]       1: another biome is exactly as near that cell's climate
//   i32 world_surface_wg[256], ocean_floor_wg[256]   the first free block, by x + z * 16
//   u32 marks, u32 packed bytes, u32 packed bytes of the biomes
//   u32 mark[marks]               section << 12 | x | y << 4 | z << 8, in the order of marking
//   the blocks, deflated: u16 state[sections * 4096], by section and in it y << 8 | z << 4 | x
//   the biome of every block, deflated, the same way
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "item/components.hpp"
#include "packs_of.hpp"
#include "world/region.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/material.hpp"
#include "worldgen/terrain.hpp"

using namespace worldgen;

namespace {

template <class T>
void put(std::vector<u8>& out, const T* values, usize count) {
    const u8* bytes = reinterpret_cast<const u8*>(values);
    out.insert(out.end(), bytes, bytes + count * sizeof(T));  // (x86-64: the bytes are little-endian as they lie)
}

}  // namespace

int main(int argc, char** argv) {
    item::Patches stacks;  // (what a pack's loot tables and recipes are made of)
    const item::ThreadPatches this_threads(stacks);
    const PacksOf packs(argc, argv);
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <seed> <out>   (chunks on stdin: \"x z\" a line)\n", argv[0]);
        return 2;
    }
    const i64 seed = std::strtoll(argv[1], nullptr, 10);
    std::vector<std::pair<i32, i32>> wanted;
    for (int x, z; std::scanf("%d %d", &x, &z) == 2;) wanted.push_back({x, z});

    // WORLDGEN_PRESET=nether|end: that dimension's generator (the overworld's without it).
    u32 preset = settings::preset::kOverworld;
    if (const char* name = std::getenv("WORLDGEN_PRESET"); name && (preset = preset_named(name)) == ~0u) {
        std::fprintf(stderr, "WORLDGEN_PRESET=%s: no such preset\n", name);
        return 2;
    }
    const NoiseWorld world(seed, preset);
    const u32 sections = world.level_sections();
    Sampler sampler(world.noises()), climate(world.noises()), uncached(world.noises(), false);
    const auto terrain = std::make_unique<Terrain>();
    const auto grid = std::make_unique<BiomeGrid>();
    const auto mask = std::make_unique<CarvingMask>();
    const u32 kCells = sections * 64;
    std::vector<u16> own(kCells), again(kCells), of_blocks(usize{sections} * 4096);
    std::vector<u8> tied(kCells), packed, packed_biomes, out;
    out.insert(out.end(), {'T', 'E', 'R', 'R', 'D', 'M', 'P', '3'});
    put(out, &seed, 1);
    const u32 count = static_cast<u32>(wanted.size());
    put(out, &count, 1);
    const std::span<const std::string_view> names = proto::reg::registries[proto::reg::worldgen_biome::kRegistry].all();
    const u32 biomes = static_cast<u32>(names.size());
    put(out, &biomes, 1);
    for (const std::string_view name : names) {
        const u32 length = static_cast<u32>(name.size());
        put(out, &length, 1), put(out, name.data(), length);
    }
    // As NoiseGenerator::make_bases makes chunks (worldgen/generator.cpp): of what a square of sixteen shares.
    const auto square = [](const std::pair<i32, i32>& chunk) { return std::pair(chunk.first >> 2, chunk.second >> 2); };
    std::ranges::stable_sort(wanted, {}, square);
    TerrainArea area;
    CarverArea carvers;
    std::pair<i32, i32> begun{INT32_MAX, INT32_MAX};
    for (const auto& [cx, cz] : wanted) {
        if (const auto its = square({cx, cz}); its != begun) {
            begun = its;
            area.begin(world, sampler, its.first * 4, its.second * 4, 4);
            carvers.begin(world, uncached, its.first * 4, its.second * 4, 4);
        }
        terrain->begin(world, cx, cz);
        climate.reset();
        fill_biome_grid(climate, world.generation(), cx, cz, world.level_min_y(), sections, *grid, own.data());
        NoiseChunk chunk(world, sampler, cx, cz, nullptr, &area);
        mask->begin(world);
        carvers.mark(cx, cz, *mask);
        build_terrain(world, chunk, *grid, mask.get(), *terrain);
        const ZoomedBiomes zoomed(*grid, world.zoom_seed());
        for (u32 s = 0; s < sections; ++s) {
            u16 one, *const its = of_blocks.data() + usize{s} * 4096;
            if (!zoomed.section(s, one, its)) std::fill_n(its, 4096, one);
        }
        climate.reset();
        fill_biomes(climate, world.generation(), cx, cz, world.level_min_y(), sections, again.data(), tied.data());

        const i32 at[2] = {cx, cz};
        put(out, at, 2);
        put(out, own.data(), kCells);
        put(out, tied.data(), kCells);
        put(out, terrain->world_surface_wg, 256);
        put(out, terrain->ocean_floor_wg, 256);
        std::vector<u32> marks;
        for (u32 s = 0; s < sections; ++s)
            for (const u16 mark : terrain->post_process[s]) marks.push_back(s << 12 | mark);
        world::deflate_bytes({reinterpret_cast<const u8*>(terrain->blocks), usize{sections} * 4096 * sizeof(u16)}, packed);
        world::deflate_bytes({reinterpret_cast<const u8*>(of_blocks.data()), of_blocks.size() * sizeof(u16)}, packed_biomes);
        const u32 sizes[3] = {static_cast<u32>(marks.size()), static_cast<u32>(packed.size()),
                              static_cast<u32>(packed_biomes.size())};
        put(out, sizes, 3);
        put(out, marks.data(), marks.size());
        put(out, packed.data(), packed.size());
        put(out, packed_biomes.data(), packed_biomes.size());
    }
    std::FILE* f = std::fopen(argv[2], "wb");
    if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size() || std::fclose(f) != 0) {
        std::fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    return 0;
}
