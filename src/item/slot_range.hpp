// SPDX-License-Identifier: GPL-3.0-or-later
// The names a command has for slots: SlotRanges (26.3) - "weapon.mainhand", "container.5", "armor.*" - and the numbers they
// stand for. Whose slot a number is, and whether there is one, is asked of whoever has it (Game::Slots, server/items/slots.cpp).
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"

namespace item {

namespace slot_number {                    // the numbers of Entity.getSlot, and of the names below
inline constexpr i32 kEnderChest = 200;    // "enderchest.": Player.ENDER_SLOT_OFFSET
inline constexpr i32 kMobInventory = 300;  // "mob.inventory.": SlotRanges.MOB_INVENTORY_SLOT_OFFSET
inline constexpr i32 kChest = 499;         // "horse.chest": AbstractChestedHorse's; "player.cursor": Player's
inline constexpr i32 kMount = 500;         // "horse.": AbstractHorse.INVENTORY_SLOT_OFFSET
inline constexpr i32 kCrafting = 500;      // "player.crafting."
inline constexpr i32 kCraftingSlots = 4;
}  // namespace slot_number

// EquipmentSlot.getIndex(base), as LivingEntity.getEquipmentSlot(int) has it: the number of an equipment slot, and the slot of a
// number (kNoEquipSlot: it is none's).
i32 number_of_equipment(u32 slot);
u32 equipment_of_number(i32 number);

struct SlotRange {
    std::string name;
    std::vector<i32> slots;
};
std::span<const SlotRange> slot_ranges();            // SlotRanges.SLOTS, in its order
const SlotRange* slot_range(std::string_view name);  // nameToIds; null: there is none of that name

}  // namespace item
