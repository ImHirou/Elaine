// SPDX-License-Identifier: GPL-3.0-or-later
// Whose turn it is to be told all of a map that hangs in a frame, and how much of that goes in one loop (Game::tend_framed,
// server/items/map_frames.cpp). Nothing here knows a game: tests/unit/map_test.cpp.
#pragma once

#include <algorithm>
#include <vector>

#include "base/types.hpp"

namespace server {

// Who comes to a wall of maps begins to see all of it at once, and a crowd that comes to it does so together: five hundred
// who see a hundred maps are fifty thousand maps to tell of, of up to 16 KiB each. They stand in line: everybody is told one map
// before anybody is told a second, and who had no turn in a loop is first in the next.
class FramedLine {
  public:
    // So many for one player in a loop: a wall of a hundred is there within a second.
    static constexpr u32 kAtOnce = 8;
    // ...and so many bytes for all of them together. Each is enciphered for who gets it (net::Reactor), at some 3 ns: a
    // millisecond and a half.
    static constexpr usize kBytes = 512u << 10;

    enum class Answer : u8 {
        kGone,   // it is not to be told of that one any more
        kWaits,  // not yet: it is asked about again, behind its others
        kTold,
    };

    bool empty() const { return line_.empty(); }

    void ask(u32 seat, u32 map) {
        if (asks_.size() <= seat) asks_.resize(seat + 1);
        if (asks_[seat].left() == 0) line_.push_back(seat);
        asks_[seat].maps.push_back(map);
    }

    // Whoever sits there from now on has asked for nothing.
    void forget(u32 seat) {
        if (seat >= asks_.size() || asks_[seat].left() == 0) return;
        asks_[seat] = {};
        std::erase(line_, seat);
    }

    // One loop's. `tell(seat, map, bytes)`: an Answer, and how many bytes it took. (It asks for nothing itself.)
    template <class F>
    void serve(F&& tell) {
        given_.assign(asks_.size(), 0);
        served_.clear();
        usize at = 0, gone = 0;
        while (at < line_.size() && gone < kBytes) {
            const u32 seat = line_[at++];
            Asks& asks = asks_[seat];
            bool told = false;
            for (usize left = asks.left(); left != 0 && !told; --left) {
                const u32 map = asks.maps[asks.at++];
                usize bytes = 0;
                const Answer answer = tell(seat, map, bytes);
                if (answer == Answer::kWaits) asks.maps.push_back(map);
                if (answer == Answer::kTold) told = true, gone += bytes;
            }
            if (asks.left() == 0) {
                asks.maps.clear(), asks.at = 0;
                continue;
            }
            if (asks.at >= 64 && asks.at * 2 >= asks.maps.size())
                asks.maps.erase(asks.maps.begin(), asks.maps.begin() + static_cast<std::ptrdiff_t>(asks.at)), asks.at = 0;
            (told && ++given_[seat] < kAtOnce ? line_ : served_).push_back(seat);
        }
        line_.erase(line_.begin(), line_.begin() + static_cast<std::ptrdiff_t>(at));
        line_.insert(line_.end(), served_.begin(), served_.end());
    }

  private:
    struct Asks {
        std::vector<u32> maps;
        usize at = 0;  // the first that was not answered
        usize left() const { return maps.size() - at; }
    };
    std::vector<Asks> asks_;   // by seat
    std::vector<u32> line_;    // the seats that ask for something, each once
    std::vector<u32> served_;  // ...that have had theirs in this loop
    std::vector<u8> given_;    // by seat: how many it was told in this loop
};

// What changes on the maps in frames is told every tenth loop: "this.tickCount % 10 == 0", of every frame in its own loop there;
// here of every map in its own. Of `maps` maps so many have a turn in the loop `tick`...
inline constexpr u64 kFramedTurn = 10;
constexpr usize framed_turns(u64 tick, usize maps) {
    const usize first = static_cast<usize>(tick % kFramedTurn);
    return maps > first ? (maps - first + kFramedTurn - 1) / kFramedTurn : 0;
}
// ...and this is the `k`th of them: another begins each time round, so that it is not always the same who are left out when all
// that may be told in a loop has been.
constexpr usize framed_turn(u64 tick, usize maps, usize k) {
    return static_cast<usize>(tick % kFramedTurn + (k + tick / kFramedTurn) % framed_turns(tick, maps) * kFramedTurn);
}

}  // namespace server
