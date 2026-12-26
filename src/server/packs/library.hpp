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
    // function-permission-level: what the lines of its functions may do. They were read with it, a macro's line is read with it
    // when the function is called - and nobody asks again when a line runs, nor what whoever runs the function may do.
    u8 level = 2;
    // Each sorted by its id.
    std::vector<Function> functions;
    std::vector<FunctionTag> function_tags;
    std::vector<Entry<LootCondition>> predicates;
    std::vector<Entry<ItemModifier>> modifiers;
    std::vector<Entry<LootTable>> loot_tables;  // (the packs' own: the jar's are gen::loot's rows)
    // What a pack's filter has taken away of the jar's own (server/packs/own.hpp), "predicate/minecraft:tool/can_shear", and no
    // pack has another of: there is none of that name. (Of a loot table one that makes nothing is above, for the game to draw
    // from: whoever is asked for a table by its name asks here first.)
    std::vector<std::string> gone;

    // By an id in full; null: there is none.
    const Function* function(std::string_view id) const;
    const FunctionTag* function_tag(std::string_view id) const;
    const LootCondition* predicate(std::string_view id) const;
    const ItemModifier* modifier(std::string_view id) const;
    const LootTable* loot_table(std::string_view id) const;
    // Asked by whoever would ask the jar, having found nothing above.
    bool took_away(std::string_view registry, std::string_view id) const;
};

}  // namespace packs
}  // namespace server
