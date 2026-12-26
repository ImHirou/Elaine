// SPDX-License-Identifier: GPL-3.0-or-later
// Which columns about the world's spawn somebody who appears there is tried in, and in what order: the numbers of
// net.minecraft.server.level.PlayerSpawnFinder (26.3). What is asked of a column - its ground, and whether there is room on it -
// is Game::find_spawn_place's (server/game.cpp), which may wait for the chunk a column is in and goes on where it was.
//
// The order begins at a column that is drawn and goes on by seventeen, over a square of (2r + 1) x (2r + 1) - or, of one
// with more columns than are ever tried, over the first of them alone, which lie along its northern side. Where seventeen
// divides the number of columns (a radius of 8, 25...) it comes by one in seventeen of them again and again. Both are
// vanilla's.
#pragma once

#include <algorithm>

#include "base/types.hpp"
#include "proto/entity_codec.hpp"
#include "proto/wire.hpp"

namespace server {

struct SpawnSearch {
    static constexpr i32 kMostTries = 1024;  // ABSOLUTE_MAX_ATTEMPTS

    proto::BlockPos about{};  // spawnSuggestion
    i32 radius = 0;
    i32 count = 0;  // candidateCount: 0 - it has not begun
    i32 coprime = 0, offset = 0;
    i32 next = 0;  // nextCandidateIndex: at `count`, it is the spawn itself that is left

    bool begun() const { return count != 0; }
    bool over() const { return next >= count; }

    // findSpawn, then the constructor. `rule`: the game rule respawn_radius; `to_border`: WorldBorder.getDistanceToBorder of
    // the spawn, below nought outside of it. `draw(n)`: RandomSource.nextInt(n).
    template <class Draw>
    static SpawnSearch begin(proto::BlockPos about, i32 rule, double to_border, Draw&& draw) {
        SpawnSearch s;
        s.about = about;
        s.radius = std::max(0, rule);
        const i32 border = proto::floor_int(to_border);
        if (border < s.radius) s.radius = border;
        if (border <= 1) s.radius = 1;  // (also of a rule that says 0)
        // (No border is further off than thirty million: the square of the side is a long.)
        const i64 side = s.side();
        s.count = static_cast<i32>(std::min<i64>(kMostTries, side * side));
        s.coprime = s.count <= 16 ? s.count - 1 : 17;  // getCoprime
        s.offset = static_cast<i32>(draw(static_cast<u32>(s.count)));
        return s;
    }

    // scheduleNext: the column that is next, while it is not over.
    void column(i32& x, i32& z) const {
        const i32 value = (offset + coprime * next) % count, across = static_cast<i32>(side());
        x = about.x + value % across - radius;
        z = about.z + value / across - radius;
    }

  private:
    i64 side() const { return static_cast<i64>(radius) * 2 + 1; }
};

}  // namespace server
