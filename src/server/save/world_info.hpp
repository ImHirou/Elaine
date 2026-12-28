// SPDX-License-Identifier: GPL-3.0-or-later
// The world a server runs: where it is kept and what it is made of.
//
//   <level-name>/                      the world's directory
//     session.lock                     held (fcntl) while a server runs the world: vanilla's file, and
//                                      vanilla's kind of lock - neither takes a world the other has
//     world.json                       what this server knows of the world: the format and data
//                                      version it was saved by, its seed, its generator, its spawn -
//                                      and what time it is and how far its random sequences have
//                                      been drawn: written again with every autosave
//     chunks/<namespace>/<dimension>/  region files of this server's own format (world/region.hpp): minecraft/overworld,
//                                      the_nether, the_end, and those of its data packs (server/dimensions.hpp)
//     datapacks/                       its data packs, as vanilla has them (server/packs/repository.hpp)
//     playerstate/<uuid>.bin           what is kept of a player (server/save/player_data.hpp), and a session.lock of their
//                                      own: a world that is only read may have many servers, its players one
//
// A directory that holds a vanilla world (level.dat) and no world.json is imported: every chunk of
// its region files - the overworld's, the nether's, the end's - is written into ours, once, before
// the server starts to listen (server/save/import.cpp). The vanilla files are not changed and not read again.
//
// An empty level-name is a world that is not kept: nothing is written, and no chunk ever leaves
// memory.
#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/bits.hpp"
#include "base/platform.hpp"
#include "base/workers.hpp"
#include "server/clock.hpp"
#include "server/commands/stopwatches.hpp"
#include "server/custom_bars.hpp"
#include "server/dimensions.hpp"
#include "server/forced_chunks.hpp"
#include "server/game_rules.hpp"
#include "server/mail.hpp"
#include "server/mobs/custom_spawners.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/once.hpp"
#include "server/packs/repository.hpp"
#include "server/packs/standstill.hpp"
#include "server/packs/timers.hpp"
#include "server/settings.hpp"
#include "world/border.hpp"
#include "world/generator.hpp"

namespace worldgen {
class NoiseGenerator;  // worldgen/generator.hpp
}

namespace server {

// world.json's `format`. A world whose data packs' entries were given numbers (packs::KeptNumbers) is of one of its own: a server
// from before there were any finds a chunk's biome 67 to be none, makes the chunk anew and writes it, and a player with
// enchantment 43 to be nobody - so it is not to open that world. One that never had such a pack stays what it was.
// So is one that was made with dimensions of its own (WorldKept::made_with). The third was such a one for a few days: it has
// `registries` only where there are any, and names no overworld where that is this server's own. It is read, and written as the
// fourth.
inline constexpr i64 kWorldFormat = 1, kWorldFormatWithNumbers = 2, kWorldFormatThird = 3, kWorldFormatWithDimensions = 4;

// Where players appear: a block position, and the middle of that block is where they stand.
// Without one it is (8, top of the generator's ground, 8). The way a newcomer faces there
// (LevelData.RespawnData: yaw within [-180, 180), pitch within [-90, 90]) - /setworldspawn's.
// It is a place in one dimension (RespawnData.globalPos): where a world begins, the overworld - or
// wherever /setworldspawn was typed. The hub's; each game has a copy (docs/conventions/dimensions.md,
// "Who owns what").
struct WorldSpawn {
    bool has = false;
    u8 dimension = kOverworldDimension;
    // It is where the overworld begins, in place of one that lies in a dimension this server leaves out
    // (WorldInfo::spawn_elsewhere).
    bool stands_in = false;
    i32 pos[3] = {0, 0, 0};
    float yaw = 0.0f, pitch = 0.0f;
};

// RandomSequences: a source of numbers the world keeps by name - a loot table's, for a container
// that names no seed - as far as it has been drawn from (a XoroshiroRandomSource's two words).
// One is begun when it is first asked for.
struct RandomSequence {
    std::string name;
    u64 lo = 0, hi = 0;
};
// What a sequence that nobody drew from yet begins from beside its name (RandomSequences.setSeedDefaults: `/random reset *`).
struct SequenceSeeds {
    i32 salt = 0;
    bool world_seed = true, sequence_id = true;  // includeWorldSeed, includeSequenceId
    bool operator==(const SequenceSeeds&) const = default;
};
// A structure a map was made to (StructureStart.references, which is one at most): by its name and
// the chunk it starts in. The next map of the kind leads elsewhere.
struct MapStart {
    std::string structure;
    i32 cx = 0, cz = 0;
};

// ...and of one dimension: what is its own.
struct KeptDimension {
    // The game time of its game, which counts for itself (docs/conventions/dimensions.md, "Time"); below 0: the file says none,
    // and it begins at the overworld's. (Of the overworld it is WorldTime's.)
    i64 game_time = -1;
    world::BorderSettings border;  // WorldBorder
    std::vector<i64> forced;       // TicketStorage, of TicketType.FORCED: ForcedChunks::all
    // Where it begins and how high it is, as this world last ran: for the log, which says when that is another (note_heights). 0:
    // it has not run yet - or is one of the three, with the heights they always had.
    i32 min_y = 0, height = 0;
};

// What world.json keeps of a world that runs: what time it is - each game's count of ticks, the
// clocks, the weather - how far the random sequences have been drawn, the number of the map that
// was made last (MapIndex.lastMapId; -1 before there was one) and where maps have led.
struct WorldKept {
    WorldTime time;  // (its game_time is the overworld's)
    std::vector<RandomSequence> sequences;
    SequenceSeeds sequence_seeds;
    std::vector<KeptStopwatch> stopwatches;  // Stopwatches: those of /stopwatch
    i32 last_map = -1;
    std::vector<MapStart> map_starts;
    CustomBars bars;                // CustomBossEvents: the bars of /bossbar
    TraderVisits trader;            // WanderingTraderData: when the next trader may come
    KeptRules rules;                // GameRuleMap: the game rules somebody has set
    packs::Config packs;            // DataPackConfig: which data packs are on
    packs::KeptNumbers numbers;     // ...and which number each entry has that they ever added to a registry
    std::string generation;         // ...and what they said of world generation (packs/fingerprint.hpp)
    bool other_generation = false;  // (that word is of kWorldFormatThird, which counted the world's own in: it says nothing)
    std::vector<ScheduledFunction> scheduled;  // TimerQueue: what `/schedule` has put off
    // The dimensions that the world was made with, where one of them is another than this server says in its own words
    // (WorldInfo::flat, noise, nether_and_end): WorldGenSettings' `dimensions`, each by its name as LevelStem.CODEC has it, in
    // JSON. The overworld is always among them; what else may stand there in the place of a stem, and who reads all this:
    // server/packs/made_with.hpp. A data pack's `dimension/` is ahead of them.
    std::vector<std::pair<std::string, std::string>> made_with;

