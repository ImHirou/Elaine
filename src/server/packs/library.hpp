// SPDX-License-Identifier: GPL-3.0-or-later
// What the data packs hold that a command reaches (ReloadableServerResources, ServerFunctionLibrary): one version of it, made
// whole by whoever read the packs, shared by every game, and never changed. A reload makes another, and each game takes it over
// (docs/conventions/data-packs.md).
//
// Nothing in it is a thread's own: a stack's components are bytes here, never an item::PatchId.
#pragma once

#include <algorithm>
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
// Something that has a name.
template <class T>
struct Entry {
    std::string id;
    std::shared_ptr<const T> what;
};

// The loot tables and all they are made of (ReloadableServerRegistries). Whoever looks for one by its name asks
// server/items/jar_loot.hpp, which knows the jar's as well.
struct Loot {
    // Of a registry that the packs touch (Resources::touched) all that there is, by its name: what a pack says it is, or nothing
    // where it is the jar's still. What is not there is nowhere: a filter has taken the jar's away. Of one that no pack touches
    // nothing, and what there is is the jar's.
    template <class T>
    struct Registry {
        bool touched = false;
        std::vector<Entry<T>> all;  // sorted by name

        const Entry<T>* find(std::string_view id) const {
            const auto at = std::lower_bound(all.begin(), all.end(), id,
                                             [](const Entry<T>& e, std::string_view name) { return e.id < name; });
            return at != all.end() && at->id == id ? &*at : nullptr;
        }
        // What a pack says it is; null: no pack does.
        const T* named(std::string_view id) const {
            const Entry<T>* const at = find(id);
            return at ? at->what.get() : nullptr;
        }
    };
    Registry<LootTable> tables;
    Registry<LootCondition> predicates;
    Registry<ItemModifier> modifiers;
    Registry<SlotSource> slot_sources;
    Registry<LootNumber> ints, floats;  // context_int_provider/, context_float_provider/
    // Which of the jar's loot tables are others with these: tables_changed_by (server/items/jar_loot.hpp), asked by whoever makes
    // this, when all above is in it. Empty: none is.
    std::vector<bool> tables_changed;

    static const std::shared_ptr<const Loot>& none();  // no pack has any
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
    std::shared_ptr<const Loot> loot = Loot::none();  // never null
    std::shared_ptr<const Templates> templates;       // null: no pack touches any, and what there is is the jar's

    // By an id in full; null: there is none.
    const Function* function(std::string_view id) const;
    const FunctionTag* function_tag(std::string_view id) const;
};

// Library::parts of `now`, which comes after `last`.
Parts parts_of(const Library& last, const Library& now);

}  // namespace packs
}  // namespace server
