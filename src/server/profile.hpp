// SPDX-License-Identifier: GPL-3.0-or-later
// What a server that is slow has to say of itself: who records it, and what is written of it - `/perf`, and the clock of
// `/debug start` (docs/conventions/commands.md, "/debug and /perf").
//
// Vanilla has one tick loop and a profiler that is told every method it enters; its files speak of a Java machine. Here each
// dimension has a loop of its own, whose phases are timed at their borders - some twenty a loop, by the clock -, and what the
// threads beside them did (the reactors, the workers, the hub) is what the system says of each: how long it had a processor, and
// how long it wanted one and had none.
//
//   Recorder    the server's: whether anything is recorded, for whom, and what the games have handed over. Behind a mutex of its
//               own, but for one word that every game looks at once a loop.
//   Laps        a game's, while it is recorded: what each phase of this loop took. Its thread's alone, and handed over whole.
//   Report      all of it together, as a worker is handed it: from here on nothing asks the server for anything.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/clock.hpp"
#include "base/platform.hpp"
#include "base/types.hpp"
#include "server/commands/command.hpp"

namespace server::profile {

// What a loop of a dimension does, in its order (Game::run). One that stands in two places of the loop is both.
enum class Phase : u8 {
    kMail,           // chunks from the workers, the hub's mail
    kPackets,        // what the clients sent, and who arrived
    kOthers,         // it stood still for another dimension's commands
    kFresh,          // chunks that came: what is done once in each
    kFunctions,      // `load` and `tick` of the data packs
    kTime,           // clocks, border, weather, sleep
    kBlockTicks,     // scheduled ticks of blocks and fluids, `/schedule`
    kSpawning,       // raids, thunder, mobs that come by themselves
    kRandomTicks,    // ...and ice and snow
    kChanges,        // block changes told to who sees them
    kKeeping,        // chunks that leave or are saved, the other files
    kTracker,        // entities shown to who sees them
    kBlockEvents,    // pistons and the like
    kEntities,       // their own ticks
    kPlayers,        // mining, menus, advancements, each player's own tick
    kBlockEntities,  // furnaces, hoppers, spawners, hives
    kCommands,       // the console's lines, those that waited, tests
    kHouse,          // keep-alives, the scoreboard, the locator bar, notes
    kChunksSent,     // chunks put together for the players, and who leaves
    kFlush,          // a tick's bytes handed to the reactors
};
inline constexpr u32 kPhases = static_cast<u32>(Phase::kFlush) + 1;
std::string_view name_of(Phase p);  // "block entities"

struct Loop {
    u64 at = 0;      // ns since the recording began
    u64 took = 0;    // from its beginning to its last byte handed over
    u64 waited = 0;  // ...and from there to the next one
    u64 phase[kPhases] = {};
    u64 sent = 0;  // bytes
    u32 players = 0, entities = 0, chunks = 0;
    u32 out = 0;  // tasks of this dimension that workers had when it ended
};

struct Dimension {
    std::string name;
    u64 ns_per_tick = 0;  // the pace that was asked for
    // The loop it was at as the recording began: how long that took in all, if it is no part of `loops`; 0: there was none.
    u64 under_way = 0;
    std::vector<Loop> loops;
    // Of a sprint there may be a hundred thousand: those over kMostLoops are counted and no more.
    u64 loops_over = 0;
    // As it ended: what there was, by what it is.
    std::vector<std::pair<std::string, u64>> holds;
    std::vector<std::pair<std::string, u32>> entity_types;  // the most first
};
inline constexpr usize kMostLoops = 65536;

struct Thread {
    std::string name;
    u64 ran = 0, wanted = 0;  // ns: on a processor; ready to run, and none was free
};
// What the threads did between two looks at them. (One that has ended since is not told of.)
std::vector<Thread> between(std::span<const base::ThreadTime> before, std::span<const base::ThreadTime> after);

struct Report {
    std::string version;
    u64 ns = 0;
    u32 ticks = 0;  // of the overworld: whose loop is the server's to vanilla
    std::vector<Dimension> dimensions;
    // A dimension that has not handed over what it had: how long it had been at one loop when this was written - or, of one that
    // has begun none since before the recording did, for how long at the least.
    struct Stood {
        std::string name;
        u64 ns = 0;
        bool since_before = false;
    };
    std::vector<Stood> stood;
    std::vector<Thread> threads;
    std::vector<std::pair<std::string, std::string>> system;      // SystemReport: a line each
    std::vector<std::pair<std::string, std::string>> game_rules;  // dumpGameRules
};

// ---- the arithmetic: of all values, which are sorted by it
struct Spread {
    double mean = 0;
    u64 usual = 0;  // ninety-five of a hundred are no more: the one at (int)(n * 0.95) of the sorted, as `/tick query` has it
    u64 worst = 0;
};
Spread spread_of(std::vector<u64>& values);

std::string text_of(const Report& r);      // server/profiling.txt
std::string json_of(const Report& r);      // server/profiling.json
std::string loops_of(const Dimension& d);  // server/metrics/ticking-<dimension>.csv
std::string lines_of(std::span<const std::pair<std::string, std::string>> of, std::string_view between);

struct Entry {
    std::string name;
    std::string bytes;
};
std::vector<Entry> files_of(const Report& r);
// An archive of them (APPNOTE.TXT; no zip64: nothing here is that large), deflated where that is shorter. `at`: when, in seconds
// since 1970.
std::vector<u8> zip_of(std::span<const Entry> files, i64 at);

// Util.getFilenameFormattedDateTime: "yyyy-MM-dd_HH.mm.ss", at the time of day where the server is.
std::string file_time(i64 seconds);
// FileUtil.sanitizeName, and as long as a file's name may be with `ending` and a number.
std::string fit_name(std::string name, std::string_view ending);
// FileUtil.findAvailableName, of a name that is fit: a file in `dir` that is made here and now, and so nobody else's - with "
// (1)" behind its name if there is one already, and so on. `is`: what it is called. kNoFile: it cannot be made
// (base::file_error).
base::File new_file(const std::string& dir, const std::string& name, std::string_view ending, std::string& is);

// ---------------------------------------------------------------------------- while it is recorded

struct Laps {
    Dimension of;
    Loop now;
    u64 began = 0;  // the recording
    u64 loop = 0;   // this loop
    u64 last = 0;   // the end of the last phase