    // ...and of each dimension, by its index: of those too that no game is of - one that the server leaves out, one whose data
    // pack is gone -, of which it stays what it was.
    const KeptDimension& of(u32 dimension) const {
        static const KeptDimension kAsMade;
        return dimension < dimensions.size() ? dimensions[dimension] : kAsMade;
    }
    KeptDimension& of(u32 dimension) {
        if (dimension >= dimensions.size()) dimensions.resize(std::max<usize>(dimension + 1, kDimensions.size()));
        return dimensions[dimension];
    }
    i64 game_time(u32 dimension) const {
        return dimension == kOverworldDimension || of(dimension).game_time < 0 ? time.game_time : of(dimension).game_time;
    }
    void set_game_time(u32 dimension, i64 t) {
        (dimension == kOverworldDimension ? time.game_time : of(dimension).game_time) = t;
    }

  private:
    std::vector<KeptDimension> dimensions;
};
// One more forced chunk, as a file names it: nothing, where no block of it may be (ForceLoadCommand: "< -30000000, >= 30000000").
inline void keep_forced(std::vector<i64>& to, i64 x, i64 z) {
    constexpr i64 kFarthest = 30'000'000 / 16;
    if (x < -kFarthest || x >= kFarthest || z < -kFarthest || z >= kFarthest) return;
    to.push_back(ForcedChunks::pack(static_cast<i32>(x), static_cast<i32>(z)));
}
// What one game keeps there, as it hands it to the hub, which writes the file (MailKind::kWorld):
// its count of ticks, the clocks as it has them - the hub keeps those it owns (clock_owner) -, its world border, its forced
// chunks and, of the game that has any, the weather; and the overworld's, when a trader comes.
struct WorldState final : Parcel {
    u32 dimension = 0;
    i64 game_time = 0;
    Clock clocks[kMostClocks];  // clock_count() of them
    Weather weather;
    TraderVisits trader;
    world::BorderSettings border;
    std::vector<i64> forced;
};

// What the server was started with. Nothing here changes once the threads run, but `in_force`: what does change of a
// world - its spawn, what it keeps - is copied out of it by whoever owns that.
struct WorldInfo {
    std::string dir;         // empty: nothing is kept
    std::string player_dir;  // where players' files are; empty: nothing of a player is kept
    bool writes = true;  // elaine.json's saving.world: not so, and `dir` is read and nothing in it is made, changed or taken away
    // The generator. Flat: `layers` from the bottom of the world up, in `biome`. Noise: the
    // overworld's terrain, from the seed (worldgen::NoiseGenerator). Neither: nothing
    // (world::EmptyGenerator) - what lies beyond the chunks of an imported vanilla world.
    bool flat = true;
    bool noise = false;
    // Which of the two a world begins with that is made new, as far as this server says it in its own words: what `level-type`
    // comes to, by the presets that there are (packs/made_with.hpp). Nothing: nobody has looked at the packs (a test).
    std::optional<bool> begins_flat;
    // The nether and the end have their terrain (worldgen::NoiseGenerator of their presets, from the same seed),
    // whatever makes the overworld's. Not so: they are the void - a world from before this server made them, an
    // imported one, one made with generate-nether-and-end=false.
    bool nether_and_end = false;
    std::vector<world::FlatGenerator::Layer> layers = world::FlatGenerator::default_layers();
    u16 biome = 0;
    i32 sea_level = -63;  // ChunkGenerator.getSeaLevel(): -63 for a flat world, 63 for the overworld's noise
    // WorldOptions.seed: what everything a generator draws comes from, and - hashed - what a
    // client zooms biomes with. A world has one from the day it is made: `level-seed`, or a
    // random one; an imported world has vanilla's.
    i64 seed = 0;
    // The structures a world of terrain has - the overworld's, the nether's and the end's (worldgen/structure.hpp): the ones
    // this server made when the world was made (`generate-structures`), and those ever after - a
    // structure that came to the server later would end at the edge of what was there before it.
    // None in a world from before there were any.
    base::Bits structures;
    // Whether it was to have any (WorldOptions.generateStructures), of a world that had no use for that list when it was made: a
    // data pack may bring a dimension that has.
    bool generate_structures = true;
    WorldSpawn spawn;  // as the world was opened with it
    // Where the world's spawn is, if that is a dimension this server leaves out: `spawn` is none then, and the overworld says
    // where it begins. world.json has this one until somebody sets another.
    WorldSpawn spawn_elsewhere;
    bool imported = false;  // made from a vanilla world
    // It was last written by an older version of the game: its files are read by what they meant then (world/older.hpp), and
    // whichever is written is this version's.
    bool of_older_version = false;
    WorldKept kept;       // what it kept when it was last saved
    packs::Opened packs;  // the data packs that are on, and what they hold (server/packs/start.hpp)
    packs::Once once;     // ...and what the server's tables are with what is read of them once, before the world is opened
    // ...and what they are, upon that, with what a `/reload` reads: put there by the thread that opens the world, and from then
    // on by the overworld's game while everybody stands.
    const std::unique_ptr<packs::InForce> in_force = std::make_unique<packs::InForce>();
    using Sequence = RandomSequence;
    using MapStart = server::MapStart;
    base::File lock_fd = base::kNoFile;          // session.lock: the world's, alone or with others that only read it
    base::File players_lock_fd = base::kNoFile;  // ...and that of `player_dir`, always alone

