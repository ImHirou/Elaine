// SPDX-License-Identifier: GPL-3.0-or-later
// A block's loot table, run: what it drops for the tool that broke it (server/loot.cpp). A function
// of what it is given - the state, the tool, the draws - so that it can be asked without a game.
#pragma once

#include "base/types.hpp"
#include "item/stack.hpp"
#include "world/block.hpp"

namespace server::loot {

// LootContext, of what the tables of blocks read: LootContextParams.BLOCK_STATE, TOOL, whether
// there is a THIS_ENTITY, the level at ORIGIN, and the level's random source.
struct Context {
    world::BlockState state;
    const item::ItemStack* tool;  // ItemStack.EMPTY where nobody held one
    bool entity;                  // somebody broke the block: a player, what set an explosion off
    void* user;
    world::BlockState (*block_above)(void* user, i32 dy);  // the block `dy` above the one that drops (LocationCheck)
    float (*next_float)(void* user);                       // RandomSource.nextFloat
    u32 (*next_int)(void* user, u32 bound);                // RandomSource.nextInt(bound)
};

// What one pool made: so many of an item - not yet split into stacks, and nothing where the count
// is below one.
struct Drop {
    u32 item;
    i32 count;
    bool named;  // CopyComponentsFunction: the block entity's CUSTOM_NAME goes onto it
};

inline constexpr u32 kMaxDrops = 4;  // a pool makes one at most, and no table of a block has more pools

// LootTable.getRandomItemsRaw of the block's table: how many of `out` were made.
u32 block_loot(const Context& ctx, Drop out[kMaxDrops]);

}  // namespace server::loot
