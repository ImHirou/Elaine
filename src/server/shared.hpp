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
// container out of the jar's rows, which may make maps on its way - so that two games that open
// containers of one table in the same tick draw one after the other, in either order, never from the
// same numbers. The mutex is one a thread may take again: what holds it calls what holds it.
//
// A table that is run as it is written - a line's, a data pack's (Game::Tables) - may take as long as
// its author likes, and holds nothing meanwhile: its sequence is taken out (take_out) and put back when
// it is done. Who asks for the same one in between is of another dimension, and draws from a fork of it.
#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/clock.hpp"
#include "base/types.hpp"
#include "server/access.hpp"
#include "server/commands/stopwatches.hpp"
#include "server/commands/storages.hpp"
#include "server/login/services_keys.hpp"
#include "server/names.hpp"
#include "server/packs/config_burst.hpp"
#include "server/packs/timers.hpp"
#include "server/profile.hpp"
#include "server/profiles.hpp"
#include "server/records/scoreboard.hpp"
#include "server/save/world_info.hpp"
#include "server/templates.hpp"
#include "server/tests/word.hpp"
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
        for (u32 i = 0; i < sequences_.size(); ++i) by_name_.emplace(sequences_[i].name, i);
        timers_.load(kept.scheduled, kept.time.game_time);
    }
    Shared(const Shared&) = delete;
    Shared& operator=(const Shared&) = delete;

    // A sequence that somebody draws from without holding this.
    struct Taken {
        RandomSequence its;
        u32 reset = 0;  // which of the sequences' beginnings it is of
    };

    class Held {
      public:
        explicit Held(Shared& shared) : s_(shared), lock_(shared.mutex_) {}

        // RandomSequences.get: the sequence of that name, begun from the world's seed and the name
        // where nobody drew from it before. The reference holds while this is held.
        RandomSequence& sequence(std::string_view name) {
            if (const auto at = s_.by_name_.find(name); at != s_.by_name_.end()) return s_.sequences_[at->second];
            const worldgen::Seed128 begun = s_.begun(name, s_.sequence_seeds_);
            s_.by_name_.emplace(name, static_cast<u32>(s_.sequences_.size()));
            return s_.sequences_.emplace_back(RandomSequence{std::string(name), begun.lo, begun.hi});
        }
        // The sequence of that name, to draw from while nobody waits for it. What stands in its place until it is back is a fork
        // of it, another each time, so that no two ever draw the same; who comes back last has left what the next one goes on
        // from. With one dimension asking at a time that is vanilla's one sequence, to the bit.
        Taken take_out(std::string_view name) {
            RandomSequence& its = sequence(name);
            Taken out{its, s_.resets_};
            const u64 fork = ++s_.forks_ * worldgen::kGoldenRatio64;
            its.lo = worldgen::mix_stafford13(its.lo ^ fork), its.hi = worldgen::mix_stafford13(its.hi + fork);
            return out;
        }
        // (Of one that was begun anew meanwhile nothing is left to go on with.)
        void put_back(const Taken& from) {
            if (from.reset != s_.resets_) return;
            RandomSequence& its = sequence(from.its.name);
            its.lo = from.its.lo, its.hi = from.its.hi;
        }
        // ...where it stands, of one that is only looked at: nothing is begun, nothing kept.
        worldgen::Seed128 peek_sequence(std::string_view name) const {
            if (const auto at = s_.by_name_.find(name); at != s_.by_name_.end())
                return {s_.sequences_[at->second].lo, s_.sequences_[at->second].hi};
            return s_.begun(name, s_.sequence_seeds_);
        }
        // RandomSequences.reset: the sequence of that name begins anew, from the world's defaults or from what is given.
        void reset_sequence(std::string_view name, const SequenceSeeds* from = nullptr) {
            const worldgen::Seed128 begun = s_.begun(name, from ? *from : s_.sequence_seeds_);
            RandomSequence& its = sequence(name);
            its.lo = begun.lo, its.hi = begun.hi;
            ++s_.resets_;
        }
        // RandomSequences.setSeedDefaults, clear: how many there were. (No reference to one is to be kept over this.)
        void set_sequence_seeds(const SequenceSeeds& seeds) { s_.sequence_seeds_ = seeds; }
        u32 clear_sequences() {
            const u32 n = static_cast<u32>(s_.sequences_.size());
            s_.sequences_.clear(), s_.by_name_.clear();
            ++s_.resets_;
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
    // ...and what a client is told as it is configured, which a reactor's thread asks once a login as well.
    packs::ConfigBurst& burst() { return burst_; }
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
    // Where tests run, and which failed: a mutex of its own.
    TestsWord& tests() { return tests_; }
    // Whether the loops are recorded, for whom, and what of it is there: `/debug start`, `/perf` (a mutex of its own, but for one
    // word that every game looks at once a loop).
    profile::Recorder& recorder() { return recorder_; }

    // The server stops: the hub says so, and a game hears it by mail, where its loop begins. What it is in the middle of is done
    // before that; but a run of commands may be as long as a pack has made it. So whoever may be long asks this as it goes on
    // (Game::Run::stops): has the server been stopping for a second? Once it has it always has, whichever thread asks.
    void stop() { stops_ns_.store(base::now_ns(), std::memory_order_relaxed); }
    bool stopping() const {
        const u64 since = stops_ns_.load(std::memory_order_relaxed);
        return UNLIKELY(since != 0) && base::now_ns() - since > base::kNsPerSec;
    }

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

    CACHE_ALIGNED std::atomic<u64> stops_ns_{0};  // (looked at with every command: beside nothing that is written)
    CACHE_ALIGNED std::recursive_mutex mutex_;
    i64 seed_;
    std::vector<RandomSequence> sequences_;  // in the order they were begun
    std::map<std::string, u32, std::less<>> by_name_;
    u64 forks_ = 0;   // how many were taken out
    u32 resets_ = 0;  // how often any was begun anew
    SequenceSeeds sequence_seeds_;
    std::atomic<i32> last_map_;
    std::vector<MapStart> map_starts_;
    Scoreboard scoreboard_;
    Door door_;
    packs::ConfigBurst burst_;
    Names names_;
    ServicesKeys services_keys_;
    Stopwatches stopwatches_;
    Storages storages_;
    Templates templates_;
    TestsWord tests_;
    profile::Recorder recorder_;
    TimerQueue timers_;
    Profiles profiles_{names_};  // (behind the names, which its threads write)
};

}  // namespace server
