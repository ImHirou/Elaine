// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/tool.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "item/codec.hpp"
#include "proto/entity_codec.hpp"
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

static_assert(mining_hook::kNone == mining::hook::kNone && mining_hook::kIce == mining::hook::kIce &&
              mining_hook::kInfested == mining::hook::kInfested && mining_hook::kExperience == mining::hook::kExperience &&
              mining_hook::kTurtleEgg == mining::hook::kTurtleEgg);

u32 mining_hook_of(u32 block) {
    DCHECK(block < mining::kBlocks);
    return mining::kHook[block];
}

bool ice_melts_over(u32 block) { return in_set(mining::kIceMeltsOverSet, block) || in_set(mining::kLiquidSet, block); }

bool prevents_ice_melting(const ItemStack& tool) {
    for (const u16 enchantment : mining::kPreventsIceMelting)
        if (tool.enchantment_level(enchantment)) return true;
    return false;
}

bool prevents_infested_spawns(const ItemStack& tool) {
    for (const u16 enchantment : mining::kPreventsInfestedSpawns)
        if (tool.enchantment_level(enchantment)) return true;
    return false;
}

bool prevents_bee_spawns(const ItemStack& tool) {
    for (const u16 enchantment : mining::kPreventsBeeSpawns)
        if (tool.enchantment_level(enchantment)) return true;
    return false;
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

namespace {

// LevelBasedValue.calculate
float level_value(const mining::LevelValue& v, i32 level) {
    const float lv = static_cast<float>(level - 1);
    switch (v.kind) {
        case mining::level_value::kLevelsSquared: return static_cast<float>(level * level) + v.a;
        case mining::level_value::kFraction: {
            const float denominator = v.c + v.d * lv;
            return denominator == 0.0f ? 0.0f : (v.a + v.b * lv) / denominator;
        }
        default: return v.a + v.b * lv;
    }
}

}  // namespace

namespace {

// getOrDefault(type, 0) of a component that is a number.
i32 number_of(const ItemStack& stack, u32 type) {
    if (stack.empty()) return 0;
    const Patches::Found f = effective(stack, type);
    u32 v = 0;
    if (f.state == Patches::State::kSet) proto::get_varint_slow(f.value.data(), f.value.data() + f.value.size(), v);
    return static_cast<i32>(v);
}

}  // namespace

i32 max_damage(const ItemStack& stack) { return number_of(stack, component::kMaxDamage); }
i32 damage_value(const ItemStack& stack) { return std::clamp(number_of(stack, component::kDamage), 0, max_damage(stack)); }
bool broken(const ItemStack& stack) { return stack.damageable() && damage_value(stack) >= max_damage(stack); }
bool next_damage_breaks(const ItemStack& stack) { return stack.damageable() && damage_value(stack) >= max_damage(stack) - 1; }

void enchantment_modifiers(const ItemStack& stack, u32 slot, std::vector<Given>& out) {
    if (LIKELY(!stack.enchanted())) return;
    for (u32 i = 0; i < mining::kGivesCount; ++i) {
        const mining::Gives& g = mining::kGives[i];
        if (!((g.slots >> slot) & 1)) continue;  // Enchantment.matchingSlot
        const u32 level = stack.enchantment_level(g.enchantment);
        if (!level) continue;
        std::string id(g.id);
        id += '/';
        id += mining::kSlotNames[slot];
        out.push_back(
            {g.attribute, std::move(id), static_cast<double>(level_value(g.amount, static_cast<i32>(level))), g.operation});
    }
}

namespace {

// EnchantmentValueEffect.process, of the kinds the tables hold (SetValue, AddValue, MultiplyValue).
float value_effect(const mining::Value& v, i32 level, float value) {
    const float by = level_value(v.value, level);
    switch (v.op) {
        case mining::value_effect::kSet: return by;
        case mining::value_effect::kAdd: return value + by;
        default: return value * by;
    }
}

}  // namespace

i32 block_experience(const ItemStack& tool, i32 amount) {
    if (LIKELY(!tool.enchanted())) return amount;
    float value = static_cast<float>(amount);
    for (const mining::Value& v : mining::kBlockExperience)
        if (const u32 level = tool.enchantment_level(v.enchantment)) value = value_effect(v, static_cast<i32>(level), value);
    return static_cast<i32>(value);  // MutableFloat.intValue
}

u32 repairs_with_xp(const ItemStack& stack, u32 slot) {
    if (LIKELY(!stack.enchanted())) return 0;
    u32 n = 0;
    for (const mining::Value& v : mining::kRepairWithXp) n += ((v.slots >> slot) & 1) && stack.enchantment_level(v.enchantment);
    return n;
}

i32 durability_from_xp(const ItemStack& stack, i32 amount) {
    float value = static_cast<float>(amount);
    if (stack.enchanted())
        for (const mining::Value& v : mining::kRepairWithXp)
            if (const u32 level = stack.enchantment_level(v.enchantment)) value = value_effect(v, static_cast<i32>(level), value);
    return std::max(0, static_cast<i32>(value));  // "Math.max(0, modifiedDurability.intValue())"
}

namespace {

// RemoveBinomial.process: how many of `n` points of wear are let off, each at the chance `p` - a draw a point; of more
// than a hundred and twenty-eight one draw of the normal distribution that many are near to ("miu = Math.floor(n * p), sigma =
// Math.sqrt(n * p * (1 - p)); drop = Math.clamp((int) Math.round(miu + random.nextGaussian() * sigma), 0, (int) n)"), unless
// nearly none or nearly all would be: an arrow's `damage` of a tag wears by five hundred million.
i32 let_off(float n, float p, float (*next_float)(void* user), void* user) {
    i32 drop = 0;
    if (n <= 128.0f || n * p < 20.0f || n * (1.0f - p) < 20.0f) {
        for (i32 y = 0; static_cast<float>(y) < n; ++y) drop += next_float(user) < p;
        return drop;
    }
    double x, y, square;  // MarsagliaPolarGaussian.nextGaussian (of floats here, where it draws doubles)
    do {
        x = 2.0 * static_cast<double>(next_float(user)) - 1.0;
        y = 2.0 * static_cast<double>(next_float(user)) - 1.0;
        square = x * x + y * y;
    } while (square >= 1.0 || square == 0.0);
    const double gaussian = x * std::sqrt(-2.0 * std::log(square) / square);
    const double mean = std::floor(static_cast<double>(n * p));
    const double spread = std::sqrt(static_cast<double>(n * p * (1.0f - p)));
    return std::clamp(proto::floor_int(mean + gaussian * spread + 0.5), 0, proto::java_int(static_cast<double>(n)));
}

}  // namespace

i32 wear_after_enchantments(const ItemStack& stack, i32 amount, float (*next_float)(void* user), void* user) {
    if (LIKELY(!stack.enchanted())) return amount;
    float change = static_cast<float>(amount);
    for (u32 i = 0; i < mining::kWearCount; ++i) {
        const mining::Wear& w = mining::kWear[i];
        const u32 level = stack.enchantment_level(w.enchantment);
        if (!level) continue;
        // The effect's requirement: a MatchTool over the stack itself, or its inverse.
        const u16* items = mining::kWearItems + w.first_item;
        if (std::binary_search(items, items + w.items, static_cast<u16>(stack.item())) == w.inverted) continue;
        change -= static_cast<float>(let_off(change, level_value(w.chance, static_cast<i32>(level)), next_float, user));
    }
    return proto::java_int(static_cast<double>(change));  // MutableFloat.intValue
}

u32 mining_wear(const ItemStack& stack, u32 block) {
    const mining::Tool& tool = tool_of(stack);
    if (&tool == &mining::kTools[0]) return 0;
    if (tool.wears_on_any ? in_set(mining::kFireSet, block) : destroy_time(block) == 0.0f) return 0;
    return tool.damage_per_block;
}

}  // namespace item
