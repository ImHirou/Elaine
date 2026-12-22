// SPDX-License-Identifier: GPL-3.0-or-later
// What the classes of LongJumpToRandomPos share, for a class that chooses its landing in another way
// (LongJumpToPreferredBlock, a frog's: it overrides start and getJumpCandidate, and is made with a landing test of its
// own). Such a class is a kind of its own in gen_brains.BEHAVIORS, its state begins with a LongJumpState, and its
// functions are Behaviors::long_jump_can_start, long_jump_can_still_use, a start of its own that calls
// long_jump_start first, and a tick of its own:
//
//     if (long_jump_take_off(t, s)) return;
//     --s.tries;
//     ai::JumpCandidates left(...);
//     long_jump_pick(t, row, s, left, <getJumpCandidate>, <acceptableLandingSpot>);
//
// What such a row is made with is what LongJumpToRandomPos's is (gen::mobs::BehaviorRow: f, n).
#pragma once

#include "server/mobs/behaviors.hpp"

#include "ai/long_jump.hpp"

namespace server {

// LongJumpToRandomPos.pickCandidate: of the candidates that are left, one after another - `next(pos)` is
// getJumpCandidate (false: none this time), `lands(pos)` the acceptableLandingSpot it was made with - the first it can
// land on, can jump to, and cannot walk to within eight blocks. It looks at each it has a jump to, and settles on that
// one, or on none: the whole list is gone through in the tick it is asked in - which is the one the behaviour starts
// in (start and the first tick are one Brain.tick) - so the list is this function's caller's, and not the state's.
//
// What it costs: a mob on level ground finds a jump to every block of its level about it - 120, for a goat - and a
// path to each of them, so it asks for 120 paths no longer than eight, in one tick, to jump nowhere; and is asked
// again after half its cooldown (a goat: 300 to 600 ticks).
template <class Next, class Lands>
void Behaviors::long_jump_pick(T& t, const Row& row, LongJumpState& s, ai::JumpCandidates& left, Next&& next, Lands&& lands) {
    const i32 mob_x = proto::floor_int(t.self.x), mob_z = proto::floor_int(t.self.z);
    while (!left.empty()) {
        proto::BlockPos pos;
        if (!next(pos)) continue;
        // isAcceptableLandingPosition: nowhere above or below itself, whatever its class says
        if ((mob_x == pos.x && mob_z == pos.z) || !lands(pos)) continue;
        double jump[3];
        if (!long_jump_vector(t, row, pos, jump)) continue;
        set_look_target(t, block_tracker(pos));
        ai::Path* path = ai::nav_create_path_within(t.way(), t.goer(), t.env, pos, 0, 8);  // MIN_PATHFIND_DISTANCE_TO_VALID_JUMP
        const bool walks = path && path->reached;
        if (path && path != t.way().nav.path) t.env.pool.drop(path);
        if (walks) continue;
        s.jump[0] = jump[0], s.jump[1] = jump[1], s.jump[2] = jump[2];
        s.has_jump = true;
        s.prepare_start = t.env.game_time;
        break;
    }
    s.more = !left.empty();
}

}  // namespace server
