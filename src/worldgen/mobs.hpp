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
// finalizeSpawn is run as in a world that is young, neither hard nor peaceful, under a full moon, and not on
// Halloween: DifficultyInstance's special multiplier is nought, and what goes by it is never so. What it takes from the
// mob's own source, which nothing seeds (Zombie.handleAttributes), it takes from one made of the place.
#pragma once

#include <span>
#include <string_view>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "worldgen/region.hpp"

namespace worldgen {

// What of a mob's surroundings its finalizeSpawn asks for that only its piece knows.
struct SpawnedBy {
    // It was saved with the bonus Mob.finalizeSpawn gives how far it follows (a template's own): then none is drawn.
    bool has_bonus = false;
    // It stands in a swamp hut: a cat is one of those that do (cat_variant/all_black.json).
    bool in_hut = false;
};

// Mob.finalizeSpawn and its class's, of the mob of type `type` that `tag` - one nameless compound: what its piece or
// its template makes it of - puts at `at` (its blockPosition), and the mob into the chunk it stands in
// (WorldGenRegion.addFreshEntityWithPassengers): what finalizeSpawn draws is drawn from the region's source, in
// vanilla's order, and what it makes of the mob is put over the tag. A drowned with a trident may come riding a zombie
// nautilus: then the nautilus is what the chunk gets, with its rider (`Passengers`). What is no mob goes in as it is.
// False: a type this does not know how to finalize - nothing was drawn, and it went in as it is.
bool add_spawned(Region& region, u32 type, std::span<const u8> tag, Region::Pos at, const SpawnedBy& by = {});

// ...of one a piece makes in code (EntityType.create, setPersistenceRequired, snapTo the middle of the block `at`,
// looking nowhere).
void add_mob(Region& region, u32 type, Region::Pos at, const SpawnedBy& by = {});

}  // namespace worldgen
