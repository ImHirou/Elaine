// SPDX-License-Identifier: GPL-3.0-or-later
// The mobs a structure comes with, as the tags a chunk in the making holds of them.
//
// In vanilla a piece makes the mob itself, has finalizeSpawn go through it (EntitySpawnReason.STRUCTURE) and puts it
// into the chunk - and what a ProtoChunk keeps of an entity is its tag, as it is saved by then: how far it follows,
// which hand it uses, its coat, what it holds. When the chunk becomes a level's the tag is loaded
// (EntityType.loadEntitiesRecursive, EntitySpawnReason.LOAD), and finalizeSpawn does not run again. So it is here:
// what a mob of a structure is, is drawn where its structure is placed, from the source vanilla draws it from, and is
// part of the chunk - a function of the seed and its place. The game makes the mobs of these tags when the chunk
// first ticks (server/mobs/structure_mobs.cpp).
//
// finalizeSpawn is run as where it is easy, and not on Halloween: a chunk is a function of the seed and the place, which know
// neither how hard the game is nor since when, nor what moon there is over it (WorldGenRegion.getCurrentDifficultyAt goes by the
// level's own clock and moon). DifficultyInstance's special multiplier is nought then, and what goes by it is never so. In
// vanilla that is exact where the game is easy; where it is normal, until thirty-three days of the clock have passed, if the
// moon is full, and never far from it (the multiplier is a quarter at the most); where it is hard the multiplier is an eighth
// from the first tick on, and some three in a hundred vindicators have an enchanted axe there, some seven in a hundred zombie
// villagers and drowned pick up what lies about.
//
// What asks for the moon itself is no guess: which cats a village has (gen_structures.py). The region answers that, whose
// attributes are those of its dimension and biomes alone (addStaticLayers), and a moon that neither names is full, on any night.
// What a mob takes from a source of its own, which nothing seeds (Zombie.handleAttributes), it takes from one made of the place.
#pragma once

#include <span>
#include <string_view>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "worldgen/region.hpp"
#include "worldgen/structure.hpp"

namespace worldgen {

// What of a mob's surroundings its finalizeSpawn asks for that only its piece knows.
struct SpawnedBy {
    // It was saved with the bonus Mob.finalizeSpawn gives how far it follows (a template's own): then none is drawn.
    bool has_bonus = false;
    // It stands in a swamp hut: a cat is one of those that do (cat_variant/all_black.json).
    bool in_hut = false;
};

// An entry of our own in the tag of a mob whose class generation does not know: the game has its finalizeSpawn go through it as
// it makes the mob (Game::make_generated_entity), and it is in no tag from then on. (Those are mobs of data packs' templates: of
// the game's own structures each is known here.)
inline constexpr std::string_view kYetToSpawn = "finalize_spawn";

// Whether the tag of a mob has it ("hasModifier(RANDOM_SPAWN_BONUS_ID)" of its follow range).
bool has_spawn_bonus(nbt::Tag mob);

// Mob.finalizeSpawn and its class's, of the mob of type `type` that `tag` - one nameless compound: what its piece or
// its template makes it of - puts at `at` (its blockPosition), and the mob into the chunk it stands in
// (WorldGenRegion.addFreshEntityWithPassengers): what finalizeSpawn draws is drawn from the region's source, in
// vanilla's order, and what it makes of the mob is put over the tag. A drowned with a trident may come riding a zombie
// nautilus, a young zombie of any kind a chicken: then that is what the chunk gets, with its rider (`Passengers`). What is no mob
// goes in as it is.
// False: a type this does not know how to finalize - nothing was drawn, and it went in as it is.
// Where the region is lent the live world's chunks (Region::set_live_mobs) nothing of that is done here: the game does it.
bool add_spawned(Region& region, u32 type, std::span<const u8> tag, Region::Pos at, const SpawnedBy& by = {});

// ...of one a piece makes in code (EntityType.create, setPersistenceRequired, snapTo the middle of the block `at`,
// looking nowhere).
void add_mob(Region& region, u32 type, Region::Pos at, const SpawnedBy& by = {});

// The same of an entity that a chunk was made with before anything here knew of finalizeSpawn: its tag as its piece or its
// template had it, and now as it would be made - appended to `out`, one nameless compound. What is no mob, or cannot be read,
// is as it was. `random`, `climate`, `boxes` - where its structures are (world::boxes_of) -: whoever asks has them for all the
// entities of a chunk.
void finalize_kept(const NoiseWorld& world, WorldRandom& random, StartClimate& climate,
                   std::span<const world::StructureBox> boxes, std::span<const u8> tag, base::ByteBuf& out);

}  // namespace worldgen
