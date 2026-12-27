// SPDX-License-Identifier: GPL-3.0-or-later
// What everybody reads and nobody locks is changed while everybody stands: at a `/reload` the packs that are in force, and the
// tables of the program that they change (base/live.hpp) - docs/conventions/data-packs.md, "The switch".
//
// Two kinds of threads read them. **The games**: one of them has all others stand by (server/floor.hpp, "All of them at once"),
// in the middle of nothing, so that no line is under way in any dimension: one that has begun ends with what it began with, and
// the next begins with what there is then. **The workers**: each stands between two of its tasks (WorkerPool::stand). In that
// order, for a worker comes to no end with a task while its owner takes nothing back, and a game that stands goes on with that.
// It takes as long as the slowest of the others has to the end of its tick, and then as the longest task that is being done: an
// area of chunks, some 25 ms.
#pragma once

#include <algorithm>
#include <memory>
#include <utility>

#include "base/clock.hpp"
#include "base/live.hpp"
#include "base/types.hpp"
#include "base/workers.hpp"
#include "server/floor.hpp"

namespace server {

// All of them stand, from when this is made until it goes - or nobody does.
class Standstill {
  public:
    enum Came : u8 {
        kAll,    // they stand
        kLate,   // `missing` have not come in time (a bit each, by owner)
        kAtIt,   // all have, but for a worker: it is in the middle of something
        kStops,  // one of the games has left its loop for good, and may still read what it writes: the server stops
    };
    // Every game of `others` (a bit each, by owner), and every worker - `workers`: null, and they go on, for nothing is changed
    // that a worker reads. Whoever asks is in the middle of nothing itself. They are waited for as long as `span_ns`, all
    // together: for as long those that have come stand there.
    Standstill(FloorEnd& floor, u32 others, base::Workers* workers, u64 span_ns);
    ~Standstill();
    Standstill(const Standstill&) = delete;
    Standstill& operator=(const Standstill&) = delete;

    Came came = kStops;
    u32 missing = 0;

  private:
    FloorEnd& floor_;
    base::Workers* workers_ = nullptr;  // that stand
};

// When it is tried, and how long the others are waited for each time. One of them may be in the middle of something long - a tick
// of seconds, a slow disk -, and all that have come would stand for as long. So nobody stands for more than a quarter of a second
// at first; then all go on for as long, and stand twice as long the next time; and so on until ten seconds have gone by since the
// first time: half of them at the most stood still.
class Tries {
  public:
    static constexpr u64 kFirstNs = 250 * base::kNsPerMs, kAllNs = FloorEnd::kPatienceNs;

    // How long the next one may take; nought: it is not its time yet, or there is none left (over).
    u64 span(u64 now) {
        if (since_ == 0) since_ = now;
        if (now < next_ || over(now)) return 0;
        return std::min(span_, since_ + kAllNs - now);
    }
    void failed(u64 now) { next_ = now + std::exchange(span_, span_ * 2); }
    bool over(u64 now) const { return since_ != 0 && now - since_ >= kAllNs; }
    u64 took(u64 now) const { return since_ == 0 ? 0 : now - since_; }  // since the first

  private:
    u64 since_ = 0, next_ = 0, span_ = kFirstNs;
};

namespace packs {

// The program's tables as the library in force has them (Library::tables), upon what has been made of them once (Once::tables).
// One for the server, WorldInfo's: written as it starts, and by the game that runs functions while everybody stands.
class InForce {
  public:
    // Whether these are another's rows than those that are there.
    bool changes(const std::shared_ptr<const base::LiveRows>& rows) const { return rows != rows_; }
    void put(std::shared_ptr<const base::LiveRows> rows);
    // The first that was put is the start's: what is generated goes by it for good (world::start_tables).
    void started();

  private:
    std::shared_ptr<const base::LiveRows> rows_;  // null: the program's own, but for what was made once
    base::LiveTables tables_;
    bool started_ = false, kept_ = false;
};

}  // namespace packs
}  // namespace server
