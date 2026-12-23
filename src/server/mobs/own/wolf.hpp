// SPDX-License-Identifier: GPL-3.0-or-later
// What a wolf keeps behind its mind (docs/conventions/mob-ai.md, "A class's hooks"; server/mobs/mob_wolf.cpp). Whose it is, that
// it sits, its collar and that it begs are shown, and the entity's (entity::Cold).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct WolfOwn {  // Wolf
    NeutralOwn anger;
    i64 shown_end;  // ...its anger_end as DATA_ANGER_END_TIME has it: whoever sees it is told where that is another
    float shake;    // shakeAnim: how far it is through shaking itself, up to two
    bool wet;       // isWet: it was in water or in the rain, and has not shaken it off
    bool shaking;   // isShaking
};
MOBS_OWN(Wolf, WolfOwn)

// Crackiness.byDamage(damage, maxDamage), of WOLF_ARMOR: 0 .. 3, whole to nearly through.
constexpr u32 wolf_armor_cracks(i32 damage, i32 most) {
    const float left = static_cast<float>(java_sub(most, damage)) / static_cast<float>(most);
    return left < mobs::wolf::kCracksHigh ? 3 : left < mobs::wolf::kCracksMedium ? 2 : left < mobs::wolf::kCracksLow ? 1 : 0;
}

}  // namespace server
