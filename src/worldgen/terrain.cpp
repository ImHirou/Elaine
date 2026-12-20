// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/terrain.hpp"

#include "world/block.hpp"
#include "worldgen/beard.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;

namespace {

Sampler& reset(Sampler& s) {
    s.reset();
    return s;
}

}  // namespace

NoiseWorld::NoiseWorld(i64 seed, u32 preset)
    : seed_(seed), zoom_seed_(obfuscate_seed(seed)), preset_(&wg::kPresets[preset]), noises_(seed, preset) {
    for (u32 i = 0; i < wg::random_name::kCount; ++i)
        randoms_[i] = noises_.random_factory(wg::kRandomNameText[i], {wg::kRandomNames[i].lo, wg::kRandomNames[i].hi});
    // MaterialSystem.generateBands, drawn from the source of "minecraft:clay_bands" itself.
    namespace sf = wg::surface;
    const wg::Hash& name = wg::kRandomNames[wg::random_name::kClayBands];
    WorldRandom r = noises_.random().from_hash_of(wg::kRandomNameText[wg::random_name::kClayBands], {name.lo, name.hi});
    constexpr i32 kBands = 192;
    std::fill(std::begin(clay_bands_), std::end(clay_bands_), sf::kTerracotta);
    for (i32 i = 0; i < kBands; ++i) {
        i += r.next_int(5) + 1;
        if (i < kBands) clay_bands_[i] = sf::kOrangeTerracotta;
    }
    const auto make_bands = [&](i32 base_width, u16 state) {
        const i32 count = r.next_int_between_inclusive(6, 15);
        for (i32 i = 0; i < count; ++i) {
            const i32 width = base_width + r.next_int(3), start = r.next_int(kBands);
            for (i32 p = 0; start + p < kBands && p < width; ++p) clay_bands_[start + p] = state;
        }
    };
    make_bands(1, sf::kYellowTerracotta);
    make_bands(2, sf::kBrownTerracotta);
    make_bands(1, sf::kRedTerracotta);
    const i32 white = r.next_int_between_inclusive(9, 15);
    for (i32 i = 0, start = 0; i < white && start < kBands; ++i, start += r.next_int(16) + 4) {
        clay_bands_[start] = sf::kWhiteTerracotta;
        if (start - 1 > 0 && r.next_boolean()) clay_bands_[start - 1] = sf::kLightGrayTerracotta;
        if (start + 1 < kBands && r.next_boolean()) clay_bands_[start + 1] = sf::kLightGrayTerracotta;
    }
}

i32 Terrain::highest_filled_section() const {
    for (i32 s = static_cast<i32>(sections) - 1; s >= 0; --s)
        for (u32 i = 0; i < 4096; ++i)
            if (!world::is_air(blocks[static_cast<u32>(s) * 4096 + i])) return s;
    return -1;
}

void Terrain::begin(const NoiseWorld& world, i32 cx, i32 cz) {
    chunk_x = cx;
    chunk_z = cz;
    min_y = world.level_min_y();
    sections = world.level_sections();
    std::fill_n(blocks, sections * 4096, world::kAir);
    std::fill(std::begin(world_surface_wg), std::end(world_surface_wg), min_y);
    std::fill(std::begin(ocean_floor_wg), std::end(ocean_floor_wg), min_y);
    for (std::vector<u16>& marks : post_process) marks.clear();
}

// Heightmap.update: a block that counts raises the column to above itself; one that does not,
// set where the column's top was, lets the column fall to the next that does.
void Terrain::update_heightmap(i32* map, u8 bit, i32 x, i32 y, i32 z, u16 state) {
    i32& first = map[x + z * 16];
    if (y <= first - 2) return;
    if (wg::kHeightmaps[state] & bit) {
        if (y >= first) first = y + 1;
    } else if (first - 1 == y) {
        for (i32 below = y - 1; below >= min_y; --below) {
            if (wg::kHeightmaps[block(x, below, z)] & bit) {
                first = below + 1;
                return;
            }
        }
        first = min_y;
    }
}

