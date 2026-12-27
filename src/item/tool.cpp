// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/tool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

#include "item/codec.hpp"
#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"
#include "proto/tags.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MINING_HPP

namespace item {

namespace mining = proto::gen::mining;
namespace component = proto::gen::component;
namespace tag = proto::gen::tag;

namespace {

ALWAYS_INLINE bool in_set(u32 set, u32 block) { return (mining::kBlockSets[set][block >> 6] >> (block & 63)) & 1; }

// ItemStack.get(DataComponents.TOOL), an item's own: kTools[0] is "none".
const mining::Tool& own_tool(const ItemStack& stack) { return mining::kTools[stack.empty() ? 0 : mining::kToolOf[stack.item()]]; }

// The TOOL that a patch sets, made flat. A list of rules is gone through for a block until one names it, by a tag that is
// looked for by its name, and whoever digs is asked with every tick: here that is one load. Six kilobytes, and two microseconds
// to make of a rule or two, a quarter of a millisecond of the 64 KB of them that a client may send: so that is paid for
// (tool_to_make), and so many are kept as there are places, the one that was asked for longest ago making room. A
// patch remembers its own (Patches::flat_tool); another that says the same of the tool - each block that wears it makes a new one
// - finds it by what it says.
struct Flat {
    u64 number = 0;         // of all that were ever made on this thread; the place it is in is part of it
    u64 asked = 0;          // when it was last, by Flats::asked
    u64 tags = 0;           // what it was made of: with the tags of this number...
    u32 hash = 0;           // ...this (Patches::hash_of)...
    std::vector<u8> value;  // ...component
    i32 damage_per_block = 0;
    float speed[mining::kBlocks];  // Tool.getMiningSpeed
    u8 correct[mining::kBlocks];   // Tool.isCorrectForDrops

    void make(std::span<const u8> of);
};
void Flat::make(std::span<const u8> of) {
    value.assign(of.begin(), of.end());
    constexpr u8 kUnsaid = 2;
    std::fill(std::begin(speed), std::end(speed), 0.0f);  // (a rule's is over nought)
    std::fill(std::begin(correct), std::end(correct), kUnsaid);
    proto::Reader in(of);
    const std::span<const proto::Tags::Tag> all = proto::tags().of("minecraft:block");
    std::vector<u8> said(
        all.size());  // of each tag, whether a rule has said how fast its blocks go (1), and whether they drop (2)
    std::vector<u32> named;
    for (u32 rules = in.varint(); rules > 0 && in.ok; --rules) {
        named.clear();
        std::span<const u32> blocks;
        u8* before = nullptr;
        if (const u32 n = in.varint(); n == 0) {
            const std::string_view name = in.str(~0u);
            const auto at = std::lower_bound(all.begin(), all.end(), name,
                                             [](const proto::Tags::Tag& t, std::string_view key) { return t.name < key; });
            if (at != all.end() && at->name == name) blocks = at->members, before = &said[static_cast<usize>(at - all.begin())];
        } else {
            for (u32 i = 1; i < n && in.ok; ++i) named.push_back(in.varint());
            blocks = named;
        }
        const float says_speed = in.u8v() ? in.f32() : 0.0f;
        const u8 says_correct = in.u8v() ? in.u8v() : kUnsaid;
        // The first rule that has one and names the block: what one before this said stays. So a tag that has been gone through
        // for both has nothing left to say, however often it is named: a rule takes thirty bytes, and a tag has a thousand
        // blocks.
        if (before) {
            const u8 says = static_cast<u8>((says_speed != 0.0f ? 1 : 0) | (says_correct != kUnsaid ? 2 : 0));
            if (!(says & ~*before)) continue;
            *before |= says;
        }
        for (const u32 b : blocks) {
            if (b >= mining::kBlocks) continue;
            if (speed[b] == 0.0f) speed[b] = says_speed;
            if (correct[b] == kUnsaid) correct[b] = says_correct;
        }
    }
    const float otherwise = in.f32();
    for (float& s : speed)
        if (s == 0.0f) s = otherwise;
    for (u8& c : correct) c = c == 1;
    damage_per_block = static_cast<i32>(in.varint());
}

constexpr u32 kFlatTools = 64;
struct Flats {
    std::unique_ptr<Flat> at[kFlatTools];
    u64 made = 0, asked = 0;
};
thread_local constinit Flats flats;

// The one of this patch, whose TOOL is `value`; null: it has not been made, or not of these tags.
Flat* kept_flat(PatchId patch, std::span<const u8> value) {
    u64& known = patches().flat_tool(patch);
    const u64 tags = proto::tags().number();
    if (Flat* const f = flats.at[known % kFlatTools].get(); LIKELY(f && f->number == known && f->tags == tags)) {
        f->asked = ++flats.asked;
        return f;
    }
    const u32 hash = patches().hash_of(value);
    for (const std::unique_ptr<Flat>& f : flats.at)
        if (f && f->hash == hash && f->tags == tags && f->value.size() == value.size() &&
            std::memcmp(f->value.data(), value.data(), value.size()) == 0) {
            known = f->number;
            f->asked = ++flats.asked;
            return f.get();
        }
    return nullptr;
}
const Flat& flat(PatchId patch, std::span<const u8> value) {
    if (const Flat* const f = kept_flat(patch, value); LIKELY(f != nullptr)) return *f;
    u32 place = 0;
    for (u32 i = 0; i < kFlatTools && flats.at[place]; ++i)
        if (!flats.at[i] || flats.at[i]->asked < flats.at[place]->asked) place = i;
    std::unique_ptr<Flat>& at = flats.at[place];
    if (!at) at = std::make_unique<Flat>();
    at->number = patches().flat_tool(patch) = ++flats.made * kFlatTools + place;
    at->asked = ++flats.asked;
    at->tags = proto::tags().number();
    at->hash = patches().hash_of(value);
    at->make(value);
    return *at;
}

// A stack's tool: what its patch says, or its item's own.
struct Asked {
    const Flat* patched = nullptr;
    const mining::Tool* own = nullptr;  // ...where that is null
};
ALWAYS_INLINE Asked tool_of(const ItemStack& stack) {
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kTool);
        if (f.state == Patches::State::kSet) return {&flat(stack.patch(), f.value), nullptr};
        if (f.state == Patches::State::kRemoved) return {nullptr, &mining::kTools[0]};
    }
    return {nullptr, &own_tool(stack)};
}

}  // namespace

