// SPDX-License-Identifier: GPL-3.0-or-later
// What TransportItemsBetweenContainers (net.minecraft.world.entity.ai.behavior, 26.3) does with the stacks of a container and the
// one in its mob's hand, for whoever has such a behaviour (a copper golem: mob_copper_golem.cpp). `at(i)` is the container's slot
// i.
#pragma once

#include <algorithm>

#include "item/stack.hpp"

namespace server::transport {

inline constexpr u32 kCarries = 16;        // TRANSPORTED_ITEM_MAX_STACK_SIZE
inline constexpr u32 kContainerMost = 99;  // Container.MAX_STACK_SIZE

// matchesGettingItemsRequirement: "!container.isEmpty()"
template <class Slot>
bool has_any(u32 slots, Slot&& at) {
    for (u32 i = 0; i < slots; ++i)
        if (!at(i).empty()) return true;
    return false;
}

// matchesLeavingItemsRequirement: "container.isEmpty() || hasItemMatchingHandItem(body, container)" - the same item, whatever
// else is on it, and whether there is any room or not.
template <class Slot>
bool takes(u32 slots, Slot&& at, const item::ItemStack& held) {
    bool empty = true;
    for (u32 i = 0; i < slots; ++i) {
        if (at(i).empty()) continue;
        if (at(i).item() == held.item()) return true;
        empty = false;
    }
    return empty;
}

// pickupItemFromContainer: of the first stack there is, sixteen at the most.
template <class Slot>
item::ItemStack pick_up(u32 slots, Slot&& at) {
    for (u32 i = 0; i < slots; ++i)
        if (item::ItemStack& in = at(i); !in.empty()) return in.split(std::min(in.count(), kCarries));
    return {};
}

// addItemsToContainer: slot by slot, onto what is the same to the last component, and all that is left of it into the first slot
// that is empty (setItem: "itemStack.limitSize(getMaxStackSize(itemStack))"). What it has no room for is handed back.
template <class Slot>
item::ItemStack put_down(u32 slots, Slot&& at, item::ItemStack held) {
    for (u32 i = 0; i < slots && !held.empty(); ++i) {
        item::ItemStack& in = at(i);
        if (in.empty()) {
            in = held.with_count(std::min({held.count(), held.max_stack(), kContainerMost}));
            return {};
        }
        if (!item::same_item_same_components(in, held) || in.count() >= in.max_stack()) continue;
        const u32 added = std::min(in.max_stack() - in.count(), held.count());
        in.grow(added);
        held.shrink(added);
    }
    return held.empty() ? item::ItemStack{} : held;
}

}  // namespace server::transport
