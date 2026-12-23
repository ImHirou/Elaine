// SPDX-License-Identifier: GPL-3.0-or-later
// What of an allay needs no game (tests/unit/mobs/allay_test.cpp): what is the same to it, and its numbers. The allay is
// server/mobs/mob_allay.cpp.
#pragma once

#include <algorithm>

#include "item/codec.hpp"
#include "item/stack.hpp"

namespace server::allay {

inline constexpr i32 kDuplicationCooldown = 6000;  // Allay.DUPLICATION_COOLDOWN_TICKS
inline constexpr i32 kNoteBlockDistance = 1024;    // Allay.MAX_NOTEBLOCK_DISTANCE
inline constexpr i32 kNoteBlockTicks = 600;        // AllayAi.TIME_TO_FORGET_NOTEBLOCK
inline constexpr double kLikedPlayerDistance = 64.0;
// Allay.THROW_SOUND_PITCHES
inline constexpr float kThrowPitches[] = {0.5625f, 0.625f, 0.75f, 0.9375f, 1.0f, 1.0f, 1.125f, 1.25f,
                                          1.5f,    1.875f, 2.0f,  2.25f,   2.5f, 3.0f, 3.75f,  4.0f};

// Allay.allayConsidersItemEqual: "ItemStack.isSameItem(item1, item2) && !hasNonMatchingPotion(item1, item2)" - the same item, and
// of a potion the same potion: whatever else is on the one or the other, a name, an enchantment, how worn it is.
inline bool considers_equal(const item::ItemStack& one, const item::ItemStack& other) {
    if (one.item() != other.item()) return false;
    const auto a = item::effective(one, item::component::kPotionContents),
               b = item::effective(other, item::component::kPotionContents);
    const bool has = a.state == item::Patches::State::kSet, its = b.state == item::Patches::State::kSet;
    return has == its && (!has || std::ranges::equal(a.value, b.value));  // (a component has one form: item/codec.hpp)
}

}  // namespace server::allay
