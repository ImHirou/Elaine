// SPDX-License-Identifier: GPL-3.0-or-later
// `/debug start | stop` (DebugCommand) and `/perf start | stop` (PerfCommand), and a game's part in what they record: who
// records, and what is written, is server/profile.hpp. `/debug function` is a run's (server/commands/debug.cpp).
#pragma once

#include "server/commands/command.hpp"
#include "server/game.hpp"
#include "server/profile.hpp"

namespace server {

// A game's part in what is recorded. One that has none has no such thing, and what the loop does then is to look at one word, and
// at a pointer for each of its phases.
struct ProfilingState {
    bool clock = false;     // it leads, and counts the ticks of `/debug start`
    bool collects = false;  // it leads, and waits for what the others had of one that is over
    u32 round = 0;          // the recording that `laps` are of; 0: none
    profile::Laps laps;
    // (it leads) as it began, and as it ended
    std::vector<base::ThreadTime> threads;
    struct Ended {
        u64 ns = 0;
        u32 ticks = 0;
        std::vector<profile::Thread> threads;
    };
    std::vector<Ended> ended;  // of those that are collected, in their order

    void end(profile::Phase p) {
        if (round != 0) laps.end(p, base::now_ns());
    }
};

struct Game::Profiling {
    // ---- the commands
    static i32 debug_start(cmd::Invocation& in);
    static i32 debug_stop(cmd::Invocation& in);
    static i32 perf_start(cmd::Invocation& in);
    static i32 perf_stop(cmd::Invocation& in);

    // ---- the loop's (Game::run)
    using State = ProfilingState;
    // A loop begins, and the one before it is over: with that a recording ends, and with this the next begins.
    static void loop_begins(Game& g);
    static void loop_ends(Game& g, u64 sent);
    static void stop(Game& g);  // the server stops: what is written is waited for, and nothing else ("cancelRecordingMetrics")

  private:
    static bool leads(const Game& g);
    static void hand_over(Game& g, State& s);
    static void ended(Game& g, State& s, const profile::Recorder::Over& over);
    static void write(Game& g, State& s, profile::Recorder::Whole&& whole);
    struct Writing;
    static void write_work(base::Task& t);
    static void write_done(base::Task& t);
};

}  // namespace server