    // Which of the nether and the end the world was made without, a bit each: there is no such level, and no way there.
    u32 without = 0;

    // Whether noise makes that dimension: the world's own, that of the nether and the end where it has them, or a data pack's.
    bool has_terrain(const DimensionRow& row) const {
        return row.generator == DimensionRow::kWorld ? noise
               : row.generator == DimensionRow::kOwn ? nether_and_end
                                                     : row.generator == DimensionRow::kNoise;
    }
    // ...and which structures it has, as far as its biomes let them.
    base::Bits structures_of(const DimensionRow& row) const;
    // WorldData.isFlatWorld: the overworld's generator is one of layers, whoever says so. What every level says of itself.
    bool is_flat() const {
        const DimensionRow::Generator overworld = kDimensions[kOverworldDimension].generator;
        return overworld == DimensionRow::kWorld ? flat : overworld == DimensionRow::kFlat;
    }

    // Where whoever is in another dimension is told that a world begins which says nothing of it: over the floor of the
    // overworld's own layers, or of nothing (ChunkGenerator.getSpawnHeight). (One of terrain says it before anybody is there:
    // Game::find_spawn.)
    i32 spawn_height() const;

    // A dimension's regions; empty with `dir`.
    std::string chunk_dir(u32 dimension) const {
        return dir.empty() ? std::string() : dir + "/chunks/" + std::string(kDimensions[dimension].path);
    }

    WorldInfo() = default;
    WorldInfo(const WorldInfo&) = delete;
    WorldInfo& operator=(const WorldInfo&) = delete;
    ~WorldInfo();
};

// What makes the chunks of that dimension in stages, which is all that anything grows or stands in: noise by its preset, or a
// data pack's layers, or every state there is - with `structures`, those of them that its biomes let it have. (Whether the world
// has the terrain of one of its own three is WorldInfo::has_terrain's to say.)
std::unique_ptr<worldgen::NoiseGenerator> generator_of(const DimensionRow& row, i64 seed, base::Bits structures);

// world.json as text: what `info` says of the world, with the spawn it has now and what it keeps.
std::string world_json(const WorldInfo& info, const WorldSpawn& spawn, const WorldKept& kept);

// The world `s.level_name` names is this server's from here on: its folder is there, and its lock is held - before anything of it
// is read, for a server that still stops may write its files until it lets go. The first thing of a start; open_world does it
// where nobody has. False with `err`: it is in use.
bool hold_world(const Settings& s, WorldInfo& out, std::string& err);

// Open the world `s.level_name` names: lock it, read what is known of it - or import the vanilla
// world that is there, or begin a new one. False with `err` when the world cannot be used: it is
// in use, was saved by another version, or its import failed.
bool open_world(const Settings& s, base::Workers& workers, WorldInfo& out, std::string& err);

}  // namespace server
