// SPDX-License-Identifier: GPL-3.0-or-later
// Shared: what the server has one of, a game writes, and the game needs the answer to in the tick
// it asks - docs/conventions/dimensions.md, "At once, and one for the server".
//
//   * the random sequences (RandomSequences, MinecraftServer.getRandomSequence): a loot table that
//     names no seed draws from the world's sequence of its name, in the tick its container is opened;
//   * the number of the map that was made last (MapIndex.lastMapId): a map takes the next when it
//     is made;
//   * where maps have led (StructureStart.references): the next map of a kind leads elsewhere.
//
// None of them can wait for mail, and all are cold - a container that is opened for the first
// time, a map that is made - so they are behind a mutex, one of those that rule 1 of AGENTS.md
// allows. Nothing is added here that a tick could want twice. (The scoreboard, which a tick may
// write and tell of, is behind one of its own: records/scoreboard.hpp.)
//
// Whoever wants any of it holds it (Held) for as long as it reads and writes - a whole fill of a
// container, which may make maps on its way - so that two games that open containers of one table
// in the same tick draw one after the other, in either order, never from the same numbers. The
// mutex is one a thread may take again: what holds it calls what holds it.
#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/access.hpp"
#include "server/commands/stopwatches.hpp"
#include "server/commands/storages.hpp"
#include "server/login/services_keys.hpp"
#include "server/names.hpp"
#include "server/packs/timers.hpp"
#include "server/profiles.hpp"
#include "server/records/scoreboard.hpp"
#include "server/save/world_info.hpp"
#include "server/templates.hpp"
#include "worldgen/random.hpp"

namespace server {

class Shared {
  public:
    // `seed`: the world's, which a sequence nobody drew from yet begins from. `kept`: what
    // world.json had of all this when the world was opened.
    Shared(i64 seed, const WorldKept& kept)
        : seed_(seed),
          sequences_(kept.sequences),
          sequence_seeds_(kept.sequence_seeds),
          last_map_(kept.last_map),
          map_starts_(kept.map_starts),
          stopwatches_(kept.stopwatches) {
        timers_.load(kept.scheduled, kept.time.game_time);
    }
    Shared(const Shared&) = delete;
    Shared& operator=(const Shared&) = delete;

    class Held {
      public:
        explicit Held(Shared& shared) : s_(shared), lock_(shared.mutex_) {}

        // RandomSequences.get: the sequence of that name, begun from the world's seed and the name
        // where nobody drew from it before. The reference holds while this is held.
        RandomSequence& sequence(std::string_view name) {
            for (RandomSequence& s : s_.sequences_)
                if (s.name == name) return s;
            const worldgen::Seed128 begun = s_.begun(name, s_.sequence_seeds_);
            return s_.sequences_.emplace_back(RandomSequence{std::string(name), begun.lo, begun.hi});
        }
        // ...where it stands, of one that is only looked at: nothing is begun, nothing kept.
        worldgen::Seed128 peek_sequence(std::string_view name) const {
            for (const RandomSequence& s : s_.sequences_)
                if (s.name == name) return {s.lo, s.hi};
            return s_.begun(name, s_.sequence_seeds_);
        }
        // RandomSequences.reset: the sequence of that name begins anew, from the world's defaults or from what is given.
        void reset_sequence(std::string_view name, const SequenceSeeds* from = nullptr) {
            const worldgen::Seed128 begun = s_.begun(name, from ? *from : s_.sequence_seeds_);
            RandomSequence& its = sequence(name);
            its.lo = begun.lo, its.hi = begun.hi;
        }
        // RandomSequences.setSeedDefaults, clear: how many there were. (No reference to one is to be kept over this.)
        void set_sequence_seeds(const SequenceSeeds& seeds) { s_.sequence_seeds_ = seeds; }
        u32 clear_sequences() {
            const u32 n = static_cast<u32>(s_.sequences_.size());
            s_.sequences_.clear();
            return n;
        }
        const std::vector<RandomSequence>& sequences() const { return s_.sequences_; }
        // MapIndex.getNextMapId: from 0. (Vanilla's count goes on below nought when it runs over; here the last number
        // there is stays the last.)
        u32 next_map() {
            const i32 last = s_.last_map();
            if (LIKELY(last < INT32_MAX)) s_.last_map_.store(last + 1, std::memory_order_relaxed);
            return static_cast<u32>(s_.last_map());
        }
        i32 last_map() const { return s_.last_map(); }
        std::vector<MapStart>& map_starts() { return s_.map_starts_; }

      private:
        Shared& s_;
        std::lock_guard<std::recursive_mutex> lock_;
    };

    // The number of the map that was made last, -1: there is none - for whoever only wants to know whether a number was
    // ever given out, as often as it likes (Game::tick_maps: a stack may name any). Written where a map is made, under
    // the mutex; read by any thread at any time, as a game's count of loops is.
    i32 last_map() const { return last_map_.load(std::memory_order_relaxed); }

    // The scoreboard, behind a mutex of its own (docs/conventions/records.md): a game that holds this may hold that too, and
    // never the other way about.
    Scoreboard& scoreboard() { return scoreboard_; }

    // Who may come in, as a reactor's thread asks it of a login (server/access.hpp); whose a name is (server/names.hpp): each
    // behind a mutex of its own, which nothing else is asked for under.
    Door& door() { return door_; }
    Names& names() { return names_; }
    // What a player's chat key is checked by (docs/conventions/chat.md): asked once a session and once a login.
    ServicesKeys& services_keys() { return services_keys_; }
    // ...and what Mojang keeps of somebody, skin and all: `/fetchprofile` (server/profiles.hpp).
    Profiles& profiles() { return profiles_; }

    // The stopwatches of `/stopwatch`, behind a mutex of their own.
    Stopwatches& stopwatches() { return stopwatches_; }

    // What `/schedule` has put off, behind a mutex of its own.
    TimerQueue& timers() { return timers_; }
    // The tags of `/data ... storage`, behind a mutex of their own (docs/conventions/commands.md, "/data").
    Storages& storages() { return storages_; }

    // The structure templates, by name, behind a mutex of their own (docs/conventions/game-tests.md, "Templates").
    Templates& templates() { return templates_; }

    // What world.json keeps of it, as it is now: for the hub, which writes the file.
    void copy_to(WorldKept& out) {
        out.scheduled = timers_.all();
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        out.sequences = sequences_;
        out.sequence_seeds = sequence_seeds_;
        out.stopwatches = stopwatches_.kept();
        out.last_map = last_map();
        out.map_starts = map_starts_;
    }

  private:
    // RandomSequences.createSequence: "(includeWorldSeed ? worldSeed : 0L) ^ salt", and the name over it if it is to count.
    worldgen::Seed128 begun(std::string_view name, const SequenceSeeds& s) const {
        const i64 seed = (s.world_seed ? seed_ : 0) ^ static_cast<i64>(s.salt);
        return s.sequence_id ? worldgen::sequence_seed(seed, name) : worldgen::sequence_seed(seed);
    }

    std::recursive_mutex mutex_;
    i64 seed_;
    std::vector<RandomSequence> sequences_;
    SequenceSeeds sequence_seeds_;
    std::atomic<i32> last_map_;
    std::vector<MapStart> map_starts_;
    Scoreboard scoreboard_;
    Door door_;
    Names names_;
    ServicesKeys services_keys_;
    Stopwatches stopwatches_;
    Storages storages_;
    Templates templates_;
    TimerQueue timers_;
    Profiles profiles_{names_};  // (behind the names, which its threads write)
};

}  // namespace server
