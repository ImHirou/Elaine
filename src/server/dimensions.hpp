// SPDX-License-Identifier: GPL-3.0-or-later
// The dimensions a server has, as rows of one table - docs/conventions/dimensions.md, "How many
// dimensions". Everything there is one of for each dimension is made by walking it: the games and
// their threads, the reactors' and the workers' ports, the mail's rings, the directories on disk,
// what `login` names. Code that means "each of them" walks the table; code that means that one
// (the overworld has the weather, the world begins in it) names it through its index here.
//
// A dimension is known by its index wherever a byte or a bit names one - a handle
// (entity::handle_dimension), a player's file, a record of mail: the order vanilla makes and ticks
// its levels in (MinecraftServer.createLevels: the overworld, then WorldDimensions' order). An
// owner of a ring is 0 for the hub and index + 1 for a game.
#pragma once

#include <iterator>
#include <string_view>

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/clock.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP

namespace server {

struct DimensionRow {
    // What makes its chunks where the disk has none.
    enum Generator : u8 {
        kWorld,  // what the world was made with (world.json): flat layers, the overworld's terrain, or nothing
        // Its own terrain (worldgen::NoiseGenerator of `preset`) in a world that has the nether and the end
        // (WorldInfo::nether_and_end); in one that has not, nothing (world::EmptyGenerator): the void, and over it
        // the chunks an import brought.
        kOwn,
    };
    std::string_view name;  // "minecraft:the_nether": ResourceKey<Level>, what a client is told
    std::string_view path;  // "the_nether": its directory under chunks/minecraft/, and vanilla's under dimensions/minecraft/
    const char* thread;     // its game's thread (15 characters at most)
    u32 type;               // reg::dimension_type
    Generator generator;
    u8 preset;      // worldgen::settings::preset: the noise settings of its terrain
    u16 biome;      // of a chunk of the void (kWorld: the world's own)
    i32 sea_level;  // ChunkGenerator.getSeaLevel of the void there (kWorld: the world's own)
};

inline constexpr DimensionRow kDimensions[] = {
    {"minecraft:overworld", "overworld", "tick-overworld", proto::reg::dimension_type::kOverworld, DimensionRow::kWorld, 0, 0, 0},
    // (The presets are worldgen::settings::preset's kNether and kEnd - Game's constructor looks; the sea levels
    // of the void are their noise settings': data/minecraft/worldgen/noise_settings/{nether,end}.json.)
    {"minecraft:the_nether", "the_nether", "tick-the_nether", proto::reg::dimension_type::kTheNether, DimensionRow::kOwn, 1,
     static_cast<u16>(proto::reg::worldgen_biome::kNetherWastes), 32},
    {"minecraft:the_end", "the_end", "tick-the_end", proto::reg::dimension_type::kTheEnd, DimensionRow::kOwn, 2,
     static_cast<u16>(proto::reg::worldgen_biome::kTheEnd), 0},
};
inline constexpr u32 kDimensionCount = static_cast<u32>(std::size(kDimensions));
// Two bits of a handle name its dimension (entity::handle_dimension).
static_assert(kDimensionCount <= 4);

// The ones code names: where a world begins (LevelStem.OVERWORLD - the console's commands run there,
// a world that has no spawn finds it there), the other one a nether portal is lit in (BaseFireBlock.inPortalDimension),
// and the one that is no weather's whatever its type says.
inline constexpr u32 kOverworldDimension = 0, kNetherDimension = 1, kEndDimension = 2;

constexpr const proto::gen::dimension::Type& type_of(const DimensionRow& d) { return proto::gen::dimension::kTypes[d.type]; }

// Level.canHaveWeather: "hasSkyLight && !hasCeiling && dimension != END".
constexpr bool can_have_weather(u32 dimension) {
    const proto::gen::dimension::Type& t = type_of(kDimensions[dimension]);
    return t.has_skylight && !t.has_ceiling && dimension != kEndDimension;
}

// The dimension by its name ("minecraft:the_end"); kDimensionCount: there is none.
constexpr u32 dimension_named(std::string_view name) {
    for (u32 i = 0; i < kDimensionCount; ++i)
        if (kDimensions[i].name == name) return i;
    return kDimensionCount;
}

// A game's owner in the mail and in every port (server/mail.hpp: the hub is 0), and back.
constexpr u32 owner_of_dimension(u32 dimension) { return dimension + 1; }
constexpr u32 dimension_of(u32 owner) { return owner - 1; }
inline constexpr u32 kOwners = kDimensionCount + 1;

// Who owns a world clock: the game of the first dimension whose default clock it is
// (DimensionType.defaultClock) - the overworld's clock the overworld's game, the end's the end's.
// The others have a copy (docs/conventions/dimensions.md, "Who owns what"). A clock that is no
// dimension's default is the overworld's to keep.
inline u32 clock_owner(u32 clock) {
    for (u32 i = 0; i < kDimensionCount; ++i)
        if (default_clock(kDimensions[i].type) == clock) return i;
    return kOverworldDimension;
}

}  // namespace server