u32 transformer_of(const ItemStack& stack) {
    if (stack.empty()) return 0;
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kBlockTransformer);
        if (f.state == Patches::State::kRemoved) return 0;
        if (f.state == Patches::State::kSet) return proto::Reader(f.value).varint() + 1;
    }
    return world::transformer_of(stack.item());
}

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

// EnchantmentHelper.hasTag(stack, tag)
bool has_enchantment_of(const ItemStack& stack, tag::Enchantment set) {
    if (LIKELY(!stack.enchanted())) return false;
    bool found = false;
    tag::each(set, [&](u32 enchantment) { found |= stack.enchantment_level(enchantment) != 0; });
    return found;
}
bool prevents_ice_melting(const ItemStack& tool) { return has_enchantment_of(tool, mining::kPreventsIceMelting); }
bool prevents_infested_spawns(const ItemStack& tool) { return has_enchantment_of(tool, mining::kPreventsInfestedSpawns); }
bool prevents_bee_spawns(const ItemStack& tool) { return has_enchantment_of(tool, mining::kPreventsBeeSpawns); }

bool has_tool(const ItemStack& stack) {
    if (UNLIKELY(stack.has_patch()))
        if (const Patches::Found f = patches().find(stack.patch(), component::kTool); f.state != Patches::State::kInherit)
            return f.state == Patches::State::kSet;
    return &own_tool(stack) != &mining::kTools[0];
}

u64 patched_tool_to_make(const ItemStack& stack) {
    const Patches::Found f = patches().find(stack.patch(), component::kTool);
    if (f.state != Patches::State::kSet || kept_flat(stack.patch(), f.value)) return 0;
    return sizeof(Flat) + 16 * f.value.size();
}

// Tool.getMiningSpeed
float mining_speed(const ItemStack& stack, u32 block) {
    DCHECK(block < mining::kBlocks);
    const Asked asked = tool_of(stack);
    if (UNLIKELY(asked.patched != nullptr)) return asked.patched->speed[block];
    const mining::Tool& tool = *asked.own;
    for (u32 i = 0; i < tool.rules; ++i) {
        const mining::Rule& rule = mining::kRules[tool.first_rule + i];
        if (rule.speed != 0.0f && in_set(rule.set, block)) return rule.speed;
    }
    return tool.default_speed;
}

// Tool.isCorrectForDrops
bool correct_for_drops(const ItemStack& stack, u32 block) {
    DCHECK(block < mining::kBlocks);
    const Asked asked = tool_of(stack);
    if (UNLIKELY(asked.patched != nullptr)) return asked.patched->correct[block] != 0;
    const mining::Tool& tool = *asked.own;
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
    if (!instabuild) return true;
    if (UNLIKELY(stack.has_patch())) {  // (asked with every block that a creative player clicks: its last byte, and not what it
                                        // makes of any)
        const Patches::Found f = patches().find(stack.patch(), component::kTool);
        if (f.state != Patches::State::kInherit) return f.state == Patches::State::kRemoved || f.value.back() != 0;
    }
    return own_tool(stack).destroys_in_creative;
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
        if (w.items != mining::kAnything && base::among(tag::Item{w.items}, stack.item()) == w.inverted) continue;
        change -= static_cast<float>(let_off(change, level_value(w.chance, static_cast<i32>(level)), next_float, user));
    }
    return proto::java_int(static_cast<double>(change));  // MutableFloat.intValue
}

i32 mining_wear(const ItemStack& stack, u32 block) {
    if (!has_tool(stack)) return 0;
    const Asked tool = tool_of(stack);
    // (ShearsItem's own mineBlock goes by its item, whatever tool the stack has.)
    if (own_tool(stack).wears_on_any ? in_set(mining::kFireSet, block) : destroy_time(block) == 0.0f) return 0;
    return tool.patched ? tool.patched->damage_per_block : i32{tool.own->damage_per_block};
}

}  // namespace item
