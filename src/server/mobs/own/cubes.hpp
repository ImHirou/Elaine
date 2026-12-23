// SPDX-License-Identifier: GPL-3.0-or-later
// What a slime, a magma cube and a sulfur cube keep of what they have in common (server/mobs/mob_cubes.cpp). How large one is
// is shown, and is the entity's (entity::Store::shown, ID_SIZE).
#pragma once

namespace server {

struct CubeOwn {         // AbstractCubeMob, and its CubeMobMoveControl
    float yaw;           // CubeMobMoveControl.yRot: which way it was last told to go
    i32 jump_delay;      // ...jumpDelay: the ticks it stands where it is until its next jump
    bool aggressive;     // ...isAggressive: it waits a third as long
    bool was_on_ground;  // wasOnGround: ...as its last tick ended (it is heard to come down, and its tag says it)
};
MOBS_OWN(AbstractCubeMob, CubeOwn)

}  // namespace server
