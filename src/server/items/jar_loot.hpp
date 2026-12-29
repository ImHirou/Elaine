// SPDX-License-Identifier: GPL-3.0-or-later
// Whatever a loot table, a condition, a modifier or a number is called: a pack's of that name, or else the jar's
// (ReloadableServerRegistries.lookup, which has the jar's own data pack beneath all others).
//
// The jar's are read out of the jar's files (server/packs/own.hpp) by the reader that reads a pack's, each when somebody first
// names it, and kept for good - by whichever thread was first, for all of them. No game rolls these in its tick unless a pack
// asks for it: what the game draws from by itself are rows (loot.hpp).
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "base/types.hpp"
#include "server/items/loot_context.hpp"

namespace server {

namespace packs {
struct Loot;
}
struct ItemModifier;
struct LootTable;
struct SlotSource;

// By an identifier in full; null: neither the packs (null: there are none) nor the jar have one - or a pack's filter has taken
// the jar's away.
const LootTable* named_loot_table(const packs::Library* packs, std::string_view id);
// ...as the game draws from one: of a name that nobody has, one that makes nothing
// (ReloadableServerRegistries.Holder.getLootTable: "orElse(LootTable.EMPTY)").
const LootTable& drawn_loot_table(const packs::Library* packs, std::string_view id);
const LootCondition* named_condition(const packs::Library* packs, std::string_view id);
const ItemModifier* named_modifier(const packs::Library* packs, std::string_view id);
const SlotSource* named_slot_source(const packs::Library* packs, std::string_view id);
const LootNumber* named_number(const packs::Library* packs, std::string_view id, bool whole);

enum class LootRegistry : u8 { kTable, kPredicate, kModifier, kSlotSource, kInt, kFloat };
std::string_view loot_registry_name(LootRegistry which);  // "minecraft:loot_table": as an error names it
std::string_view loot_folder(LootRegistry which);         // "loot_table": where its files lie, under a namespace
bool loot_name_there(const packs::Library* packs, LootRegistry which, std::string_view id);  // is there one of that name?
// The names there are of one, the jar's and the packs', each once (what a client is offered).
void each_loot_name(const packs::Library* packs, LootRegistry which, const std::function<void(std::string_view)>& fn);

// ---- the jar's tables by their place among them, sorted by name
inline constexpr u32 kNoTable = ~0u;
u32 jar_table_count();
std::string_view jar_table_name(u32 index);
u32 jar_table_named(std::string_view id);  // kNoTable: the jar has none of that name
const LootTable* jar_table(u32 index);     // read, when it is first asked for. Null: it is not read here (none is that)
u32 jar_table_of_block(u32 block);         // BlockBehaviour.getLootTable; kNoTable: it has none
u32 jar_table_of_type(u32 entity_type);    // EntityType.getDefaultLootTable
// Which of the jar's tables are others with these packs: those a pack has in their place or has taken away, and those that name
// one of them, or a condition or a number of which that is so, wherever in them. A bit each; empty: none is.
std::vector<bool> tables_changed_by(const packs::Loot& loot);
// Of which kinds of numbers that items name (item::OwnNumbers, item/food.hpp) one is another with these packs, or asks something
// that is, or is gone.
u8 own_numbers_changed_by(const packs::Loot& loot);

// Whether the JSON of one of the jar's own files says one of these names as a whole string ("minecraft:blocks/stone",
// "#minecraft:planks"): the first of them; "": none.
using LootNames = std::unordered_set<std::string_view>;
std::string_view says_one(std::string_view json, const LootNames& names);

// What of these packs' tables, conditions, modifiers, slot sources and numbers names what there is not, or comes back to itself,
// and which table asks for what its `type` does not give - how much coal there is, of a chest's, for the tool
// (VanillaRegistries.validateLootData, 26.4: "Found validation problems in loot data: {}", and for each of these the packs are
// not taken: "Failed to validate loot data, see logs". What it only warns of is not looked for: LootValidation). Each in words of
// our own, "minecraft:blocks/stone: ..."; true: there is none. (`packs.loot` has worked out its tables_changed.)
bool loot_problems(const packs::Library& packs, std::vector<std::string>& out);

}  // namespace server
