// SPDX-License-Identifier: GPL-3.0-or-later
// What mining asks of a block and of the stack in the miner's hand: a block's destroy time and
// whether it drops only to the right tool, and the stack's TOOL component - the rules of
// net.minecraft.world.item.component.Tool, as tables of the items' own components.
//
// A stack's tool is its item's: a patch may take the component away (`!tool`), and one that sets
// another is no stack here (item/components.cpp refuses it) - so there is nothing to read of a
// patch but whether it removed the component.
#pragma once

#include "base/types.hpp"
#include "item/stack.hpp"

namespace item {

// BlockBehaviour.Properties.destroyTime of a block: -1 for what nobody breaks, 0 for what breaks at once.
float destroy_time(u32 block);
// BlockStateBase.requiresCorrectToolForDrops
bool requires_tool(u32 block);
// What a player's breaking the block runs of its class: proto::gen::mining::hook::*.
u32 mining_hook(u32 block);

// Whether the stack has a TOOL component at all.
bool has_tool(const ItemStack& stack);
// Item.getDestroySpeed: the speed of the first rule that has one and names the block, the tool's
// default otherwise - 1 for what is no tool.
float mining_speed(const ItemStack& stack, u32 block);
// Item.isCorrectToolForDrops: what the first rule that says so and names the block says.
bool correct_for_drops(const ItemStack& stack, u32 block);
// Item.canDestroyBlock: a tool that is a weapon breaks no block in the hand of one who breaks
// them at once (`instabuild`) - and DebugStickItem breaks none in anybody's.
bool can_destroy_block(const ItemStack& stack, bool instabuild);
// Item.mineBlock and ShearsItem.mineBlock: what breaking this block wears off the stack
// (hurtAndBreak's amount); 0: nothing.
u32 mining_wear(const ItemStack& stack, u32 block);

}  // namespace item
