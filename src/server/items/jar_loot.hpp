// SPDX-License-Identifier: GPL-3.0-or-later
// Whatever a loot table, a condition, a modifier or a number is called: a pack's of that name, or else the jar's
// (ReloadableServerRegistries.lookup, which has the jar's own data pack beneath all others).
//
// The jar's are read out of the jar's files (gen::loot_data) by the reader that reads a pack's, each when somebody first names
// it, and kept for good - by whichever thread was first, for all of them. No game rolls these in its tick unless a pack asks for
// it: what the game draws from by itself are rows (loot.hpp).
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/items/loot_context.hpp"

namespace server {

struct ItemModifier;
struct LootTable;
struct SlotSource;

// By an identifier in full; null: neither the packs (null: there are none) nor the jar have one - or a pack's filter has taken
// the jar's away (Library::took_away). Of a table that is gone it is one that makes nothing, which is what the game draws from:
// whether there is one of that name is loot_name_there's to say.
const LootTable* named_loot_table(const packs::Library* packs, std::string_view id);
const LootCondition* named_condition(const packs::Library* packs, std::string_view id);
const ItemModifier* named_modifier(const packs::Library* packs, std::string_view id);
const SlotSource* named_slot_source(const packs::Library* packs, std::string_view id);
const LootNumber* named_number(const packs::Library* packs, std::string_view id, bool whole);

enum class LootRegistry : u8 { kTable, kPredicate, kModifier, kSlotSource, kInt, kFloat };
std::string_view loot_registry_name(LootRegistry which);  // "minecraft:loot_table": as an error names it
bool loot_name_there(const packs::Library* packs, LootRegistry which, std::string_view id);  // is there one of that name?
bool jar_has(LootRegistry which, std::string_view id);  // ...of the jar's, whatever packs there are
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
// Which of the jar's tables are others with these packs: those a pack has in their place, and those that name one of them, or a
// condition or a number a pack has another of, wherever in them. A bit each; empty: none is.
std::vector<bool> tables_changed_by(const packs::Library& packs);

// What of these packs' tables, conditions, modifiers, slot sources and numbers names what there is not, or comes back to itself
// ("Found loot table element validation problem in {}: {}": the second is fatal there, and the packs are not taken). Each in
// words of our own, "minecraft:blocks/stone: ..."; true: none is fatal.
bool loot_problems(const packs::Library& packs, std::vector<std::string>& out);

}  // namespace server
