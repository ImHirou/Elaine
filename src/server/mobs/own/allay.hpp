// SPDX-License-Identifier: GPL-3.0-or-later
// What an allay keeps behind its mind (server/mobs/mob_allay.cpp).
#pragma once

#include "item/stack.hpp"
#include "server/game_events.hpp"

namespace server {

struct AllayOwn {                // Allay
    MobEar ear;                  // vibrationData
    item::ItemStack carried;     // inventory: "new SimpleContainer(1)" (given back as it goes: ClassHooks::removed)
    i64 duplication_cooldown;    // duplicationCooldown (any int: a tag says it)
    proto::BlockPos jukebox_at;  // jukeboxPos, where it has one
    bool has_jukebox;
};
MOBS_OWN(Allay, AllayOwn)

}  // namespace server
