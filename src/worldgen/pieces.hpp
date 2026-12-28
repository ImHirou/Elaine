// SPDX-License-Identifier: GPL-3.0-or-later
// The structures that are made by code: how each starts, and what placing its pieces in a chunk
// does (the classes under net.minecraft.world.level.levelgen.structure.structures of the 26.3 jar,
// StructurePiece and StructureStart).
//
// A structure starts in one step, from the seed and the chunk alone (Structure.generate): it asks
// about the climate and about columns of terrain, finds a place, and makes its pieces - boxes with
// a direction and a few numbers. They go into the square of starts (worldgen/starts.hpp) and are
// never changed. Placing comes later and chunk by chunk (StructureStart.placeInChunk): every chunk
// a piece reaches into places the part of the piece that lies in it, with a source seeded for the
// structure and the chunk, reading and writing the world as it is by then.
//
// In vanilla a piece is an object that placing changes - the height a temple finds for itself the
// first time, the chest it has set. Here what one chunk's placing learns and the next one's needs
// is left in the chunks (world::GenNote); a piece that fits into one chunk needs none.
#pragma once

#include <span>

#include "nbt/nbt.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/starts.hpp"
#include "worldgen/structure.hpp"

namespace worldgen {

// What a world stands on that no noise makes, for who asks for a column of it (FlatLevelSource.getBaseHeight, getBaseColumn): the
// states of its layers, from the bottom of the world up; none of the void.
struct Ground {
    std::span<const u16> layers;  // FlatLevelGeneratorSettings.getLayers: air for one that a feature lays (FillLayerFeature)
    i32 sea;                      // ChunkGenerator.getSeaLevel
    // getBaseHeight of a column in which nothing counts: of layers the bottom of the world, and of every state there is nought,
    // wherever the world begins (DebugLevelSource).
    i32 none;
    // What a height that is drawn is counted from (WorldGenerationContext), where the world's own preset does not say it.
    const settings::Preset* counted = nullptr;
};

// Structure.GenerationContext: what a structure that tries to start in a chunk has to go by.
struct StartContext {
    const NoiseWorld& world;
    const StructurePlacements& placements;
    StartClimate& climate;  // the chunk's one sampler, for every structure it tries
    Sampler& column;        // for the columns of terrain a start asks for: begun anew for each
    i32 cx, cz;
    StartsBuilder& out;
    // Only whether the structure has a place to start at here (StructureCheck.canCreateStructure:
    // findValidGenerationPoint, and no pieces) - for a search that asks many chunks. A structure
    // whose pieces are costly answers before it makes them; the others start as ever, into `out`.
    bool point_only = false;
    // "_ -> true", the biomes of `/place structure`: it starts where it was told to, whatever grows there.
    bool any_biome = false;
    const Ground* ground = nullptr;  // null: the terrain is the noise's
};

// Structure.generate: the start of the structure in the chunk, added to ctx.out. False: there is
// none - no place for it, the wrong biome there, or a structure src/worldgen does not make.
bool make_start(StartContext& ctx, u32 structure);

// What ChunkGenerator.applyBiomeDecoration does about structures in one decoration step, for the
// chunk the region has begun: of every structure of the step, in the order of the registry, the
// starts the chunk refers to are placed (StructureStart.placeInChunk) - with `random` seeded for
// the structure by its place in the step.
void place_structures(Region& region, FeatureWork& work, FeatureRandom& random, i64 decoration_seed, u32 step,
                      const References& starts);

// StructureStart.placeInChunk, by itself (`/place structure`): of a start - which need not be one the chunk refers to - what lies
// in the chunk the region has begun.
void place_start(Region& region, FeatureWork& work, FeatureRandom& random, const References::Of& start);

// Beardifier.forStructuresInChunk: what the terrain of the chunk gives way to - the pieces, and the
// joints of jigsaw pieces, of the starts it refers to whose structure asks for it, within twelve
// blocks of the chunk - gathered into `out`, in the order the starts are referred to.
class Beard;
void collect_beard(const References& starts, i32 cx, i32 cz, Beard& out);

// StructureStart.createTag: a start as the tag a chunk saves it as, its pieces as they were made -
// the entries of a compound the caller has begun (Writer::root), and its end.
void write_start_tag(nbt::Writer& w, const Start& start, const u8* base);

}  // namespace worldgen
