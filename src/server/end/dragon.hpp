// SPDX-License-Identifier: GPL-3.0-or-later
// What the game keeps of a dragon beside its row (EnderDragon, EnderDragonPhaseManager and the phases of 26.3): the list of
// them is Game::dragons_, the place in it a dragon's own in the entity table's column `fuse`. All of it is
// server/end/dragon*.cpp's.
#pragma once

#include <vector>

#include "ai/dragon_nodes.hpp"
#include "ai/mind.hpp"
#include "entity/store.hpp"
#include "phys/dragon.hpp"
#include "server/end/end.hpp"
#include "server/mail.hpp"

namespace server {

struct Dragon {
    u32 slot = entity::kNone;
    phys::DragonBody body;
    u8 phase = dragon_phase::kHovering;  // EnderDragonPhaseManager.currentPhase (whoever sees it is told: Cold::state)
    i32 death_time = 0;                  // dragonDeathTime
    float sitting_damage = 0;            // sittingDamageReceived
    float flap = 0, flap_was = 0;        // flapTime, oFlapTime: how far its wings are, which is heard here and seen by its client
    entity::Handle crystal = 0;          // nearestCrystal
    // It has no mind (none of Mob.serverAiStep is ever run of it): of one there is what Mob counts all the same - when it is
    // next heard (ambientSoundTime) - and what BodyRotationControl keeps, which turns its head (Mob.tickHeadTurn).
    ai::Mind mob;

    // A phase's own fields. There is one of each for as long as the dragon lives (EnderDragonPhaseManager.phases), and
    // begin() clears nearly all of it: what it leaves is below.
    struct Phase {
        bool has_target = false;
        double target[3] = {0, 0, 0};  // targetLocation
        bool has_path = false;
        std::vector<proto::BlockPos> path;  // currentPath: its nodes, and which is next (Path.nextNodeIndex)
        u32 next = 0;
        i32 time = 0;  // timeSinceCharge, fireballCharge, scanningTime, attackingTicks, flameTicks, DragonDeathPhase.time
        bool path_done() const { return next >= path.size(); }  // Path.isDone
    };
    Phase phases[dragon_phase::kCount];
    bool holding_clockwise = false, strafing_clockwise = false;  // DragonHoldingPatternPhase.clockwise, holdingPatternClockwise
    bool takes_off = false;                                      // DragonTakeoffPhase.firstTick
    i32 flame_count = 0;                                         // DragonSittingFlamingPhase.flameCount...
    entity::Handle flame = 0;                                    // ...and flame: the cloud of its breath
    // DragonStrafePlayerPhase.attackTarget - vanilla's is the object, which stays where it was when it is gone: so where it
    // was last is kept, its height and its eyes.
    bool has_attack_target = false;
    entity::Handle attack_target = 0;
    double attack_at[3] = {0, 0, 0};
    float attack_height = 0, attack_eyes = 0;

    // Mob.sensing, which only Mob.serverAiStep clears (Sensing.tick) - and a dragon's aiStep is its own, and never comes to it:
    // whom it looked for once (TargetingConditions.test) it sees, or does not see, for as long as both are here.
    struct Sensed {
        ConnId who;
        bool seen;
    };
    std::vector<Sensed> sensed;

    // EnderDragon.nodes: made when it first asks for the nearest, by how high the ground is then.
    bool has_nodes = false;
    ai::DragonNodes nodes;

    Phase& now() { return phases[phase]; }
    // DragonPhaseInstance.isSitting: AbstractDragonSittingPhase's three, and DragonHoverPhase.
    bool sits() const {
        using namespace dragon_phase;
        return phase == kSittingFlaming || phase == kSittingScanning || phase == kSittingAttacking || phase == kHovering;
    }
};

}  // namespace server
