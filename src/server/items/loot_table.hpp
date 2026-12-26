// SPDX-License-Identifier: GPL-3.0-or-later
// Loot tables, conditions and modifiers that are read while the server runs: out of a data pack, or out of what somebody
// types. (The jar's own tables are rows a generator made, which server/items/loot.cpp runs, where the game draws from them by
// itself; named in a line or in a pack they are read as a pack's are: jar_loot.hpp.)
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "nbt/nbt.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/slot_source.hpp"

namespace server {

// LootPoolEntryContainer
struct LootEntry {
    enum Kind : u8 { kEmpty, kItem, kLootTable, kDynamic, kTag, kSlots, kAlternatives, kSequence, kGroup };
    Kind kind = kEmpty;
    std::vector<LootCondition> condition;  // one, or none
    std::vector<ItemModifier> modifier;    // ...
    i32 weight = 1, quality = 0;
    bool expand = false;              // kLootTable, kTag: each of them an entry by itself
    std::vector<u16> items;           // kItem: the one; kTag
    std::vector<LootTable> tables;    // kLootTable
    std::string name;                 // kDynamic: "minecraft:contents"
    std::vector<SlotSource> slots;    // kSlots: the one
    std::vector<LootEntry> children;  // kAlternatives, kSequence, kGroup
};
struct LootPool {
    std::vector<LootEntry> entries;
    std::vector<LootCondition> condition;
    std::vector<ItemModifier> modifier;
    LootNumber rolls;
    LootNumber bonus_rolls;  // of a float
};
struct LootTable {
    // Where it is one that another table has in it: a name, and nothing else of this.
    std::string name;
    std::string type;             // LootContextParamSets, by its name; "": any
    std::string random_sequence;  // "": the level's own source
    std::vector<LootPool> pools;
    std::vector<ItemModifier> modifier;
};

// A table and a condition as their codecs read them (LootTable.DIRECT_CODEC, LootItemCondition.DIRECT_CODEC). False, with `why`
// in words of our own, for what is wrong. A name in one is taken as it is: whether there is one of that name is known when all of
// a pack has been read (loot_problems, jar_loot.hpp).
bool read_loot_table(nbt::Tag tag, LootTable& out, std::string& why);
bool read_loot_condition(nbt::Tag tag, LootCondition& out, std::string& why);
// ...and the numbers a pack has (ContextIntProviders.DIRECT_CODEC: `whole`; ContextFloatProviders'), and its slot sources.
bool read_loot_number(nbt::Tag tag, bool whole, LootNumber& out, std::string& why);
bool read_slot_source(nbt::Tag tag, SlotSource& out, std::string& why);
bool read_loot_table(LootReading& r, nbt::Tag tag, LootTable& out);  // LootTable.CODEC: a name, or one written out
bool read_loot_entry(LootReading& r, nbt::Tag tag, LootEntry& out);

// LootTable.getRandomItems(context): what the table makes, through createStackSplitter - more than a stack holds as several. What
// has no count is among them as an empty stack, as it is there. No more than kMostStacks: `ctx.spent`, then.
inline constexpr usize kMostStacks = 1 << 16;
void random_items(const LootTable& table, LootContext& ctx, std::vector<item::ItemStack>& out);
// LootTable.fill: those, shuffled and split, into the slots of `slots` that are empty.
void fill_from(const LootTable& table, LootContext& ctx, item::ItemStack* slots, u32 n);
// LootPoolEntryContainer.expand and LootPoolEntry.createItemStack of each, through the splitter (SetContainerContents).
void items_of(const std::vector<LootEntry>& entries, LootContext& ctx, std::vector<item::ItemStack>& out);

}  // namespace server
