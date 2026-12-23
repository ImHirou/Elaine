// SPDX-License-Identifier: GPL-3.0-or-later
// What a line writes out about a stack, read from its tag and carried out: an item filter (ItemPredicate) and a loot modifier
// (LootItemFunction, 26.3: `{type:"minecraft:set_count",count:3}`, or a list of them) - what `/item` takes as its last argument.
//
// The functions of the jar's own tables are rows that a generator made and server/items/loot.cpp runs. What somebody types is no
// row: it is read here by the same classes' codecs, into a small tree, and run on a whole stack. A command's context
// (LootContextParamSets.COMMAND) has where it is run and who runs it, and nothing else - no tool, no attacker, no explosion, no
// block -, so that a function or a condition that asks for one of those does what vanilla's does without it: nothing, or false.
//
// What is not read here is refused as the argument is, with its name: a function that reads somebody (copy_name,
// fill_player_head...), a number out of a score, a predicate of an entity or of a component. Never guessed at.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "server/items/loot.hpp"

namespace server {

// ItemPredicate: {items, count, components}. (Its `predicates` are not read.)
struct ItemFilter {
    bool any_item = true;    // no `items`
    std::vector<u16> items;  // sorted; 0 is air, which an empty slot has
    bool has_least = false, has_most = false;
    i32 least = 0, most = 0;  // MinMaxBounds.Ints
    // DataComponentExactPredicate: these components, with these values (in the wire form).
    std::vector<std::pair<u16, std::vector<u8>>> components;

    // `count`: how many there are of it - more, as a modifier works, than a stack of ours can say.
    bool test(const item::ItemStack& stack, i32 count) const;
    bool test(const item::ItemStack& stack) const { return test(stack, static_cast<i32>(stack.count())); }
};
// Each of the readers here: false, and `why` in words of our own, for what is wrong or not read.
bool read_item_filter(nbt::Tag tag, ItemFilter& out, std::string& why);

// ContextIntProvider and ContextFloatProvider: a number, `constant`, `uniform` {min, max}, `binomial` {n, p}.
struct LootNumber {
    enum Kind : u8 { kConstant, kUniform, kBinomial } kind = kConstant;
    i32 whole = 0;                  // of an int provider
    float part = 0.0f;              // of a float provider
    std::vector<LootNumber> terms;  // min and max; n and p
    // Of an int provider, worked out as it is read: what it may come to at the least and at the most, and how many rounds a
    // binomial in it may draw.
    i64 least = 0, most = 0, rounds = 0;
};

struct LootCondition {
    enum Kind : u8 { kAlways, kNever, kChance, kAllOf, kAnyOf, kInverted, kWeather } kind = kAlways;
    LootNumber chance;
    std::vector<LootCondition> terms;
    i8 raining = -1, thundering = -1;  // WeatherCheck: 0 or 1; less: it is not asked
};

struct ItemModifier {
    enum Kind : u8 {
        kNothing,  // one whose question a command's context has no answer to (explosion_decay, apply_bonus...)
        kSequence,
        kSetCount,
        kSetItem,
        kEnchantWithLevels,
        kEnchantRandomly,
        kSetEnchantments,
        kSetCustomData,
        kSetComponents,
        kSmelt,
        kSetDamage,
        kSetValue,  // one component to one value: set_name, set_loot_table
        kSetStewEffect,
        kFiltered,
        kModifyContents,
        kLimitCount,
        kSetLore,
        kSetPotion,
        kSetRandomPotion,
        kSetRandomDyes,
        kSetInstrument,
        kSetAmplifier,
        kToggleTooltips,
        kDiscard,
    };
    enum ListMode : u8 { kReplaceAll, kReplaceSection, kInsert, kAppend };  // ListOperation.Type

    Kind kind = kNothing;
    std::vector<LootCondition> condition;  // one, or none
    std::vector<ItemModifier> terms;       // kSequence: all; kModifyContents: the one; kFiltered: on_pass, then on_fail
    bool flag = false;                     // add; only_compatible; use_input_count
    bool has_pass = false;                 // kFiltered: terms begins with on_pass
    LootNumber number;
    std::vector<LootNumber> bounds;  // kLimitCount: min, then max, as has_least and has_most say
    bool has_least = false, has_most = false;
    u32 id = 0;            // an item, a component
    bool any = false;      // no `options`: any there is
    std::vector<u16> ids;  // of a registry: enchantments, potions, instruments
    std::vector<std::pair<u16, LootNumber>>
        each;  // enchantments and their levels; effects and how long; components and whether shown
    ItemFilter filter;
    std::vector<u8> bytes;               // a value in the wire form; kSetCustomData, kSetComponents: a tag, its type first
    std::vector<std::vector<u8>> lines;  // kSetLore: texts in the wire form
    ListMode mode = kReplaceAll;
    i32 offset = 0, size = -1;
    i64 rounds = 0;  // how many draws one stack may cost that no word of the line stands for: a binomial's rounds, dyes
};
bool read_item_modifier(nbt::Tag tag, ItemModifier& out, std::string& why);

// So many of those (ItemModifier::rounds) one line makes in a game, over all its stacks - some ten milliseconds; what may come to
// more is refused before anything is done. Vanilla draws for as long as it takes.
inline constexpr i64 kMostRoundsOfALine = 1 << 22;

// LootContext, of a command.
struct ModifierContext {
    loot::Draws draws;  // the level's random source
    bool raining = false, thundering = false;
};
// ItemCommands.applyModifier: the function's stack, no more of it than its stacks hold
// ("newItem.limitSize(newItem.getMaxStackSize())").
item::ItemStack modified(const ItemModifier& how, const item::ItemStack& stack, const ModifierContext& ctx);

// ---- the stacks that lie in a stack: ContainerComponentManipulators' three components
bool holds_stacks(u32 component);  // container, bundle_contents, charged_projectiles
// ContainerComponent.itemCopies: a container's empty places too. False: the stack has no such component.
bool stacks_within(const item::ItemStack& stack, u32 component, std::vector<item::ItemStack>& out);
// The stack with these in it, as the component says a list of stacks (ItemContainerContents.fromItems: without the empty places
// at the end; of the others the empty ones are left out). `pick`: the one a bundle has selected. False - and the stack as it
// was - for what no patch holds (item::kMaxPatchBytes); no more than that is put together to find out.
bool put_within(item::ItemStack& stack, u32 component, const std::vector<item::ItemStack>& items, i32 pick = -1);

}  // namespace server
