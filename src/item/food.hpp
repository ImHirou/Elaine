// SPDX-License-Identifier: GPL-3.0-or-later
// What eating asks of a stack: its `consumable` component and the components that come into its
// use - `food`, `use_remainder`, `use_cooldown` - as tables of the items' own components
// (tools/mcgen/gen_food.py).
//
// As with a tool (item/tool.hpp): a patch may take a component away (`!food`), and one that sets
// another is no stack here (item/components.cpp refuses it) - so there is nothing to read of a
// patch but whether it removed the component.
#pragma once

#include "base/types.hpp"
#include "item/stack.hpp"

namespace item {

// Consumable, FoodProperties, UseRemainder and UseCooldown of a stack, as it is used.
struct Edible {
    u32 ticks = 0;         // Consumable.consumeTicks; 0: the stack is not consumed (and nothing else here means anything)
    u32 sound = 0;         // Consumable.sound
    bool drink = false;    // Consumable.animation == DRINK
    bool food = false;     // it has a food component
    bool always = false;   // FoodProperties.canAlwaysEat
    u32 nutrition = 0;     // FoodProperties.nutrition
    float saturation = 0;  // FoodProperties.saturation
    u32 remainder = 0;     // UseRemainder.convertInto, an item; kNoRemainder: none
    u32 cooldown = 0;      // UseCooldown.ticks; 0: none
    float teleport = 0;    // TeleportRandomlyConsumeEffect.diameter; 0: it does not
    bool consumed() const { return ticks != 0; }
};
inline constexpr u32 kNoRemainder = ~0u;

Edible edible_of(const ItemStack& stack);

// BlockState.is(BlockTags.ENTITIES_CAN_TELEPORT_TO), of a block: what a random teleport lands on.
bool teleports_onto(u32 block);

// ItemStack.is(ItemTags.CANDLES), of an item: what CakeBlock.useItemOn puts on a whole cake.
bool is_candle(u32 item);

}  // namespace item
