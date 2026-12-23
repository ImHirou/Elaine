// SPDX-License-Identifier: GPL-3.0-or-later
// Which recipes a player knows, and how its client shows them: ServerRecipeBook (docs/conventions/records.md, "The recipe book").
//
// A recipe is named by its number: its place among the ids of all recipes of the data pack, sorted - of every type, special or
// not (tools/mcgen/advancement_data.py: recipe_ids). What a client calls it by is another number, a display's
// (tools/mcgen/gen_recipe_book.py): a recipe may be shown in several ways, and a special one is not shown at all.
#pragma once

#include <span>
#include <string_view>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "item/recipes.hpp"

namespace server {

using RecipeNumber = u16;
inline constexpr RecipeNumber kNoRecipe = 0xFFFF;

// ---- the recipes by their numbers
// Of a row of the tables that what is made is looked up in (item/recipes.hpp, item/stations.hpp): of what item::craft says
// matched, item::Smelting::recipe, item::stonecut_recipe, item::smith's. kNoRecipe of item::kNoRecipe.
RecipeNumber recipe_number(item::RecipeTable table, u32 row);
u32 recipe_count();
std::string_view recipe_id(RecipeNumber recipe);    // "minecraft:acacia_boat"
RecipeNumber find_recipe(std::string_view id);      // RecipeManager.byKey: by its whole id; kNoRecipe: there is none
bool recipe_special(RecipeNumber recipe);           // Recipe.isSpecial: nobody learns it, and anybody may make it
std::span<const RecipeNumber> learnable_recipes();  // RecipeManager.getLearnableRecipes: all the others
// RecipeManager.getRecipeFromDisplay: whose display that is; kNoRecipe of a number that is none's.
RecipeNumber recipe_of_display(u32 display);

class RecipeBook {
  public:
    // RecipeBookType: which screen's book. Two settings each (RecipeBookSettings).
    enum Type : u8 { kCrafting, kFurnace, kBlastFurnace, kSmoker };
    static constexpr u8 kOpen = 1, kFiltering = 2;

    bool knows(RecipeNumber recipe) const { return has(known_, recipe); }  // RecipeBook.contains
    bool highlighted(RecipeNumber recipe) const { return has(highlight_, recipe); }
    void add(RecipeNumber recipe) { put(known_, recipe), put(highlight_, recipe); }  // add and addHighlight
    void remove(RecipeNumber recipe) { drop(known_, recipe), drop(highlight_, recipe); }
    void seen(RecipeNumber recipe) { drop(highlight_, recipe); }  // removeHighlight
    template <class F>
    void each_known(F&& f) const {  // f(number), in the order of the numbers
        for (u32 w = 0; w < kWords; ++w)
            for (u64 left = known_[w]; left; left &= left - 1) f(static_cast<RecipeNumber>(w * 64 + ctz(left)));
    }
    // setBookSetting; the eight settings as `recipe_book_settings` has them: two bits a type.
    void set(Type type, bool open, bool filtering) {
        settings_ = static_cast<u8>((settings_ & ~(3u << 2 * type)) | (open ? kOpen : 0u) << 2 * type |
                                    (filtering ? kFiltering : 0u) << 2 * type);
    }
    u8 settings() const { return settings_; }

    // ---- as the player's file keeps it (PlayerData::recipes): bytes that begin with a version of their own; none: a new
    // player's.
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);

  private:
    static constexpr u32 kWords = 32;  // (recipe_book.cpp holds the recipes to it)
    static u32 ctz(u64 v) { return static_cast<u32>(__builtin_ctzll(v)); }
    static bool has(const u64 (&set)[kWords], u32 n) { return n < kWords * 64 && (set[n / 64] >> n % 64 & 1); }
    static void put(u64 (&set)[kWords], u32 n) {
        if (n < kWords * 64) set[n / 64] |= 1ull << n % 64;
    }
    static void drop(u64 (&set)[kWords], u32 n) {
        if (n < kWords * 64) set[n / 64] &= ~(1ull << n % 64);
    }

    u64 known_[kWords] = {}, highlight_[kWords] = {};
    u8 settings_ = 0;
};

}  // namespace server
