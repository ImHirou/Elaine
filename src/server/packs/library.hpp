// SPDX-License-Identifier: GPL-3.0-or-later
// What the data packs hold that a command reaches (ReloadableServerResources, ServerFunctionLibrary): one version of it, made
// whole by whoever read the packs, shared by every game, and never changed. A reload makes another, and each game takes it over
// (docs/conventions/data-packs.md).
//
// Nothing in it is a thread's own: a stack's components are bytes here, never an item::PatchId.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server {

struct ItemModifier;   // server/items/item_modifier.hpp
struct LootCondition;  // ...
struct LootTable;      // server/items/loot_table.hpp
struct LootNumber;     // server/items/loot_context.hpp
struct SlotSource;     // server/items/slot_source.hpp

namespace packs {

// A function as it stands in its file: its lines without comments, blank ones left out, and what a backslash continues made
// one (CommandFunction.fromLines). A line that begins with '$' is a macro's, and keeps that.
struct Function {
    std::string id;  // "minecraft:foo/bar"
    std::vector<std::string> lines;
    std::vector<u32> numbers;  // of each, the line of the file it began in
};
// A tag of functions ("#minecraft:tick"): those it holds, in its order, each once.
struct FunctionTag {
    std::string id;
    std::vector<u32> functions;  // indices into Library::functions
};
// Something the packs have under a name.
template <class T>
struct Entry {
    std::string id;
    std::shared_ptr<const T> what;
};

struct Library {
    u32 version = 0;  // another for each that is made: whoever keeps something worked out of one compares it
    // Each sorted by its id.
    std::vector<Function> functions;
    std::vector<FunctionTag> function_tags;
    std::vector<Entry<LootCondition>> predicates;
    std::vector<Entry<ItemModifier>> modifiers;
    std::vector<Entry<LootTable>> loot_tables;       // (the packs' own: the jar's are gen::loot's rows)
    std::vector<Entry<SlotSource>> slot_sources;     // slot_source/
    std::vector<Entry<LootNumber>> int_providers;    // context_int_provider/
    std::vector<Entry<LootNumber>> float_providers;  // context_float_provider/
    // Which of the jar's loot tables are others with these: tables_changed_by (server/items/jar_loot.hpp), asked by whoever makes
    // this, when all above is in it. Empty: none is.
    std::vector<bool> tables_changed;

    // By an id in full; null: there is none.
    const Function* function(std::string_view id) const;
    const FunctionTag* function_tag(std::string_view id) const;
    const LootCondition* predicate(std::string_view id) const;
    const ItemModifier* modifier(std::string_view id) const;
    const LootTable* loot_table(std::string_view id) const;
    const SlotSource* slot_source(std::string_view id) const;
    const LootNumber* number(std::string_view id, bool whole) const;  // of int_providers, or of float_providers
};

}  // namespace packs
}  // namespace server
