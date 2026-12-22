// SPDX-License-Identifier: GPL-3.0-or-later
// The end's own: its dragon (server/end/dragon.cpp), the crystals (server/end/crystals.cpp) and the fight that holds them
// together (server/end/fight.cpp: EnderDragonFight). What they ask of each other is declared in Game's block "the end"
// (server/game.hpp), and nothing else of one is another's to read: docs/conventions/end.md.
#pragma once

#include "base/types.hpp"

namespace server {

// EnderDragonPhase, by its id - which is what a client is told (EnderDragon.DATA_PHASE) and what a tag says (`DragonPhase`).
namespace dragon_phase {
inline constexpr u8 kHoldingPattern = 0, kStrafePlayer = 1, kLandingApproach = 2, kLanding = 3, kTakeoff = 4, kSittingFlaming = 5,
                    kSittingScanning = 6, kSittingAttacking = 7, kChargingPlayer = 8, kDying = 9, kHovering = 10, kCount = 11;
}  // namespace dragon_phase

// EnderDragon.subEntities, in its order. A client numbers them itself: the part k is the dragon's network id and k + 1
// (EnderDragon.recreateFromPacket), so those eight are nobody else's while there is a dragon.
namespace dragon_part {
inline constexpr u8 kHead = 0, kNeck = 1, kBody = 2, kTail1 = 3, kTail2 = 4, kTail3 = 5, kWing1 = 6, kWing2 = 7, kCount = 8;
}  // namespace dragon_part

}  // namespace server
