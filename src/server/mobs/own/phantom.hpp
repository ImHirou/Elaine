// SPDX-License-Identifier: GPL-3.0-or-later
// What a phantom keeps beside its goals (server/mobs/mob_phantom.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct PhantomOwn {          // Phantom
    double target[3];        // moveTargetPoint: where its move control takes it
    proto::BlockPos anchor;  // anchorPoint: what it circles about, where it has one
    bool has_anchor;
    bool swoops;    // attackPhase: SWOOP; else CIRCLE
    float speed;    // PhantomMoveControl.speed
    i32 next_scan;  // PhantomAttackPlayerTargetGoal.nextScanTick: here, for the goal is not made with nought
};
MOBS_OWN(Phantom, PhantomOwn)

}  // namespace server
