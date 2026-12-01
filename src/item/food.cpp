// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/food.hpp"

#include "item/codec.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_FOOD_HPP
#include PROTO_GEN_ITEMS_HPP

namespace item {

namespace gf = proto::gen::food;
namespace component = proto::gen::component;

Edible edible_of(const ItemStack& stack) {
    Edible out;
    if (stack.empty()) return out;
    const gf::Edible& row = gf::kEdibles[gf::kEdibleOf[stack.item()]];
    if (LIKELY(row.ticks == 0)) return out;
    bool food = (row.flags & gf::kFood) != 0, remainder = row.remainder != gf::kNoItem, cooldown = row.cooldown != 0;
    if (UNLIKELY(stack.has_patch())) {
        const auto removed = [&](u32 type) { return patches().find(stack.patch(), type).state == Patches::State::kRemoved; };
        if (removed(component::kConsumable)) return out;
        food = food && !removed(component::kFood);
        remainder = remainder && !removed(component::kUseRemainder);
        cooldown = cooldown && !removed(component::kUseCooldown);
    }
    out.ticks = row.ticks;
    out.sound = row.sound;
    out.drink = (row.flags & gf::kDrink) != 0;
    out.food = food;
    out.always = food && (row.flags & gf::kAlwaysEat) != 0;
    out.nutrition = food ? row.nutrition : 0;
    out.saturation = food ? row.saturation : 0.0f;
    out.remainder = remainder ? row.remainder : kNoRemainder;
    out.cooldown = cooldown ? row.cooldown : 0;
    out.teleport = (row.flags & gf::kTeleports) ? row.teleport_diameter : 0.0f;
    return out;
}

bool teleports_onto(u32 block) {
    DCHECK(block < gf::kBlockWords * 64);
    return (gf::kTeleportsOnto[block >> 6] >> (block & 63)) & 1;
}

bool is_candle(u32 item) {
    for (const u16 candle : gf::kCandles)
        if (candle == item) return true;
    return false;
}

}  // namespace item
