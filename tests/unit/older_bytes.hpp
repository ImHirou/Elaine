// SPDX-License-Identifier: GPL-3.0-or-later
// Files of ours as an older version of the game had them, for tests: made of the bytes of today by leaving out what those did not
// say, or put together by hand - where the numbers in them are that version's.
#pragma once

#include <gtest/gtest.h>

#include <span>
#include <vector>

#include "proto/gen/current.hpp"
#include "world/older.hpp"

namespace older_bytes {

using Bytes = std::vector<u8>;

// A chunk's bytes (world/chunk_io.hpp) as one of the versions before 6 had them, which did not say their data version
// - the two bytes behind the flags -, of a chunk each of whose sections has one biome: that was written as it is. What it holds
// by numbers is taken for 26.3's then.
inline Bytes chunk_of_version(u8 version, std::span<const u8> now) {
    EXPECT_EQ(now[0], 7);
    EXPECT_EQ(now[2] | now[3] << 8, proto::gen::kWorldVersion);
    Bytes old(now.begin(), now.end());
    old.erase(old.begin() + 2, old.begin() + 4);
    old[0] = version;
    return old;
}

// Which number 26.3 had for what is `now` in this version; kGone: it had none.
inline u32 then(world::older::Kind kind, u32 now) {
    const world::older::Numbers* old = nullptr;
    EXPECT_TRUE(world::older::numbers_unsaid(old));
    if (!old) return now;
    for (u32 n = 0; n < old->count(kind); ++n)
        if (old->now(kind, n) == now) return n;
    return world::older::kGone;
}
inline u32 item_then(u32 now) { return then(world::older::Kind::kItem, now); }
inline u32 state_then(u32 now) {
    const world::older::Numbers* old = nullptr;
    EXPECT_TRUE(world::older::numbers_unsaid(old));
    if (!old) return now;
    for (u32 n = 0; n < old->state_count(); ++n)
        if (old->state(n) == now) return n;
    return world::older::kGone;
}

}  // namespace older_bytes
