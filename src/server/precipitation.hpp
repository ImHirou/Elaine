// SPDX-License-Identifier: GPL-3.0-or-later
// Which chunks the sky may do anything to (server/precipitation.cpp), and nothing of the game's: where it is cold at some height,
// where one beside it is, where a cauldron stands. Told as a chunk comes and goes, and as a cauldron is set; read every tick.
#pragma once

#include <unordered_map>
#include <vector>

#include "base/types.hpp"

namespace server {

class SkyChunks {
  public:
    // Why one is listed. kCold: it, or one beside it, has a biome that is cold somewhere - which biome a block is in is asked of
    // the cells about it, and those may be the next chunk's; kColdItself: it has.
    enum Why : u8 { kCauldron = 1, kCold = 2, kColdItself = 4 };
    struct Chunk {
        i32 x, z;
        u8 why;
    };

    const std::vector<Chunk>& list() const { return list_; }
    // How many are kCold: without one nothing happens under a clear sky.
    u32 cold() const { return cold_; }
    u8 why(i32 x, i32 z) const {
        const auto at = at_.find(key(x, z));
        return at == at_.end() ? u8{0} : list_[at->second].why;
    }

    // The chunk is listed for `why`, beside whatever it is there for.
    void add(i32 x, i32 z, u8 why) {
        const auto [at, fresh] = at_.try_emplace(key(x, z), static_cast<u32>(list_.size()));
        if (fresh) list_.push_back({x, z, 0});
        Chunk& c = list_[at->second];
        cold_ += (why & ~c.why & kCold) != 0;
        c.why |= why;
    }

    // A chunk has come into the world. `here(x, z)`: is that one there? A cold one lists those about it - who comes later finds
    // it listed.
    template <class Here>
    void arrive(i32 x, i32 z, bool cold, bool cauldron, Here&& here) {
        if (cauldron) add(x, z, kCauldron);
        if (cold) add(x, z, kCold | kColdItself);
        if (!cold && cold_ == 0) return;
        for (i32 dz = -1; dz <= 1; ++dz) {
            for (i32 dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) continue;
                if (cold && here(x + dx, z + dz)) add(x + dx, z + dz, kCold);
                if (!cold && (why(x + dx, z + dz) & kColdItself)) add(x, z, kCold);
            }
        }
    }

    // ...and leaves it. (Those about it stay as they are: a chunk that is asked in vain costs what one costs.)
    void leave(i32 x, i32 z) {
        const auto at = at_.find(key(x, z));
        if (at == at_.end()) return;
        const u32 place = at->second;
        cold_ -= (list_[place].why & kCold) != 0;
        at_.erase(at);
        if (place + 1 != list_.size()) {
            list_[place] = list_.back();
            at_[key(list_[place].x, list_[place].z)] = place;
        }
        list_.pop_back();
    }

  private:
    static u64 key(i32 x, i32 z) { return static_cast<u64>(static_cast<u32>(x)) << 32 | static_cast<u32>(z); }

    std::vector<Chunk> list_;
    std::unordered_map<u64, u32> at_;  // by chunk: its place in the list (asked as a chunk comes and goes, never in a tick)
    u32 cold_ = 0;
};

}  // namespace server
