// SPDX-License-Identifier: GPL-3.0-or-later
// What a dolphin keeps behind its mind (server/mobs/mob_dolphin.cpp). (That it was given a fish, and how moist it is, are shown:
// gen::shown.)
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct DolphinOwn {            // Dolphin
    proto::BlockPos treasure;  // treasurePos, where it has one: none is forgotten but for the next
    proto::BlockPos asked;  // where it was as it last had a worker look for one: what comes back for another place is passed over
    bool has_treasure;
    bool stuck;  // DolphinSwimToTreasureGoal.stuck: here, for what a worker found is told to the dolphin, not to its goal
    u8 search;   // kNoSearch, or a worker looks for the treasure: kSearching for this dolphin's goal, which waits;
                 // kSearchedForNobody where the goal has stopped meanwhile
    static constexpr u8 kNoSearch = 0, kSearching = 1, kSearchedForNobody = 2;
};
MOBS_OWN(Dolphin, DolphinOwn)

}  // namespace server
