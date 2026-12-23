// SPDX-License-Identifier: GPL-3.0-or-later
// What a behaviour remembers of blocks, by the block (AcquirePoi's Long2ObjectOpenHashMap, SetClosestHomeAsWalkTarget's
// Long2LongOpenHashMap): on the heap from the first one on, and given back with the brain it is of (BehaviorOps::end) - a
// behaviour's state is plain data that nobody destroys, and begins as noughts.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "proto/wire.hpp"

namespace server {

// `V` is plain data. A power of two of entries, half of them taken at the most. Nought in all its bytes it is empty.
template <class V>
struct PlaceMap {
    struct Entry {
        proto::BlockPos at;
        bool taken;
        V of;
    };
    Entry* entries;
    u32 size, count;

    V* find(proto::BlockPos at) const {
        if (count == 0) return nullptr;
        for (u32 i = home(at);; i = (i + 1) & (size - 1)) {
            if (!entries[i].taken) return nullptr;
            if (entries[i].at == at) return &entries[i].of;
        }
    }
    V& add(proto::BlockPos at) {  // (one that is not in it yet)
        if ((count + 1) * 2 > size) lay(std::max<u32>(16, size * 2), [](const V&) { return true; });
        return put(at);
    }
    // "entrySet().removeIf(..)"
    template <class Gone>
    void remove_if(Gone&& gone) {
        u32 left = 0;
        for (u32 i = 0; count != 0 && i < size; ++i) left += entries[i].taken && !gone(entries[i].of);
        if (left != count) lay(size, [&](const V& v) { return !gone(v); });
    }
    void clear() {
        if (count == 0) return;
        std::memset(static_cast<void*>(entries), 0, size * sizeof(Entry));
        count = 0;
    }
    void release() {
        std::free(entries);
        *this = {};
    }

  private:
    u32 home(proto::BlockPos at) const {
        const u64 key = static_cast<u64>(static_cast<u32>(at.x)) << 32 ^ static_cast<u64>(static_cast<u32>(at.z)) << 12 ^
                        static_cast<u32>(at.y);
        return static_cast<u32>((key * 0x9E3779B97F4A7C15ull) >> 32) & (size - 1);
    }
    V& put(proto::BlockPos at) {
        u32 i = home(at);
        while (entries[i].taken) i = (i + 1) & (size - 1);
        entries[i].at = at, entries[i].taken = true;
        ++count;
        return entries[i].of;
    }
    template <class Stays>
    void lay(u32 places, Stays&& stays) {
        Entry* const old = entries;
        const u32 had = size;
        entries = static_cast<Entry*>(std::calloc(places, sizeof(Entry)));
        if (!entries) std::abort();
        size = places, count = 0;
        for (u32 i = 0; i < had; ++i)
            if (old[i].taken && stays(old[i].of)) put(old[i].at) = old[i].of;
        std::free(old);
    }
};

}  // namespace server
