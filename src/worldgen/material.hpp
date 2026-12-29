// SPDX-License-Identifier: GPL-3.0-or-later
// What the ground of a chunk becomes: net.minecraft.world.level.levelgen.ChunkTerrainBuilder of the
// 26.4 jar, its SurfaceExtensions, and levelgen.material - the material rules and their conditions.
//
// After the density and the aquifers a chunk is ground, water, lava and air. Every column is gone down
// once more, and the world's material rule is asked about each block of ground: bedrock at the
// bottom, an ore vein, the surface of the column's biome - grass over dirt, sand over sandstone,
// snow, the bands of the badlands - and deepslate below; in the nether soul sand, gravel, basalt
// and a roof of bedrock; in the end nothing but end stone. The rule is data (generated:
// kMaterialRules, kMaterialConditions); what its parts mean is here. A block that the rule gives
// nothing for is air: that all of it is stone at least is the rule's to say.
//
// What was carved (carver.hpp) is given to the aquifer on the way, which makes it air, water or lava -
// or leaves it; and where the first of the ground was carved, the dirt under it becomes what the rule
// says the first of the ground is.
//
// Two things are added by biome: pillars to the ground of the eroded badlands before the rule is asked,
// and icebergs to the frozen oceans once a column is done.
//
// The order is vanilla's - columns x first, then z; in a column from the top - where it matters: to what
// a density function comes to that hangs on what was asked before (the plain way), and to the order in
// which the fluids of a chunk are let flow (BlockMarks).
#pragma once

#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {

// NoiseChunk and ChunkTerrainBuilder.fillChunk: the terrain of a chunk that has been begun (Terrain::begin), whole and finished.
// `biomes`: the cells its blocks' biomes are found by. `mask`: what is carved out of it, or null.
void build_terrain(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& biomes, const CarvingMask* mask,
                   Terrain& terrain);
// The same as vanilla does it, column by column, every block of the ground asked the rule whole: what the other is held to
// (WorldgenWays), and how a world is made that is not made the quick ways.
void build_terrain_by_blocks(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& biomes, const CarvingMask* mask,
                             Terrain& terrain);

// How the ground deep under a biome is made, of a world that is made the quick ways: all of a chunk's in bulk, by the biome's
// rule or by itself where that has more to say, or every block asked by itself, which is some four times the work for the whole
// ground. (What comes out is the same, so no golden says that a new version's rule has fallen out of the first: a test does.)
enum class Deep : u8 { kInBulk, kAskedInBulk, kBlockByBlock };
Deep deep_under(const NoiseWorld& world, u16 biome);

// Biome.BIOME_INFO_NOISE - the same in every world: what the count of some features goes by.
float biome_info_noise(double x, double z);

// Biome.warmEnoughToRain(pos, seaLevel): the biome's temperature at a block - its own, colder in
// patches where it is of the frozen kind, and the higher above the sea the colder, by a noise of
// its own - is 0.15 at least. Where it is not, water freezes and snow falls.
// `sea_level`: the level's (ChunkGenerator.getSeaLevel) - the overworld's where nothing else is said.
bool warm_enough_to_rain(u16 biome, i32 x, i32 y, i32 z,
                         i32 sea_level = proto::gen::worldgen::kPresets[proto::gen::worldgen::preset::kOverworld].sea_level);
// Biome.hasPrecipitation
bool has_precipitation(u16 biome);
// Whether there is any place in such a biome, up to the height `max_y`, where it is not (warm_enough_to_rain): false of the
// plains, of a desert - nothing freezes there and no snow lies, whatever is asked about.
bool may_freeze(u16 biome, i32 max_y, i32 sea_level);

}  // namespace worldgen
