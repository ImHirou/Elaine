// SPDX-License-Identifier: GPL-3.0-or-later
// The chunks that are to be there and tick with nobody near: `/forceload` (TicketStorage's tickets of TicketType.FORCED, one a
// chunk, at ChunkMap.FORCED_TICKET_LEVEL: 31). Such a chunk ticks its entities, those about it their blocks and no entity
// (Game::only_held), those about these are there - and one more about them, for here a chunk ticks only with two about it in the
// world (Game::Ticket::held).
//
// Who asks, asks of a chunk: is it of anybody's - as the walk over the chunks does of each it comes by, and a chunk that has just
// come. So what is kept is not the forced ones alone but, for every chunk in reach of one, how many hold it and for what.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"

namespace server {

class ForcedChunks {
  public:
    static constexpr i32 kEntities = 0, kBlocks = 1, kFull = 2, kHeld = 3;  // how far each goes
    struct Reach {
        u16 held = 0, full = 0, blocks = 0, entities = 0;
    };

    // ChunkPos.pack: by which they are listed ("longStream().sorted()"), and kept.
    static i64 pack(i32 cx, i32 cz) {
        return static_cast<i64>(static_cast<u64>(static_cast<u32>(cx)) | static_cast<u64>(static_cast<u32>(cz)) << 32);
    }
    static i32 x_of(i64 key) { return static_cast<i32>(static_cast<u32>(static_cast<u64>(key))); }
    static i32 z_of(i64 key) { return static_cast<i32>(static_cast<u32>(static_cast<u64>(key) >> 32)); }

    bool empty() const { return forced_.empty(); }
    // Sorted.
    const std::vector<i64>& all() const { return forced_; }
    bool has(i32 cx, i32 cz) const { return std::binary_search(forced_.begin(), forced_.end(), pack(cx, cz)); }
    // What of a chunk is held, and how often; nothing of one that is in no reach.
    Reach at(i32 cx, i32 cz) const {
        if (const auto found = reach_.find(pack(cx, cz)); found != reach_.end()) return found->second;
        return {};
    }
    // TicketStorage.updateChunkForced. False: it was so already.
    bool force(i32 cx, i32 cz, bool on) {
        const i64 key = pack(cx, cz);
        const auto place = std::lower_bound(forced_.begin(), forced_.end(), key);
        const bool there = place != forced_.end() && *place == key;
        if (there == on) return false;
        if (on)
            forced_.insert(place, key);
        else
            forced_.erase(place);
        for (i32 dz = -kHeld; dz <= kHeld; ++dz)
            for (i32 dx = -kHeld; dx <= kHeld; ++dx) {
                const i32 d = std::max(std::abs(dx), std::abs(dz));
                const auto at = reach_.try_emplace(pack(cx + dx, cz + dz)).first;
                Reach& r = at->second;
                const auto count = [&](u16& n, i32 far) { n = static_cast<u16>(n + (d <= far ? on ? 1 : -1 : 0)); };
                count(r.held, kHeld), count(r.full, kFull), count(r.blocks, kBlocks), count(r.entities, kEntities);
                if (r.held == 0) reach_.erase(at);
            }
        return true;
    }

  private:
    std::vector<i64> forced_;
    std::unordered_map<i64, Reach> reach_;
};

}  // namespace server
