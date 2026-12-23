// SPDX-License-Identifier: GPL-3.0-or-later
// What a bee keeps behind its mind (server/mobs/mob_bee.cpp): the fields of Bee, and of its goals those that somebody else reads.
// Whether it rolls, has stung and has nectar is shown: gen::entity_data::bee::kFlags.
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct BeeOwn {
    NeutralOwn anger;        // (its end is shown as well: ClassCode<Bee>::anger_ends)
    i32 time_since_sting;    // timeSinceSting
    i32 without_nectar;      // ticksWithoutNectarSinceExitingHive: any int of a tag
    i32 stay_out;            // stayOutOfHiveCountdown: likewise
    i32 crops_grown;         // numCropsGrownSincePollination: likewise
    i32 next_hive_search;    // remainingCooldownBeforeLocatingNewHive
    i32 next_flower_search;  // remainingCooldownBeforeLocatingNewFlower
    i32 under_water;         // underWaterTicks
    proto::BlockPos hive;    // hivePos, savedFlowerPos: where it has one
    proto::BlockPos flower;
    bool has_hive, has_flower;
    bool pollinating;  // BeePollinateGoal.pollinating (ai::Nav::held goes with it: set_pollinating)
    bool in_hive;      // a hive took it in this tick: it is discarded behind it
    bool look_cut;     // its last look for a flower did not come to all there are (nearby_flower)
    u8 blacklisted;    // BeeGoToHiveGoal.blacklistedTargets: how many of these, the oldest first
    proto::BlockPos blacklist[3];
    // BeeGoToHiveGoal.travellingTicks, BeeGoToKnownFlowerGoal's: what an operator is told of
    i32 to_hive_ticks, to_flower_ticks;
    // ValidateHiveGoal, ValidateFlowerGoal: how often each looks (drawn as the goal is made), and the game time it last did
    i32 validate_hive_every, validate_flower_every;
    i64 hive_validated, flower_validated;
    u32 far_flowers;  // its entry of Game::far_flowers_, and one; 0: it has none
};
MOBS_OWN(Bee, BeeOwn)

// Bee.FLAG_ROLL, FLAG_HAS_STUNG, FLAG_HAS_NECTAR
inline constexpr u32 kBeeRolls = 2, kBeeHasStung = 4, kBeeHasNectar = 8;

}  // namespace server
