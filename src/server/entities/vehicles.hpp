// SPDX-License-Identifier: GPL-3.0-or-later
// What boats and carts have in common beside their rows: the stacks one holds behind a screen (ContainerEntity: a chest boat, a
// cart with a chest or a hopper). server/entities/vehicles.cpp; docs/conventions/riding.md.
#pragma once

#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"

namespace server {

// ContainerEntity: itemStacks, lootTable, lootTableSeed. Of whoever has one, by entity slot (Game::holds_); a horse's inventory
// is one too (AbstractHorse.inventory: its chest's fifteen).
struct Hold {
    static constexpr u32 kMost = 27;
    item::ItemStack items[kMost];
    u8 size = 0;     // how many of them it has: 27, a hopper's 5, a mule's 15
    u8 open = 0;     // who has its screen open (startOpen, stopOpen)
    u32 keep = ~0u;  // LootTable and LootTableSeed, as a tag: an entry of Game::opaque_ - until it is first looked into
};

// ...as a tag has it: `Items`, `LootTable`, `LootTableSeed` (readChestVehicleSaveData).
struct HoldTag {
    std::vector<std::pair<u8, item::ItemStack>> items;
    std::vector<u8> loot;  // type and payload; empty: none
};

}  // namespace server
