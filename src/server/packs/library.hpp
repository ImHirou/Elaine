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
    bool macro = false;        // one of its lines is a macro's (MacroFunction; else PlainTextFunction)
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

// What a client is told of the packs as it joins, and has to be told anew where it is another than it was: of each part the
// version of the library that last changed it.
struct Parts {
    u32 tags = 1, recipes = 1, advancements = 1;
    bool operator==(const Parts&) const = default;
};

struct Templates;  // where the templates of `structure/` lie (server/packs/templates.hpp)

struct Library {
    u32 version = 0;  // another for each that is made: whoever keeps something worked out of one compares it
    // function-permission-level: what the lines of its functions may do. They were read with it, a macro's line is read with it
    // when the function is called - and nobody asks again when a line runs, nor what whoever runs the function may do.
    u8 level = 2;
    Parts parts;
    // Each sorted by its id.
    std::vector<Function> functions;
    std::vector<FunctionTag> function_tags;
    std::vector<Entry<LootCondition>> predicates;
    std::vector<Entry<ItemModifier>> modifiers;
    std::vector<Entry<LootTable>> loot_tables;       // (the packs' own: the jar's are read by server/items/jar_loot.hpp)
    std::vector<Entry<SlotSource>> slot_sources;     // slot_source/
    std::vector<Entry<LootNumber>> int_providers;    // context_int_provider/
    std::vector<Entry<LootNumber>> float_providers;  // context_float_provider/
    // What a pack's filter has taken away of the jar's own, "predicate/minecraft:tool/can_shear", and no pack has another of:
    // there is none of that name (server/items/jar_loot.cpp asks). Of a loot table one that makes nothing is above, for the game
    // to draw from.
    std::vector<std::string> gone;
    // Which of the jar's loot tables are others with these: tables_changed_by (server/items/jar_loot.hpp), asked by whoever makes
    // this, when all above is in it. Empty: none is.
    std::vector<bool> tables_changed;
    std::shared_ptr<const Templates> templates;  // null: no pack touches any, and what there is is the jar's

    // By an id in full; null: there is none.
    const Function* function(std::string_view id) const;
    const FunctionTag* function_tag(std::string_view id) const;
    const LootCondition* predicate(std::string_view id) const;
    const ItemModifier* modifier(std::string_view id) const;
    const LootTable* loot_table(std::string_view id) const;
    const SlotSource* slot_source(std::string_view id) const;
    const LootNumber* number(std::string_view id, bool whole) const;  // of int_providers, or of float_providers
    // Asked by whoever would ask the jar, having found nothing above.
    bool took_away(std::string_view registry, std::string_view id) const;
};

// Library::parts of `now`, which comes after `last`.
Parts parts_of(const Library& last, const Library& now);

}  // namespace packs
}  // namespace server
