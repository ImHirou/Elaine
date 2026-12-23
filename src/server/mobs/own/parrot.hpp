// SPDX-License-Identifier: GPL-3.0-or-later
// What a parrot keeps behind its mind (server/mobs/mob_parrot.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct ParrotOwn {
    // It has sat down on a shoulder in this tick ("discard()"): it is gone when its tick is over, and nothing hurts it until
    // then.
    bool landed;
};
MOBS_OWN(Parrot, ParrotOwn)

}  // namespace server
