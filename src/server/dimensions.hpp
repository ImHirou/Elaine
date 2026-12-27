// SPDX-License-Identifier: GPL-3.0-or-later
// The dimensions a world has, as rows of one table - docs/conventions/dimensions.md, "How many
// dimensions" - and which of them a server runs (DimensionSet: it may do without the nether and the end). Everything there is one
// of for each dimension is made by walking that set: the games and their threads, the reactors' and the workers' ports, the
// mail's rings, what `login` names. Code that means "each of them" walks it - or the table, where it is about what a world keeps
// on the disk, which has all of them whoever runs it; code that means that one (the overworld has the weather, the world begins
// in it) names it through its index here.
//
// **The table is made as the server starts** (server/packs/read/dimensions.cpp), before there is another thread, and never
// changes: it is the program's own three where no data pack brings one. Its rows are those three; then what packs that are on
// bring; and behind them the names of what packs have brought into this world and is there no more (dimension_count() is where
// those begin). Whatever keeps one of them - a player's place to come back to, a villager's workplace, a world border - keeps it,
// and it is asked of nobody: it is in no set.
//
// A dimension is known by its index wherever a byte or a bit of this run names one - a handle
// (entity::handle_dimension), a record of mail, a memory. The first three have the order vanilla makes
// its levels in (MinecraftServer.createLevels: the overworld, and then what a hash says). An
// owner of a ring is 0 for the hub and index + 1 for a game. **In a file it has another number**, which it keeps whatever packs
// come and go (dimension_in_file, dimension_from_file): the one the world gave it with its name (server/packs/numbers.hpp).
#pragma once

#include <bit>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/rows.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/clock.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP

namespace base {
class LiveRows;
}
namespace world {
struct FlatSettings;  // world/generator.hpp
}

namespace server {

struct DimensionRow {
    // What makes its chunks where the disk has none.
    enum Generator : u8 {
        kWorld,  // what the world was made with (world.json): flat layers, the overworld's terrain, or nothing
        // Its own terrain (worldgen::NoiseGenerator of `preset`) in a world that has the nether and the end
        // (WorldInfo::nether_and_end); in one that has not, nothing (world::EmptyGenerator): the void, and over it
        // the chunks an import brought.
        kOwn,
        // ---- as a data pack says, whatever the world was made with
        kNoise,  // terrain, of `preset`
        kFlat,   // layers: `flat`
        kDebug,  // every state of every block (DebugLevelSource)
    };
    std::string_view name;  // "minecraft:the_nether": ResourceKey<Level>, what a client is told
    std::string_view path;  // "minecraft/the_nether": its directory under chunks/ ("": of one that is gone and has none)
    const char* thread;     // its game's thread (15 characters at most)
    u32 type;               // reg::dimension_type
    Generator generator;
    u16 preset;     // worldgen::settings::kPresets: the noise settings of its terrain - and of one that has none what a tree asks
    u16 biome;      // of a chunk of the void, of the layers (kWorld: the world's own)
    i32 sea_level;  // ChunkGenerator.getSeaLevel of the void there (kWorld: the world's own)
    u8 in_file;     // its number in the world's files
    const world::FlatSettings* flat = nullptr;  // of a kFlat
};

inline constexpr DimensionRow kOwnDimensions[] = {
    {"minecraft:overworld", "minecraft/overworld", "tick-overworld", proto::reg::dimension_type::kOverworld, DimensionRow::kWorld,
     0, 0, 0, 0},
    // (The presets are worldgen::settings::preset's kNether and kEnd - game.cpp holds them to that; the sea levels
    // of the void are their noise settings': data/minecraft/worldgen/noise_settings/{nether,end}.json.)
    {"minecraft:the_nether", "minecraft/the_nether", "tick-the_nether", proto::reg::dimension_type::kTheNether,
     DimensionRow::kOwn, 1, static_cast<u16>(proto::reg::worldgen_biome::kNetherWastes), 32, 1},
    {"minecraft:the_end", "minecraft/the_end", "tick-the_end", proto::reg::dimension_type::kTheEnd, DimensionRow::kOwn, 2,
     static_cast<u16>(proto::reg::worldgen_biome::kTheEnd), 0, 2},
};
extern constinit base::Rows<DimensionRow> kDimensions;
extern constinit u32 dimensions_there;                     // how many of them, from the first on, are not gone
inline u32 dimension_count() { return dimensions_there; }  // ...and may have a game: whether it has says a DimensionSet

// How many there can be: whatever has a bit for each owner has thirty-two, and the hub is one of those. (Each is a thread, a port
// of every reactor and a game's own memory: docs/conventions/dimensions.md has what those come to.)
inline constexpr u32 kMostDimensions = 31, kMostOwners = kMostDimensions + 1;
// ...and how many a world can have had, with those that are gone: a byte in a file, of which the last few say something else.
inline constexpr u32 kMostEver = 250;
// No dimension: what stands where one was looked for by its name, or by its number in a file.
inline constexpr u32 kNoDimension = 0xFF;
static_assert(kMostEver < kNoDimension && std::size(kOwnDimensions) == proto::reg::dimension::kCount);

// The ones code names: where a world begins (LevelStem.OVERWORLD - the console's commands run there,
// a world that has no spawn finds it there), the other one a nether portal is lit in (BaseFireBlock.inPortalDimension),
// and the one that is no weather's whatever its type says.
inline constexpr u32 kOverworldDimension = 0, kNetherDimension = 1, kEndDimension = 2;

// (A game has its own at hand: Game::dim_type_.)
inline const proto::gen::dimension::Type& type_of(const DimensionRow& d) { return proto::gen::dimension::kTypes[d.type]; }

// Where the lowest block of a dimension is in those of its files that do not say it: they are from before a dimension could begin
// anywhere else, or of one that still begins there. Of one that a data pack brought every file says it (INT32_MIN).
inline i32 lowest_unsaid(u32 dimension) {
    return dimension < std::size(kOwnDimensions) ? proto::gen::dimension::jar::kTypes[kOwnDimensions[dimension].type].min_y
                                                 : INT32_MIN;
}
inline i32 lowest_section_unsaid(u32 dimension) {
    const i32 lowest = lowest_unsaid(dimension);
    return lowest == INT32_MIN ? lowest : lowest >> 4;
}

// Level.canHaveWeather: "hasSkyLight && !hasCeiling && dimension != END".
inline bool can_have_weather(u32 dimension) {
    const proto::gen::dimension::Type& t = type_of(kDimensions[dimension]);
    return t.has_skylight && !t.has_ceiling && dimension != kEndDimension;
}

// The dimension by its name ("minecraft:the_end"), one that is gone too; kNoDimension: the world has never had it. **Whoever is
// to do something there asks a DimensionSet** (named).
u32 dimension_named(std::string_view name);

// Its number in a file of the world's, and back - kNoDimension: the world has given that number to nothing.
inline u8 dimension_in_file(u32 dimension) { return kDimensions[dimension].in_file; }
u32 dimension_from_file(u32 number);

// The rows of this run in the place of the program's: `rows` are those of the dimensions there are, the program's three at their
// places, with all but `path`, `thread` and `in_file`, which are worked out here. `kept`: the names the world has given numbers
// to, in the order of those (KeptNumbers). False, with `err`: there are more than there may be, or one has a name that no folder
// can have.
bool lay_dimensions(std::vector<DimensionRow> rows, std::span<const std::string> kept, base::LiveRows& out, std::string& err);
// Whether that is one of the two words above: the hub reads them, so that no `/reload` may change them.
bool of_the_dimensions(const void* at);

struct Options;

// The dimensions a server runs, a bit each. The overworld always is one of them. One that is not is no game that stands: there is
// none - nobody mails it, waits for it, or finds it by its name -, and what the world has kept of it lies where it lay.
class DimensionSet {
  public:
    DimensionSet() : bits_((1u << dimension_count()) - 1) {}  // all there are
    constexpr explicit DimensionSet(u32 bits) : bits_(bits | 1u << kOverworldDimension) {}

