// SPDX-License-Identifier: GPL-3.0-or-later
// The dimensions a world has, as rows of one table - docs/conventions/dimensions.md, "How many
// dimensions" - and which of them a server runs (DimensionSet: it may do without the nether and the end). Everything there is one
// of for each dimension is made by walking that set: the games and their threads, the reactors' and the workers' ports, the
// mail's rings, what `login` names. Code that means "each of them" walks it - or the table, where it is about what a world keeps
// on the disk, which has all three whoever runs it; code that means that one (the overworld has the weather, the world begins in
// it) names it through its index here.
//
// A dimension is known by its index wherever a byte or a bit names one - a handle
// (entity::handle_dimension), a player's file, a record of mail: the order vanilla makes and ticks
// its levels in (MinecraftServer.createLevels: the overworld, then WorldDimensions' order). An
// owner of a ring is 0 for the hub and index + 1 for a game.
#pragma once

#include <bit>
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
    // (The presets are worldgen::settings::preset's kNether and kEnd - game.cpp holds them to that; the sea levels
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

// (A game has its own at hand: Game::dim_type_.)
inline const proto::gen::dimension::Type& type_of(const DimensionRow& d) { return proto::gen::dimension::kTypes[d.type]; }

// Level.canHaveWeather: "hasSkyLight && !hasCeiling && dimension != END".
inline bool can_have_weather(u32 dimension) {
    const proto::gen::dimension::Type& t = type_of(kDimensions[dimension]);
    return t.has_skylight && !t.has_ceiling && dimension != kEndDimension;
}

// The dimension by its name ("minecraft:the_end"); kDimensionCount: there is none.
constexpr u32 dimension_named(std::string_view name) {
    for (u32 i = 0; i < kDimensionCount; ++i)
        if (kDimensions[i].name == name) return i;
    return kDimensionCount;
}

struct Options;

// The dimensions a server runs, a bit each. The overworld always is one of them. One that is not is no game that stands: there is
// none - nobody mails it, waits for it, or finds it by its name -, and what the world has kept of it lies where it lay.
class DimensionSet {
  public:
    constexpr DimensionSet() = default;  // all there are
    constexpr explicit DimensionSet(u32 bits) : bits_((bits & kAll) | 1u << kOverworldDimension) {}

    constexpr bool has(u32 dimension) const { return dimension < kDimensionCount && (bits_ >> dimension & 1) != 0; }
    constexpr u32 count() const { return static_cast<u32>(std::popcount(bits_)); }
    constexpr u32 bits() const { return bits_; }
    // ...as owners, the hub among them: which of the rings and the ports are made. And back.
    constexpr u32 owners() const { return bits_ << 1 | 1; }
    static constexpr DimensionSet of_owners(u32 owners) { return DimensionSet(owners >> 1); }
    // dimension_named, of those there are: kDimensionCount for one that is left out, as for one nobody has heard of.
    constexpr u32 named(std::string_view name) const {
        const u32 d = dimension_named(name);
        return has(d) ? d : kDimensionCount;
    }
    constexpr bool operator==(const DimensionSet&) const = default;

    // for (const u32 dimension : set): in the order of the table.
    class Iterator {
      public:
        constexpr explicit Iterator(u32 left) : left_(left) {}
        constexpr u32 operator*() const { return static_cast<u32>(std::countr_zero(left_)); }
        constexpr Iterator& operator++() { return left_ &= left_ - 1, *this; }
        constexpr bool operator==(const Iterator&) const = default;

      private:
        u32 left_;
    };
    constexpr Iterator begin() const { return Iterator(bits_); }
    constexpr Iterator end() const { return Iterator(0); }

  private:
    static constexpr u32 kAll = (1u << kDimensionCount) - 1;
    u32 bits_ = kAll;
};
// What the options leave of them (server/options.cpp: dimensions.nether, dimensions.end).
DimensionSet dimensions_of(const Options& options);

// A game's owner in the mail and in every port (server/mail.hpp: the hub is 0), and back.
constexpr u32 owner_of_dimension(u32 dimension) { return dimension + 1; }
constexpr u32 dimension_of(u32 owner) { return owner - 1; }
inline constexpr u32 kOwners = kDimensionCount + 1;

// Who owns a world clock: the game of the first dimension whose default clock it is
// (DimensionType.defaultClock) - the overworld's clock the overworld's game, the end's the end's.
// The others have a copy (docs/conventions/dimensions.md, "Who owns what"). A clock that is the default of no
// dimension there is - the end's, where there is no end: a clock is the server's, and runs on - is the overworld's to keep.
inline u32 clock_owner(u32 clock, DimensionSet there = {}) {
    for (const u32 i : there)
        if (default_clock(kDimensions[i].type) == clock) return i;
    return kOverworldDimension;
}

// Who advances the weather, which is one for the server (MinecraftServer.getWeatherData): the game of the first dimension that
// can have any - the overworld's, but where a data pack gives that no sky, or a roof. Others that can (the nether, with a pack
// that gives it a sky and takes its roof) are told what it turns to (Setting::kWeather), and each has how hard it rains there for
// itself. kDimensionCount: none can.
inline u32 weather_owner(DimensionSet there = {}) {
    for (const u32 i : there)
        if (can_have_weather(i)) return i;
    return kDimensionCount;
}
// How many can: each level of vanilla's advances the one weather with every tick of its own.
inline u32 weathers(DimensionSet there = {}) {
    u32 n = 0;
    for (const u32 i : there) n += can_have_weather(i);
    return n;
}

}  // namespace server
