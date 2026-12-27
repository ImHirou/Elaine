// SPDX-License-Identifier: GPL-3.0-or-later
// What everybody reads and nobody locks is changed while everybody stands: at a `/reload` the tables of the program that a data
// pack may change (base/live.hpp) - docs/conventions/data-packs.md, "The switch".
//
// Two kinds of threads read them. **The games**: one of them takes the floor and has all others stand at their next safe place
// (server/floor.hpp), where a game is in the middle of nothing - but perhaps of a line of its own that waits for the floor -, and
// stays until it is let go. **The workers**: each stands between two of its tasks (WorkerPool::stand). In that order, for a
// worker comes to no end with a task while its owner takes nothing back, and a game that stands goes on with that. It takes as
// long as the longest task that is being done: an area of chunks, some 25 ms.
#pragma once

#include <memory>
#include <utility>

#include "base/live.hpp"
#include "base/types.hpp"
#include "base/workers.hpp"
#include "server/floor.hpp"

namespace server {

enum class Standstill : u8 {
    kDone,     // it was changed
    kInALine,  // one of the games stands in the middle of a line of its own: nothing was done. Behind this it has its turn
    kNotNow,   // one of them hangs, or is in the middle of something longer than anybody waits: nothing was done
    kStops,    // one of the games has left its loop for good, and may still read what it writes: the server stops
};

// `change(with)`, while every game of `others` (a bit each, by owner) stands, and every worker. `hangs`: those of them that are
// known not to tick. `workers`: null, and they go on - nothing is changed that a worker reads. `in_a_line`: though a game is in
// the middle of a line, which has begun by what there was and ends by what there is. The floor is taken, if it is not this game's
// yet, and is its caller's to let go (Game::InOneGo): so what is to be told the others is told them while they stand.
Standstill while_all_stand(FloorEnd& floor, u32 others, u32 hangs, base::Workers* workers, bool in_a_line, void (*change)(void*),
                           void* with);

namespace packs {

// The program's tables as the library in force has them (Library::tables), upon what has been made of them once (Once::tables).
// One for the server, WorldInfo's: written as it starts, and by the game that runs functions while everybody stands.
class InForce {
  public:
    // Whether these are another's rows than those that are there.
    bool changes(const std::shared_ptr<const base::LiveRows>& rows) const { return rows != rows_; }
    void put(std::shared_ptr<const base::LiveRows> rows) {
        if (!changes(rows)) return;
        tables_.undo();
        rows_ = std::move(rows);  // (whoever has the library before still holds what these were)
        if (rows_) tables_.apply(rows_->patches());
    }

  private:
    std::shared_ptr<const base::LiveRows> rows_;  // null: the program's own, but for what was made once
    base::LiveTables tables_;
};

}  // namespace packs
}  // namespace server
