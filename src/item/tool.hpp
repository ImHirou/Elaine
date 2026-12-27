// SPDX-License-Identifier: GPL-3.0-or-later
// What mining asks of a block and of the stack in the miner's hand: a block's destroy time and
// whether it drops only to the right tool, and the stack's TOOL component - the rules of
// net.minecraft.world.item.component.Tool, as tables of the items' own components.
//
// An item's own tool is a row of them. One that a patch sets is made flat - a speed and a yes or no for every block there is -
// the first time somebody asks it, and kept beside the few that were asked last (tool.cpp).
#pragma once

#include <string>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_TAG_SETS_HPP

namespace item {

// BlockBehaviour.Properties.destroyTime of a block: -1 for what nobody breaks, 0 for what breaks at once.
float destroy_time(u32 block);
// BlockStateBase.requiresCorrectToolForDrops
bool requires_tool(u32 block);
// What a player's breaking the block runs of its class (gen_mining.MINING_HOOKS).
namespace mining_hook {
inline constexpr u32 kNone = 0;
inline constexpr u32 kIce = 1;         // IceBlock.playerDestroy: water where it was
inline constexpr u32 kInfested = 2;    // InfestedBlock.spawnAfterBreak: a silverfish
inline constexpr u32 kExperience = 3;  // DropExperienceBlock.spawnAfterBreak and its like: experience (gen_experience.XP_BLOCKS)
inline constexpr u32 kTurtleEgg = 4;   // TurtleEggBlock.playerDestroy: one egg fewer where the eggs were
}  // namespace mining_hook
u32 mining_hook_of(u32 block);
// IceBlock.playerDestroy: the block under ice that makes water of it - #ice_melts_when_destroyed_above,
// or what BlockState.liquid() says yes for.
bool ice_melts_over(u32 block);
// EnchantmentHelper.hasTag: whether one of the enchantments the stack has is of that tag.
bool has_enchantment_of(const ItemStack& stack, proto::gen::tag::Enchantment set);
// ...PREVENTS_ICE_MELTING, PREVENTS_INFESTED_SPAWNS
bool prevents_ice_melting(const ItemStack& tool);
bool prevents_infested_spawns(const ItemStack& tool);
// BeehiveBlock.playerDestroy: "EnchantmentHelper.hasTag(tool, PREVENTS_BEE_SPAWNS_WHEN_MINING)" - silk touch keeps the bees in.
bool prevents_bee_spawns(const ItemStack& tool);

// Whether the stack has a TOOL component at all.
bool has_tool(const ItemStack& stack);
// Item.getDestroySpeed: the speed of the first rule that has one and names the block, the tool's
// default otherwise - 1 for what is no tool.
float mining_speed(const ItemStack& stack, u32 block);
// Item.isCorrectToolForDrops: what the first rule that says so and names the block says.
bool correct_for_drops(const ItemStack& stack, u32 block);
// What it costs to answer those two and mining_wear of a stack whose patch has a TOOL that has not been gone through yet, in
// bytes copied (Game::admit_copy); 0: nothing, as of every tool of an item's own. A client has as many tools as it likes, of 64
// KB each, and asks for another with every packet.
u64 patched_tool_to_make(const ItemStack& stack);
inline u64 tool_to_make(const ItemStack& stack) { return LIKELY(!stack.has_patch()) ? 0 : patched_tool_to_make(stack); }
// Item.canDestroyBlock: a tool that is a weapon breaks no block in the hand of one who breaks
// them at once (`instabuild`) - and DebugStickItem breaks none in anybody's.
bool can_destroy_block(const ItemStack& stack, bool instabuild);
// Item.mineBlock and ShearsItem.mineBlock: what breaking this block wears off the stack
// (hurtAndBreak's amount); 0: nothing.
i32 mining_wear(const ItemStack& stack, u32 block);

// ItemStack.get(BLOCK_TRANSFORMER), as world::block_transform takes it - one more than its number in minecraft:block_transformer
// -; 0: it has none. (Of one that a pack adds there are no rows: it transforms nothing.)
u32 transformer_of(const ItemStack& stack);

// ItemStack.getMaxDamage / getDamageValue / isBroken.
i32 max_damage(const ItemStack& stack);
i32 damage_value(const ItemStack& stack);
bool broken(const ItemStack& stack);
// ItemStack.nextDamageWillBreak: "isDamageableItem() && getDamageValue() >= getMaxDamage() - 1" - one more use is its end.
bool next_damage_breaks(const ItemStack& stack);

// EnchantmentHelper.forEachModifier(stack, slot, consumer): the attribute modifiers the stack's
// enchantments give whoever has it in EquipmentSlot `slot` - f(attribute, id, amount, operation),
// the id as Identifier.toString writes it.
struct Given {
    u32 attribute;
    std::string id;
    double amount;
    u32 operation;
};
void enchantment_modifiers(const ItemStack& stack, u32 slot, std::vector<Given>& out);

// EnchantmentHelper.processDurabilityChange: what `amount` points of wear come to for the stack's
// enchantments (unbreaking lets some off, each at a chance). `next_float`: RandomSource.nextFloat.
i32 wear_after_enchantments(const ItemStack& stack, i32 amount, float (*next_float)(void* user), void* user);

// EnchantmentHelper.processBlockExperience: what `amount` points of a block's experience come to
// for the enchantments of the stack that broke it (silk touch: none).
i32 block_experience(const ItemStack& tool, i32 amount);
// How many of the stack's enchantments mend it with experience (an effect REPAIR_WITH_XP) and are
// for EquipmentSlot `slot` (Enchantment.matchingSlot): what EnchantmentHelper.getRandomItemWith counts.
u32 repairs_with_xp(const ItemStack& stack, u32 slot);
// EnchantmentHelper.modifyDurabilityToRepairFromXp: the durability `amount` points give the stack back.
i32 durability_from_xp(const ItemStack& stack, i32 amount);

}  // namespace item