void Terrain::set_block(i32 x, i32 y, i32 z, u16 state) {
    blocks[index(x, y, z)] = state;
    update_heightmap(ocean_floor_wg, wg::kOceanFloorWg, x, y, z, state);
    update_heightmap(world_surface_wg, wg::kWorldSurfaceWg, x, y, z, state);
}

void Terrain::mark_post_process(i32 x, i32 y, i32 z) {
    post_process[static_cast<u32>(y - min_y) >> 4].push_back(static_cast<u16>(x | (y & 15) << 4 | z << 8));
}

NoiseChunk::NoiseChunk(const NoiseWorld& world, Sampler& sampler, i32 chunk_x, i32 chunk_z, const Beard* beard)
    : world_(world),
      sampler_(reset(sampler)),
      volume_{16, world.height(), 16, chunk_x * 16, world.min_y(), chunk_z * 16},
      aquifer_(sampler_, world, volume_) {
    if (beard && !beard->empty()) sampler_.bind_beard(beard);
}

void fill_from_noise(NoiseChunk& chunk, Terrain& terrain) {
    const Volume& v = chunk.volume();
    Sampler& sampler = chunk.sampler();
    Aquifer& aquifer = chunk.aquifer();
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    float* density = scratch.take(v.size());
    sampler.volume(chunk.world().preset().final_density, density, v);
    const u16 default_block = chunk.world().default_block();
    // Column by column, from the top down - the order the aquifer is asked in, which is the
    // order its cells and the context's caches come to hold what they hold.
    for (i32 z = 0; z < v.size_z; ++z) {
        const i32 block_z = v.block_z(z);
        for (i32 x = 0; x < v.size_x; ++x) {
            const i32 block_x = v.block_x(x);
            for (i32 y = v.size_y - 1; y >= 0; --y) {
                const i32 block_y = v.block_y(y);
                const u32 substance =
                    aquifer.compute_substance(block_x, block_y, block_z, static_cast<double>(density[v.index(x, y, z)]));
                const u16 state = substance == Aquifer::kSolid ? default_block : static_cast<u16>(substance);
                if (state == world::kAir) continue;
                terrain.set_block(x, block_y, z, state);
                if (aquifer.should_schedule_fluid_update() && (world::flags_of(state) & world::state::kHasFluid))
                    terrain.mark_post_process(x, block_y, z);
            }
        }
    }
    scratch.release(mark);
}

namespace {

// iterateNoiseColumn: `block(y, state)` for every block from the top down, until it says to stop.
template <class F>
void iterate_column(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, F&& block) {
    sampler.reset();
    const Volume v{1, world.height(), 1, x, world.min_y(), z};
    Aquifer aquifer(sampler, world, v);
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    float* density = scratch.take(v.size());
    sampler.volume(world.preset().final_density, density, v);
    for (i32 y = v.size_y - 1; y >= 0; --y) {
        const i32 block_y = v.block_y(y);
        const u32 substance = aquifer.compute_substance(x, block_y, z, static_cast<double>(density[v.index(0, y, 0)]));
        if (block(block_y, substance == Aquifer::kSolid ? world.default_block() : static_cast<u16>(substance))) break;
    }
    scratch.release(mark);
}

}  // namespace

i32 base_height(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, u8 heightmap) {
    // (ChunkGenerator.getBaseHeight: "orElse(heightAccessor.getMinY())" - the dimension's.)
    i32 height = world.level_min_y();
    iterate_column(world, sampler, x, z, [&](i32 y, u16 state) {
        if (!(wg::kHeightmaps[state] & heightmap)) return false;
        height = y + 1;
        return true;
    });
    return height;
}

void base_column(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, u16* out) {
    iterate_column(world, sampler, x, z, [&](i32 y, u16 state) {
        out[y - world.min_y()] = state;
        return false;
    });
}

}  // namespace worldgen
