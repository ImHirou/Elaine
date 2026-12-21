// SPDX-License-Identifier: GPL-3.0-or-later
// What an enchanting table offers and gives: EnchantmentMenu's numbers, as pure functions of the item that lies in
// it, its player's seed and the bookshelves around it - so that a unit test can hold them to what a vanilla server
// was seen to offer. The block, its menu's button and what enchanting does to the player are server/blocks/enchanting.cpp.
//
// The rules are vanilla's (26.3): EnchantmentMenu (slotsChanged, getEnchantmentList, clickMenuButton),
// EnchantmentHelper.getEnchantmentCost and selectEnchantment (server/items/loot.cpp), ItemStack.isEnchantable,
// EnchantingTableBlock.BOOKSHELF_OFFSETS and isValidBookShelf.
#pragma once

#include "base/types.hpp"
#include "item/stack.hpp"
#include "server/items/loot.hpp"

namespace server::enchanting {

// The menu's ten DataSlots, in the order the menu adds them: the three costs, the seed, the three enchantments shown
// (their registry ids, -1 for none) and their levels (-1 for none).
enum : u32 { kCost = 0, kSeed = 3, kClue = 4, kClueLevel = 7, kNumbers = 10 };

// Enchantable.value of the stack's ENCHANTABLE; 0: it has none.
u32 enchantable_value(const item::ItemStack& s);
// ItemStack.isEnchantable: it has an ENCHANTABLE and an ENCHANTMENTS that is empty.
bool is_enchantable(const item::ItemStack& s);

// EnchantmentMenu.slotsChanged: the costs and the clues of `item` for this seed and so many shelves, into
// numbers[kCost..] and numbers[kClue..] (numbers[kSeed] is not touched). An empty stack, or one that is not
// enchantable, is offered nothing.
void offers(const item::ItemStack& item, i32 seed, u32 shelves, i32* numbers);

// EnchantmentMenu.getEnchantmentList: what the option in `slot` gives the item for `cost` levels - the seed and the
// slot are the random source's - the first chosen first. How many of `out` (loot::kMostChosen).
u32 enchantments_for(const item::ItemStack& item, i32 seed, u32 slot, i32 cost, loot::Chosen* out);

// EnchantingTableBlock.BOOKSHELF_OFFSETS: the 32 places around a table a bookshelf may stand, in their order
// (BlockPos.betweenClosedStream(-2, 0, -2, 2, 1, 2): x fastest, then y, then z; |x| == 2 or |z| == 2).
inline constexpr u32 kShelfPlaces = 32;
struct Offset {
    i8 x, y, z;
};
const Offset* shelf_places();

}  // namespace server::enchanting
