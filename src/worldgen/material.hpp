// SPDX-License-Identifier: GPL-3.0-or-later
// What the terrain's stone becomes: net.minecraft.world.level.levelgen.material of the 26.3 jar -
// MaterialSystem.buildSurface, the material rules and their conditions.
//
// After the density and the aquifers a chunk is stone, water, lava and air. This step goes down
// every column and asks the world's material rule about each block of stone: bedrock at the
// bottom, an ore vein, the surface of the column's biome - grass over dirt, sand over sandstone,
// snow, the bands of the badlands - and deepslate below; in the nether soul sand, gravel, basalt
// and a roof of bedrock; in the end nothing but end stone. The rule is data (generated:
// kMaterialRules, kMaterialConditions); what its parts mean is here.
//
// Two things are added to the terrain itself on the way, by biome: the pillars of the eroded
// badlands and the icebergs of the frozen oceans.
//
// The order is vanilla's - columns x first, then z; in a column from the top - because the
// surface's slope is read off a heightmap the columns before have changed, and because an ore
// vein and the level the surface is built down to ask the chunk's context, whose caches answer by
// what they were asked before.
#pragma once

#include "worldgen/climate.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {

// MaterialSystem.buildSurface
void build_surface(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& biomes, Terrain& terrain);
// The same as vanilla does it, every block of every column asked the rule whole: what the other is held to (WorldgenWays).
void build_surface_by_blocks(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& biomes, Terrain& terrain);

// MaterialSystem.topMaterial: what the rule makes of one block as the top of its column - the
// grass a carver puts back on the dirt it lays bare. False: nothing.
bool top_material(const NoiseWorld& world, NoiseChunk& chunk, CarverBiomes& biomes, const Terrain& terrain, i32 x, i32 y, i32 z,
                  bool under_fluid, u16& out);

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