    constexpr bool has(u32 dimension) const { return dimension < 32 && (bits_ >> dimension & 1) != 0; }
    constexpr u32 count() const { return static_cast<u32>(std::popcount(bits_)); }
    constexpr u32 bits() const { return bits_; }
    // ...as owners, the hub among them: which of the rings and the ports are made. And back.
    constexpr u32 owners() const { return bits_ << 1 | 1; }
    static constexpr DimensionSet of_owners(u32 owners) { return DimensionSet(owners >> 1); }
    // dimension_named, of those there are: kNoDimension for one that is left out, as for one nobody has heard of.
    u32 named(std::string_view name) const {
        const u32 d = dimension_named(name);
        return has(d) ? d : kNoDimension;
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
    u32 bits_;
};
// What the options leave of them (server/options.cpp: dimensions.nether, dimensions.end).
// ...`without`: a bit each for those that the world has none of (WorldInfo::without).
DimensionSet dimensions_of(const Options& options, u32 without = 0);

// A game's owner in the mail and in every port (server/mail.hpp: the hub is 0), and back.
constexpr u32 owner_of_dimension(u32 dimension) { return dimension + 1; }
constexpr u32 dimension_of(u32 owner) { return owner - 1; }
inline u32 owner_count() { return dimension_count() + 1; }  // (one that the options leave out has its number, and nothing else)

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
// itself. kNoDimension: none can.
inline u32 weather_owner(DimensionSet there = {}) {
    for (const u32 i : there)
        if (can_have_weather(i)) return i;
    return kNoDimension;
}
// How many can: each level of vanilla's advances the one weather with every tick of its own.
inline u32 weathers(DimensionSet there = {}) {
    u32 n = 0;
    for (const u32 i : there) n += can_have_weather(i);
    return n;
}

}  // namespace server
