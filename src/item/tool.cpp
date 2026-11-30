// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/tool.hpp"

#include <iterator>

#include "proto/gen/current.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MINING_HPP

namespace item {

namespace mining = proto::gen::mining;
namespace component = proto::gen::component;

namespace {

ALWAYS_INLINE bool in_set(u32 set, u32 block) { return (mining::kBlockSets[set][block >> 6] >> (block & 63)) & 1; }

// ItemStack.get(DataComponents.TOOL): kTools[0] is "none".
const mining::Tool& tool_of(const ItemStack& stack) {
    if (stack.empty()) return mining::kTools[0];
    const u32 tool = mining::kToolOf[stack.item()];
    if (UNLIKELY(tool && stack.has_patch()) && patches().find(stack.patch(), component::kTool).state == Patches::State::kRemoved)
        return mining::kTools[0];
    return mining::kTools[tool];
}

}  // namespace

float destroy_time(u32 block) {
    DCHECK(block < mining::kBlocks);
    return mining::kDestroyTime[block];
}

bool requires_tool(u32 block) {
    DCHECK(block < mining::kBlocks);
    return (mining::kRequiresTool[block >> 6] >> (block & 63)) & 1;
}

u32 mining_hook(u32 block) {
    DCHECK(block < mining::kBlocks);
    return mining::kHook[block];
}

bool has_tool(const ItemStack& stack) { return &tool_of(stack) != &mining::kTools[0]; }

// Tool.getMiningSpeed
float mining_speed(const ItemStack& stack, u32 block) {
    const mining::Tool& tool = tool_of(stack);
    for (u32 i = 0; i < tool.rules; ++i) {
        const mining::Rule& rule = mining::kRules[tool.first_rule + i];
        if (rule.speed != 0.0f && in_set(rule.set, block)) return rule.speed;
    }
    return tool.default_speed;
}

// Tool.isCorrectForDrops
bool correct_for_drops(const ItemStack& stack, u32 block) {
    const mining::Tool& tool = tool_of(stack);
    for (u32 i = 0; i < tool.rules; ++i) {
        const mining::Rule& rule = mining::kRules[tool.first_rule + i];
        if (rule.correct >= 0 && in_set(rule.set, block)) return rule.correct != 0;
    }
    return false;
}

bool can_destroy_block(const ItemStack& stack, bool instabuild) {
    if (stack.empty()) return true;
    for (const u16 never : mining::kNeverDestroys)
        if (stack.item() == never) return false;
    return tool_of(stack).destroys_in_creative || !instabuild;
}

u32 mining_wear(const ItemStack& stack, u32 block) {
    const mining::Tool& tool = tool_of(stack);
    if (&tool == &mining::kTools[0]) return 0;
    if (tool.wears_on_any ? in_set(mining::kFireSet, block) : destroy_time(block) == 0.0f) return 0;
    return tool.damage_per_block;
}

}  // namespace item
