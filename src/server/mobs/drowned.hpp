// SPDX-License-Identifier: GPL-3.0-or-later
// What of a drowned and of a zombie villager is arithmetic over what they are handed, and no game: for their own files
// (mob_drowned.cpp, mob_zombie_villager.cpp) and for the unit tests (tests/unit/mobs/drowned_test.cpp).
#pragma once

#include "ai/mind.hpp"
#include "nbt/nbt.hpp"

namespace server::drowned {

// Drowned$DrownedMoveControl.tick, of one that wants to swim and is in water: it is lifted a little where it `rises` ("target !=
// null && target.getY() > mob.getY() || mob.isSearchingForLand()"); with a way to go it turns there and comes up to its speed by
// an eighth of the way a tick, and that pushes it - up or down by which way of the two it has to go, ahead and aside by how far
// it is. `vel`: its velocity, `path_done`: getNavigation().isDone().
void swim(ai::Mind& m, ai::Self& self, double vel[3], bool rises, bool path_done);
// ...and where it does not swim, ahead of MoveControl's: off the ground it is pulled down.
void sink(const ai::Self& self, double vel[3]);

}  // namespace server::drowned

namespace server::zombie_villager {

// `Gossips` (GossipContainer.CODEC), of what one has heard: a list of {Target: a UUID, Type: a GossipType, Value: more than
// nought}; an entry that is none of those is left out, and the others are read (TagValueInput.read). `cured_by`: the player it
// owes its life to. Being cured is worth as much as a villager thinks of anybody - "gossips.add(id, MAJOR_POSITIVE, 20);
// gossips.add(id, MINOR_POSITIVE, 25)": the most there is of either (GossipType.max), whatever it had heard before.
void put_gossips(nbt::Tag heard, const Uuid* cured_by, nbt::Writer& w);

// ZombieVillager.getConversionProgress, of how much nearer a tick brings it: by one - and one tick in a hundred by as many more
// as iron bars and beds are about it, each by a draw, of no more than fourteen. `helps(x, y, z)`: is one so many blocks from the
// corner of the eight by eight by eight about it; `next_float`: "random.nextFloat()".
template <class Helps, class Draw>
i32 conversion_progress(Helps&& helps, Draw&& next_float) {
    i32 amount = 1;
    if (!(next_float() < 0.01f)) return amount;
    u32 found = 0;
    for (i32 x = 0; x < 8 && found < 14; ++x)
        for (i32 y = 0; y < 8 && found < 14; ++y)
            for (i32 z = 0; z < 8 && found < 14; ++z) {
                if (!helps(x, y, z)) continue;
                if (next_float() < 0.3f) ++amount;
                ++found;
            }
    return amount;
}

}  // namespace server::zombie_villager