    void begin(u64 at) { now = {}, loop = last = at, now.at = at - began; }
    void end(Phase p, u64 at) { now.phase[static_cast<u32>(p)] += at - last, last = at; }
    // The next one begins, or nothing more is recorded: this one is whole.
    void close(u64 at) {
        if (loop == 0) return;
        now.waited = at - loop - now.took;
        if (LIKELY(of.loops.size() < kMostLoops))
            of.loops.push_back(now);
        else
            ++of.loops_over;
        loop = 0;
    }
};

class Recorder {
  public:
    // Another number than before: something begins or ends that a game has a part in. Asked by every game, once a loop.
    u32 word() const { return word_.load(std::memory_order_acquire); }
    // Something waits for a loop: a server that nobody is on makes it (Game::unsettled).
    bool waits() const { return waits_.load(std::memory_order_acquire); }

    // ---- `/debug start`, `/debug stop`: MinecraftServer.isTimeProfilerRunning, startTimeProfiler, stopTimeProfiler
    // False: it runs already.
    bool start_clock();
    struct Clocked {
        u64 ns = 0;
        u32 ticks = 0;
    };
    // Nothing: it does not run. (One that was started in this very tick has not begun: that comes to nought, and it begins with
    // the next tick all the same - "debugCommandProfilerDelayStart" stays.)
    std::optional<Clocked> stop_clock(u64 now);
    void tick() { ticks_.fetch_add(1, std::memory_order_relaxed); }  // the overworld's game: MinecraftServer.tickCount

    // ---- `/perf`: isRecordingMetrics, startRecordingMetrics, finishRecordingMetrics
    static constexpr u64 kLasts = 10 * base::kNsPerSec;  // ActiveMetricsRecorder.PROFILING_MAX_DURATION_SECONDS
    bool recording() const;
    // It begins with the overworld's next tick. (Asked for twice before that it is recorded once, for who asked last.)
    void start(const cmd::Source& source);
    void finish();  // ...with the end of this tick

    // ---- the games
    struct State {
        u32 word = 0;        // as of which word()
        bool clock = false;  // ticks are counted
        u32 round = 0;       // which recording it is; 0: none
        u64 began = 0;
        bool collects = false;  // some game has not handed over what it had of an earlier one
    };
    // What is so from here on. `leads`: the overworld's game, with whose tick what was asked for begins.
    State look(bool leads, u64 now);
    // The leading game, at the end of a tick: has it lasted? Then it is over, and this is who asked for it. `games`: who is to
    // hand over what it has, a bit a dimension.
    struct Over {
        cmd::Source source;
        u64 ns = 0;
    };
    std::optional<Over> over(u64 now, u32 games);
    void hand(u32 round, u32 dimension, Dimension&& what);
    // Any game that is recorded, as each of its loops begins.
    static constexpr u32 kMostDimensions = 31;  // (server/dimensions.hpp's)
    void loop_began(u32 dimension, u64 at) { loop_began_[dimension].store(at, std::memory_order_relaxed); }
    struct Whole {
        cmd::Source source;
        std::vector<Dimension> dimensions;  // in the order of theirs
        struct Missing {
            u32 dimension = 0;
            u64 ns = 0;  // Report::Stood
            bool since_before = false;
        };
        std::vector<Missing> missing;
    };
    // All of an ended one, once every game has handed over its own - with the loop it was at as it ended, which may be the
    // longest of all: that is waited for ten seconds, as long as a run of commands waits for a game (FloorEnd). Nobody stands for
    // it.
    std::optional<Whole> take(u64 now);

  private:
    void changed();  // (with the mutex held)
    static constexpr u64 kPatience = 10 * base::kNsPerSec;

    std::atomic<u32> word_{0};
    std::atomic<bool> waits_{false};
    std::atomic<u32> ticks_{0};
    std::atomic<u64> loop_began_[kMostDimensions] = {};  // 0: none since the recording began
    mutable std::mutex mutex_;
    bool clock_asked_ = false, clock_ = false;
    u64 clock_began_ = 0;
    u32 clock_from_ = 0;
    std::optional<cmd::Source> asked_, for_;  // it begins with the next tick; it is recorded
    bool finish_ = false;
    u32 rounds_ = 0;
    u64 began_ = 0;
    struct Gathered {
        u32 round = 0;
        cmd::Source source;
        u64 began = 0, until = 0;
        u32 waits_for = 0;
        std::vector<std::pair<u32, Dimension>> of;
    };
    std::vector<Gathered> gathered_;
};

}  // namespace server::profile
