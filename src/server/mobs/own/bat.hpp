// SPDX-License-Identifier: GPL-3.0-or-later
// What a bat keeps behind its mind (server/mobs/mob_bat.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct BatOwn {              // Bat
    proto::BlockPos target;  // targetPosition: where it flies to, where it has such a place
    bool has_target;
};
MOBS_OWN(Bat, BatOwn)

}  // namespace server
