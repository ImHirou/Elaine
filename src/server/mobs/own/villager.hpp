// SPDX-License-Identifier: GPL-3.0-or-later
// What the class Villager keeps behind its mind. Its data - which kind it is, its trade, its level - is the entity's
// (entity::Cold: a client is shown it), what it sells and carries a merchant's (Game::merchants_), what it remembers its Brain's.
// Read and written through server/mobs/villager.hpp; included by own_states.hpp alone.
#pragma once

#include "server/mobs/goals.hpp"
#include "server/mobs/gossips.hpp"

namespace server {

struct VillagerOwn {  // Villager
    // gossips. (A vector: nought in all its bytes, as a mind's state begins, it is empty. It ends with the mind: end_own.)
    Gossips gossips;
    i64 last_gossip;        // lastGossipTime: the game time it last talked of others at (not saved)
    i64 last_gossip_decay;  // lastGossipDecayTime; nought: its first tick has still to come
    i64 last_restock;       // lastRestockGameTime
    i64 last_restock_day;   // lastRestockCheckDay: on which of the overworld's days it last asked itself (not saved)
    Uuid last_traded;       // lastTradedPlayer, if has_last_traded: whom its next step thinks the better of (not saved)
    i32 xp;                 // villagerXp
    i32 food_level;         // foodLevel
    i32 restocks_today;     // numberOfRestocksToday
    bool has_last_traded;
};
MOBS_OWN(Villager, VillagerOwn)

}  // namespace server
