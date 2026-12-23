// SPDX-License-Identifier: GPL-3.0-or-later
// What a tadpole keeps behind its mind (server/mobs/mob_tadpole.cpp). Its age is the entity's: entity::Cold::figure.
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct TadpoleOwn {
    i32 age_lock_timer;  // ageLockParticleTimer: the ticks for which it is seen that a golden dandelion was used on it
};
MOBS_OWN(Tadpole, TadpoleOwn)

}  // namespace server
