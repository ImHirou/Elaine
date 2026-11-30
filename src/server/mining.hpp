// SPDX-License-Identifier: GPL-3.0-or-later
// How fast a block gives way to a player: Player.getDestroySpeed and BlockBehaviour.getDestroyProgress
// as functions of what they read. A client computes the same two by itself, tick by tick, and says
// when it thinks the block is gone - so vanilla's expressions stay as they are written, in float.
#pragma once

#include "base/types.hpp"

namespace server::mining {

// What Player.getDestroySpeed reads besides the stack's own speed.
struct Miner {
    double mining_efficiency = 0.0;       // Attributes.MINING_EFFICIENCY
    double block_break_speed = 1.0;       // Attributes.BLOCK_BREAK_SPEED
    double submerged_mining_speed = 0.2;  // Attributes.SUBMERGED_MINING_SPEED - read only when `eyes_in_water`
    bool eyes_in_water = false;           // isEyeInFluid(FluidTags.WATER)
    bool on_ground = true;                // onGround()
};

// Player.getDestroySpeed(state). `speed`: ItemStack.getDestroySpeed(state) of what is in the hand.
// (MobEffectUtil.hasDigSpeed and MINING_FATIGUE stand between the first and the second step:
// there are no effects here.)
inline float destroy_speed(float speed, const Miner& m) {
    if (speed > 1.0f) speed += static_cast<float>(m.mining_efficiency);
    speed *= static_cast<float>(m.block_break_speed);
    if (m.eyes_in_water) speed *= static_cast<float>(m.submerged_mining_speed);
    if (!m.on_ground) speed /= 5.0f;
    return speed;
}

// BlockBehaviour.getDestroyProgress: the share of the block one tick takes. `destroy_time`:
// BlockState.getDestroySpeed; `speed`: Player.getDestroySpeed; `correct`: Player.hasCorrectToolForDrops.
inline float destroy_progress(float destroy_time, float speed, bool correct) {
    if (destroy_time == -1.0f) return 0.0f;
    const i32 modifier = correct ? 30 : 100;
    return speed / destroy_time / static_cast<float>(modifier);
}

}  // namespace server::mining
