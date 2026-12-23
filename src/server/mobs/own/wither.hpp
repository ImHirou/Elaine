// SPDX-License-Identifier: GPL-3.0-or-later
// What a wither keeps behind its mind (server/mobs/mob_wither.cpp). For how long it gathers its strength yet, and whom each of
// its heads is after, are shown and so the entity's (gen::shown: wither_boss::kIdInv, kTargetA .. kTargetC). Nothing of this is
// saved.
#pragma once

namespace server {

struct WitherOwn {  // WitherBoss
    // Of the two heads beside the middle one:
    i32 next_head_update[2];   // nextHeadUpdate: the tick of its own that each looks again in
    i32 idle_head_updates[2];  // idleHeadUpdates: how often each found nobody (a hit counts for three): after fifteen it shoots
                               // anywhere
    i32 destroy_blocks_tick;   // destroyBlocksTick: so many ticks more, and it breaks what is about it
    // getAlternativeTarget(0) as its last tick left it: whom it goes for as the next begins (Game::acts_first), whatever it has
    // thought of by then - of one that rests the thought comes before the body.
    i32 goes_for;
    BossBar* bar;  // bossEvent (Game::mob_bars_ has it)
};
MOBS_OWN(WitherBoss, WitherOwn)

}  // namespace server
