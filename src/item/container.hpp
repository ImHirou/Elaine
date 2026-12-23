// SPDX-License-Identifier: GPL-3.0-or-later
// SimpleContainer (26.3): the few stacks somebody carries that no menu shows - what an InventoryCarrier has picked up. Plain
// arrays of stacks; what vanilla's class does with them.
#pragma once

#include <algorithm>
#include <span>
#include <utility>

#include "item/stack.hpp"

namespace item {

// addItem: onto what is the same already, in the order of the slots, then into the first that is empty. What it had no room for.
// (An empty slot takes all there is, and keeps a stack of it: "setItem(slot, sourceStack.copyAndClear())", which ends in
// "itemStack.limitSize(getMaxStackSize(itemStack))" - what a tag says is more than a stack is gone.)
inline ItemStack add_to(std::span<ItemStack> slots, ItemStack stack) {
    for (ItemStack& s : slots) {
        if (stack.empty()) return {};
        if (s.empty() || !same_item_same_components(s, stack)) continue;
        const u32 n = std::min(stack.count(), s.max_stack() - std::min(s.count(), s.max_stack()));
        s.grow(n);
        stack.shrink(n);
    }
    if (stack.empty()) return {};
    for (ItemStack& s : slots)
        if (s.empty()) return s = stack.with_count(std::min(stack.count(), stack.max_stack())), ItemStack();
    return stack;
}

// canAddItem: there is room for one of it at least.
inline bool can_add_to(std::span<const ItemStack> slots, const ItemStack& stack) {
    return std::ranges::any_of(slots, [&](const ItemStack& s) {
        return s.empty() || (same_item_same_components(s, stack) && s.count() < s.max_stack());
    });
}

// Container.countItem: how many of an item there are in all of them.
inline i32 count_of(std::span<const ItemStack> slots, u32 item) {
    i32 n = 0;
    for (const ItemStack& s : slots)
        if (!s.empty() && s.item() == item) n += static_cast<i32>(s.count());
    return n;
}
// removeItemType: so many of an item, from the last slot back to the first. How many there were to take.
inline u32 remove_type(std::span<ItemStack> slots, u32 item, u32 count) {
    u32 removed = 0;
    for (usize i = slots.size(); i-- > 0 && removed < count;) {
        ItemStack& s = slots[i];
        if (s.empty() || s.item() != item) continue;
        const u32 n = std::min(count - removed, s.count());
        s.shrink(n);
        removed += n;
    }
    return removed;
}
// Container.hasAnyOf(items)
inline bool has_any_of(std::span<const ItemStack> slots, std::span<const unsigned short> items) {
    return std::ranges::any_of(
        slots, [&](const ItemStack& s) { return !s.empty() && std::ranges::find(items, s.item()) != items.end(); });
}

}  // namespace item
