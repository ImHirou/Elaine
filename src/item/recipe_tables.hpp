// SPDX-License-Identifier: GPL-3.0-or-later
// What recipes there are, as tables: the program's own (made of the jar's data pack by tools/mcgen), or those of a world whose
// data packs say something of recipes - the same rows, the jar's and the packs' among one another in vanilla's order, made
// whole by whoever read the packs (server/packs/read/recipes.cpp) and never changed. For the few who go by the tables
// themselves: item/recipes.cpp, the recipe book, the packs' reader. Everybody else asks item/recipes.hpp.
//
// **A recipe's number is its place among all there are, and a row's place in its table is its place in the order in which
// vanilla tries them** (RecipeMap.create, over a registry that ResourceManagerRegistryLoadTask filled by the files' names): so
// numbers, and what a client calls a display by, are vanilla's. Both are another's as soon as a pack comes or goes. Whoever
// keeps one for longer than a reload may take keeps the name instead, or goes along (server::RecipeBook::follow).
#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "item/recipes.hpp"
#include "item/stack.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_RECIPES_HPP
#include PROTO_GEN_RECIPE_BOOK_HPP

namespace item {

struct Recipes;

// What is worked out of the rows, for whoever looks a recipe up.
struct RecipeIndex {
    static constexpr u32 kSmithingSlots = 3;  // template, base, addition: SmithingMenu's slots

    // Rows by an item: of[first[item] .. first[item + 1]), ascending - the order in which they are tried.
    struct ByItem {
        std::vector<u32> first;
        std::vector<u16> of;
        std::span<const u16> rows(u32 item) const { return {of.data() + first[item], first[item + 1] - first[item]}; }
    };
    ByItem crafting;                                      // that name it in some ingredient
    ByItem stonecutting;                                  // that cut it
    ByItem brewing;                                       // whose reagent it is
    std::vector<u16> cook[proto::gen::recipe::kCookers];  // the first of a cooker's that takes an item, + 1; 0: none
    // RecipePropertySet.SMITHING_TEMPLATE, SMITHING_BASE, SMITHING_ADDITION; BREWING_INPUTS, BREWING_REAGENTS: a bit an item.
    std::vector<u64> smithing[kSmithingSlots], brewing_inputs, brewing_reagents;
    std::vector<u16> brewing_numbers;  // of each row of Recipes::brewing: which recipe it is
    bool cook_twice = false;           // a cooker has two recipes for some item: which of them is asked first tells (cooking)
    static bool has(const std::vector<u64>& set, u32 item) { return (set[item >> 6] >> (item & 63) & 1) != 0; }

    explicit RecipeIndex(const Recipes& of);
};

// ...and for whoever has a recipe's name.
struct RecipeNames {
    std::vector<u16> by_id;                   // the numbers, by the ids as strings
    std::vector<u64> keys;                    // of each its recipe_key
    std::vector<std::pair<u64, u16>> by_key;  // ...sorted, and whose it is
    std::vector<u16> learnable;               // RecipeManager.getLearnableRecipes: those that are not special

    explicit RecipeNames(const Recipes& of);
    u32 find(const Recipes& of, std::string_view id) const;  // by its whole id; kNoRecipe: there is none
    u32 find(u64 key) const;
};

// A name as a player's file has it: FNV-1a over the id, 64 bits. (Of as many recipes as there may be two share one once in eight
// thousand million worlds. A pack that makes two alike on purpose has them known for one another.)
constexpr u64 recipe_key(std::string_view id) {
    u64 h = 0xCBF29CE484222325ull;
    for (const char c : id) h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
    return h;
}

struct Recipes {
    static constexpr u32 kTables = 4;         // RecipeTable
    static constexpr u32 kMostRows = 0xFFFE;  // of anything that has a number of sixteen bits: 0xFFFF is none
    // What a brewing recipe asks of a potion that no bit says (Brewing::input_test). `left`: what may be spent on that yet, in
    // units of some fifty nanoseconds, by whoever asks - with nothing left it holds of nothing (Brewer).
    struct Test {
        std::shared_ptr<const void> what;
        bool (*holds)(const void* what, const ItemStack& stack, i64& left) = nullptr;
        std::string said;  // ...as its file has it: by that two are told apart
    };

    // ---- what is matched, each table in the order it is tried in
    std::span<const proto::gen::recipe::Crafting> crafting;
    std::span<const proto::gen::recipe::Cooking> cooking;
    std::span<const proto::gen::recipe::Stonecutting> stonecutting;
    std::span<const proto::gen::recipe::Smithing> smithing;
    std::span<const proto::gen::recipe::Brewing> brewing;
    std::span<const u32> ingredient_first;  // ingredient i takes ingredient_items[ingredient_first[i] .. ingredient_first[i + 1])
    std::span<const u16> ingredient_items;  // ...ascending
    std::span<const u32> patch_first;       // the components of results, each as DataComponentPatch.STREAM_CODEC has it
    std::span<const u8> patch_bytes;
    std::span<const Test> tests;

    // ---- what each is, by its number
    std::span<const proto::gen::recipe_book::Recipe> all;
    std::span<const proto::gen::recipe_book::Display> displays;  // by RecipeDisplayId.index
    std::span<const u8> display_bytes;
    std::span<const u16> numbers[kTables];  // of each row of a table, by RecipeTable

    // ---- of one that packs made; the program's own has none of these
    const RecipeIndex* index = nullptr;  // null, both: they are worked out when somebody first asks
    const RecipeNames* names = nullptr;
    std::span<const u8> told;  // update_recipes, as a frame's body; empty: the generated one
    // By a place among the jar's: its number here, 0xFFFF: a filter took it away; and by a number here: its place there, 0xFFFF:
    // it is a pack's own. Empty, both: they are the same.
    std::span<const u16> of_the_jar, in_the_jar;

    std::span<const u16> items_of(u32 ingredient) const {
        return ingredient_items.subspan(ingredient_first[ingredient],
                                        ingredient_first[ingredient + 1] - ingredient_first[ingredient]);
    }
    std::span<const u8> patch(u32 i) const { return patch_bytes.subspan(patch_first[i], patch_first[i + 1] - patch_first[i]); }
    // Ingredient.test: is `item` one of the ingredient's? The lists are sorted and short (one item for most, a few dozen for
    // #planks or #logs).
    bool takes(u32 ingredient, u32 item) const;

    static const Recipes& the_jars();
};

// This thread's: the program's own, unless a game has taken over a library that has others (use_recipes, item/recipes.hpp).
const Recipes& recipes();
const RecipeIndex& recipe_index();
// Of others, whose keeper has a pointer to them: null is the program's own there as well.
inline const Recipes& tables_of(const std::shared_ptr<const Recipes>& of) { return of ? *of : Recipes::the_jars(); }
const RecipeIndex& recipe_index(const Recipes& of);
// The row that the recipe of a row of others has among this thread's, by its name; kNoRecipe: it has none in that table.
u32 row_now(const Recipes& of, RecipeTable table, u32 row);
const RecipeNames& recipe_names(const Recipes& of);

// Whether they say the same: every row, every name, every byte that a client is told.
bool same_recipes(const Recipes& a, const Recipes& b);

}  // namespace item
