// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/generator.hpp"

#include <memory>

#include "world/chunk_io.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/material.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/starts.hpp"

namespace worldgen {

namespace {

// What a thread makes chunks with: the contexts a chunk has in vanilla - one for its biomes, one
// for its terrain, and none (a context without caches) for the biomes the carvers ask for - and
// the terrain while it is made. Kept between chunks: nothing is allocated for the second chunk a
// thread makes.
struct Work {
    const Overworld* world;
    Sampler biomes, terrain_sampler, uncached;
    // What starts in a chunk asks the climate through one context (ChunkGenerator.createStructures);
    // the search for a stronghold's place has its own, and may come between two such questions.
    Sampler starts, column;
    RingSearch rings;
    Terrain terrain;
    References references;  // what a chunk's terrain gives way to: the starts it refers to...
    Beard beard;            // ...as a density
    BiomeGrid grid;
    CarvingMask mask;
    u16 biome[Terrain::kSections * 64];

    explicit Work(const Overworld& w)
        : world(&w),
          biomes(w.noises()),
          terrain_sampler(w.noises()),
          uncached(w.noises(), false),
          starts(w.noises()),
          column(w.noises()),
          rings(w.noises()) {}
};

Work& work_for(const Overworld& world) {
    thread_local std::unique_ptr<Work> work;
    if (!work || work->world != &world) work = std::make_unique<Work>(world);
    return *work;
}

// A chunk as the `biomes` and `terrain` statuses leave it: its cells' biomes in w.biome, and the
// terrain.
Terrain& make_terrain(Work& w, const Overworld& world, i32 cx, i32 cz, const Beard* beard) {
    w.biomes.reset();
    fill_biome_grid(w.biomes, cx, cz, settings::kMinY, Terrain::kSections, w.grid, w.biome);
    Terrain& t = w.terrain;
    t.begin(cx, cz);
    NoiseChunk chunk(world, w.terrain_sampler, cx, cz, beard);
    fill_from_noise(chunk, t);
    build_surface(world, chunk, w.grid, t);
    CarverBiomes carver_biomes{w.uncached};
    carve(world, chunk, carver_biomes, w.mask, t);
    return t;
}

}  // namespace

bool OverworldGenerator::spawn_origin(i32& x, i32& z) {
    Work& w = work_for(world_);
    worldgen::spawn_origin(w.biomes, x, z);
    return true;
}

world::GenStarts* OverworldGenerator::make_starts(i32 sx, i32 sz) {
    Work& w = work_for(world_);
    StartsBuilder made;
    for (i32 x = 0; x < 1 << world::kStartsShift; ++x)
        for (i32 z = 0; z < 1 << world::kStartsShift; ++z) {
            // ChunkGenerator.createStructures: one climate sampler for everything the chunk tries.
            w.starts.reset();
            StartClimate climate{w.starts};
            StartContext chunk{
                world_, placements_, climate, w.column, (sx << world::kStartsShift) + x, (sz << world::kStartsShift) + z, made};
            create_structures(
                placements_, world_.seed(), chunk.cx, chunk.cz, w.rings,
                [](void* ctx, u32 structure) { return make_start(*static_cast<StartContext*>(ctx), structure); }, &chunk);
        }
    auto* square = new world::GenStarts{sx, sz, {}};
    if (!made.empty()) square->bytes = made.finish();
    return square;
}

void OverworldGenerator::make_base(i32 cx, i32 cz, const world::GenAround& around, world::GenChunk& out) {
    namespace wg = proto::gen::worldgen;
    namespace hm = world::heightmap;
    Work& w = work_for(world_);
    // (NoiseBasedChunkGenerator.createNoiseChunk: the terrain gives way to what stands in the chunk.)
    const Beard* beard = nullptr;
    if (placements_.any()) {
        w.references.collect(around, cx, cz);
        collect_beard(w.references, cx, cz, w.beard);
        beard = &w.beard;
    }
    const Terrain& t = make_terrain(w, world_, cx, cz, beard);
    out.x = cx;
    out.z = cz;
    out.sections_count = static_cast<u8>(Terrain::kSections);
    out.version = 0;
    out.decorated = false;
    for (u32 si = 0; si < Terrain::kSections; ++si) out.sections[si].assign(out.alloc, &t.blocks[si * 4096]);
    std::copy(std::begin(w.biome), std::end(w.biome), out.cells);
    out.biomes_present[0] = out.biomes_present[1] = 0;
    for (const u16 biome : w.biome) out.biomes_present[biome >> 6] |= u64{1} << (biome & 63);

    // The two heightmaps the terrain was made by stay as they are; the four a chunk keeps are
    // counted now, each column from the top down to the first block that counts for it.
    const i32 top = (t.highest_filled_section() + 1) * 16 + settings::kMinY;
    for (u32 i = 0; i < 256; ++i) {
        const i32 x = static_cast<i32>(i & 15), z = static_cast<i32>(i >> 4);
        out.height[hm::kWorldSurfaceWg][i] = static_cast<i16>(t.world_surface_wg[i] - settings::kMinY);
        out.height[hm::kOceanFloorWg][i] = static_cast<i16>(t.ocean_floor_wg[i] - settings::kMinY);
        u32 open = wg::kWorldSurface | wg::kOceanFloor | wg::kMotionBlocking | wg::kMotionBlockingNoLeaves;
        for (const u32 type : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
            out.height[type][i] = 0;
        for (i32 y = top - 1; y >= settings::kMinY && open; --y) {
            const u32 found = wg::kHeightmaps[t.block(x, y, z)] & open;
            if (!found) continue;
            for (const u32 type : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
                if (found >> type & 1) out.height[type][i] = static_cast<i16>(y + 1 - settings::kMinY);
            open &= ~found;
        }
    }

    // What is to be let flow when the chunk first ticks, section by section.
    out.marks.clear();
    for (u32 si = 0; si < Terrain::kSections; ++si)
        for (const u16 mark : t.post_process[si]) out.marks.push_back(si << 12 | mark);
    out.block_ticks.clear();
    out.fluid_ticks.clear();
    out.block_entities.clear();
    out.tags.clear();
    out.notes.clear();
    out.entities.clear();
    out.entity_count = 0;
}

void OverworldGenerator::decorate(world::GenChunk* const* area, i32 x0, i32 z0, u32 pass, const world::GenAround& around) {
    // What a thread decorates with: three megabytes of blocks spread out, kept from one area to the next.
    struct Decoration {
        RegionWork region;
        FeatureWork features;
        References starts;
    };
    thread_local std::unique_ptr<Decoration> work;
    if (!work) work = std::make_unique<Decoration>();
    Region region(work->region, world_, area, x0, z0, 4, 4);
    for (i32 i = 0; i < 4; ++i) {
        const i32 cx = x0 + 1 + (i & 1), cz = z0 + 1 + (i >> 1);
        region.begin(cx, cz);
        Decorator decorator(region, work->features);
        if (placements_.any()) {
            // (The `structure_references` status: what the chunk refers to follows from what starts around it.)
            work->starts.collect(around, cx, cz);
            decorator.set_starts(&work->starts);
        }
        decorator.decorate();
    }
    region.commit();
    for (u32 i = 0; i < 16; ++i) {
        DCHECK(area[i]->version == pass - 1);
        area[i]->version = static_cast<u8>(pass);
    }
}

bool OverworldGenerator::generate_whole(world::LoadedChunk& out) {
    DCHECK(out.chunk.sections_count == Terrain::kSections);
    world::GenChunk made;
    make_base(out.chunk.x, out.chunk.z, world::GenAround{}, made);
    world::finish_chunk(made, out);
    return true;
}

}  // namespace worldgen
