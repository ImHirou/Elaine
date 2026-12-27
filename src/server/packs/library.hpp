// SPDX-License-Identifier: GPL-3.0-or-later
// What the data packs hold that a `/reload` reads again (ReloadableServerResources, ServerFunctionLibrary, the tags): one version
// of it, made whole by whoever read the packs, shared by every game, and never changed. A reload makes another, and each game
// takes it over (docs/conventions/data-packs.md).
//
// It is made of parts, one for each lot of files that has one reader. **A part is immutable, and one that says what it said is
// the same object as before**: whoever has worked something out of a part keeps the part beside it and asks whether it is that
// one still, and a client is told of what is another. A part that is null is one that no pack touches: the program's own tables
// hold.
//
// Nothing in it is a thread's own: a stack's components are bytes here, never an item::PatchId.
#pragma once

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/live.hpp"
#include "base/types.hpp"
#include "proto/tags.hpp"
#include "server/packs/named_tags.hpp"

namespace item {
struct Recipes;
}

namespace server {

struct ItemModifier;   // server/items/item_modifier.hpp
struct LootCondition;  // ...
struct LootTable;      // server/items/loot_table.hpp
struct LootNumber;     // server/items/loot_context.hpp
struct SlotSource;     // server/items/slot_source.hpp
namespace trades {
struct Stock;  // server/items/trade_stock.hpp
}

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
    std::vector<u32> functions;  // their places in Functions::all
};
// The functions and the tags of them. (One part: a tag knows a function by its place, and so does whoever runs one.)
struct Functions {
    // function-permission-level: what the lines may do. They were read with it, a macro's line is read with it when the function
    // is called - and nobody asks again when a line runs, nor what whoever runs the function may do.
    u8 level = 2;
    // Each sorted by its id.
    std::vector<Function> all;
    std::vector<FunctionTag> tags;

    // By an id in full; null: there is none.
    const Function* function(std::string_view id) const;
    const FunctionTag* tag(std::string_view id) const;

    static const std::shared_ptr<const Functions>& none();  // no pack has any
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
    std::array<NamedTags, 6> tags;      // of each, by its LootRegistry (server/items/jar_loot.hpp)
    // Which of the jar's loot tables are others with these: tables_changed_by (server/items/jar_loot.hpp), asked by whoever makes
    // this, when all above is in it. Empty: none is.
    std::vector<bool> tables_changed;
    // ...and of which kinds of numbers that items name - what they burn for, brew with, are worth as compost - one is another
    // (own_numbers_changed_by; item::OwnNumbers).
    u8 own_numbers = 0;

    static const std::shared_ptr<const Loot>& none();  // no pack has any
};

// What a client is told of the packs as it joins, and has to be told anew where it is another than it was: of each part the
// version of the library that last changed it.
struct Parts {
    u32 tags = 1, recipes = 1, advancements = 1;
    bool operator==(const Parts&) const = default;
};

struct Advancements;          // what `advancement/` says (server/records/advancement_set.hpp)
struct Templates;             // where the templates of `structure/` lie (server/packs/templates.hpp)
struct EnchantmentEffects;    // server/packs/enchantment_effects.hpp
struct EnchantmentProviders;  // server/packs/enchantment_provider.hpp
struct BlockTransformers;     // server/packs/block_transformer.hpp

struct Library {
    u32 version = 0;  // another for each that is made: of whatever is worked out of several parts
    std::shared_ptr<const Functions> functions = Functions::none();  // never null
    std::shared_ptr<const Loot> loot = Loot::none();                 // never null
    // ---- null: the program's own hold
    std::shared_ptr<const proto::Tags> tags;       // by name (proto/tags.hpp)
    std::shared_ptr<const item::Recipes> recipes;  // item/recipe_tables.hpp
    std::shared_ptr<const Advancements> advancements;
    std::shared_ptr<const Templates> templates;
    // What is read once, as the server starts, and names tags, which are of these (server/packs/of_the_start.hpp): what merchants
    // sell, what a mob's equipment is enchanted by, what an item makes of a block, what enchantments do.
    std::shared_ptr<const trades::Stock> trades;
    std::shared_ptr<const EnchantmentProviders> providers;
    std::shared_ptr<const BlockTransformers> transformers;
    std::shared_ptr<const EnchantmentEffects> effects;
    // What the program's own tables come to say with these tags: the rows, and the patches that lead there. Put in place as the
    // server starts, and at a reload while everybody stands (Game::Packs::put_in_force). (server/packs/tag_tables.hpp)
    std::shared_ptr<const base::LiveRows> tables;

    Parts parts;

    const Function* function(std::string_view id) const { return functions->function(id); }
    const FunctionTag* function_tag(std::string_view id) const { return functions->tag(id); }
};

// Library::parts of `now`, which comes after `last`.
Parts parts_of(const Library& last, const Library& now);

}  // namespace packs
}  // namespace server
