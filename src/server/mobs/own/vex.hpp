// SPDX-License-Identifier: GPL-3.0-or-later
// What a vex keeps behind its mind (server/mobs/mob_vex.cpp). That it charges is shown, and so the entity's (gen::shown:
// vex::kFlags).
#pragma once

namespace server {

struct VexOwn {             // Vex
    entity::Ref owner;      // owner: who called it (Game::owner_of)
    proto::BlockPos bound;  // boundOrigin: the block it flies about, if has_bound - else the one it is in
    bool has_bound;
    bool limited;  // hasLimitedLife
    i32 life;      // limitedLifeTicks: at nought it is hurt, and once a second from then on
};
MOBS_OWN(Vex, VexOwn)

}  // namespace server
