// SPDX-License-Identifier: GPL-3.0-or-later
// What `/schedule` puts off (TimerQueue, FunctionCallback, FunctionTagCallback of net.minecraft.world.level.timers): functions,
// and tags of them, by the game time they are due at.
//
// The server has one queue, and any game may write it: a line of a function that ticks may be run in any dimension. So it is
// behind a mutex of its own (server/shared.hpp). The time is the overworld's - vanilla's levels have one between them -, and it
// is the overworld's game that asks what is due (Game::Packs::tick_timers): once a tick, of a number, and never the mutex where
// nothing is.
#pragma once

#include <atomic>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server {

// TimerQueue.Event.Packed: what world.json keeps of one.
struct ScheduledFunction {
    i64 due = 0;           // trigger_time
    std::string name;      // what it is known by and taken away by: the function's identifier, or "#" and the tag's
    std::string function;  // whose lines are run
    bool tag = false;
    bool operator==(const ScheduledFunction&) const = default;
};

class TimerQueue {
  public:
    static constexpr i64 kNever = std::numeric_limits<i64>::max();

    // ---- the overworld's game
    // What time it is there, and whether something is due. (Reads and writes a number each, and is all that a tick costs that has
    // nothing to do.)
    bool due(i64 now) {
        now_.store(now, std::memory_order_relaxed);
        return UNLIKELY(next_.load(std::memory_order_relaxed) <= now);
    }
    // The first that is due by `now`, taken out. False: none.
    bool take(i64 now, ScheduledFunction& out);

    // ---- anybody
    i64 now() const { return now_.load(std::memory_order_relaxed); }  // the overworld's game time, as its last tick had it
    // TimerQueue.schedule: nothing, where one of that name is due at that very time already. `replace`: any other of that name
    // goes.
    void schedule(ScheduledFunction what, bool replace);
    u32 remove(std::string_view name);           // how many there were
    std::vector<std::string> names() const;      // each once
    std::vector<ScheduledFunction> all() const;  // in the order they are run in
    // As world.json had it.
    void load(const std::vector<ScheduledFunction>& kept, i64 now);

    // How many there may be: a function that puts itself off ten times a tick doubles them for ever (vanilla's go on until the
    // memory is full).
    static constexpr usize kMost = 1'000'000;

  private:
    struct Event {
        i64 due;
        u64 order;  // sequentialId: of two that are due at one time the one that was put off first
        ScheduledFunction what;
    };
    static bool later(const Event& a, const Event& b) { return a.due != b.due ? a.due > b.due : a.order > b.order; }
    void changed() { next_.store(events_.empty() ? kNever : events_.front().due, std::memory_order_relaxed); }
    u32 take_out(std::string_view name);

    mutable std::mutex mutex_;
    std::vector<Event> events_;  // a heap: the first is the next
    u64 order_ = 0;
    std::atomic<i64> next_{kNever};
    std::atomic<i64> now_{0};
};

}  // namespace server
