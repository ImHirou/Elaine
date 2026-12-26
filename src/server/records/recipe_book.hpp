// SPDX-License-Identifier: GPL-3.0-or-later
// Which recipes a player knows, and how its client shows them: ServerRecipeBook (docs/conventions/records.md, "The recipe book").
//
// A recipe is named by its number: its place among the ids of all recipes of the data pack, sorted - of every type, special or
// not (tools/mcgen/advancement_data.py: recipe_ids). What a client calls it by is another number, a display's
// (tools/mcgen/gen_recipe_book.py): a recipe may be shown in several ways, and a special one is not shown at all.
#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "item/recipes.hpp"

namespace server {

using RecipeNumber = u16;
inline constexpr RecipeNumber kNoRecipe = 0xFFFF;
// What is said where the option players.recipe_book leaves it out, to whoever asks for it by name.
inline constexpr std::string_view kNoRecipeBook = "The recipe book is switched off on this server";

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

// A bit a recipe.
struct RecipeSet {
    static constexpr u32 kWords = 32;  // (recipe_book.cpp holds the recipes to it)
    u64 words[kWords] = {};

    bool operator==(const RecipeSet&) const = default;
    bool has(u32 n) const { return n < kWords * 64 && (words[n / 64] >> n % 64 & 1); }
    void put(u32 n) {
        if (n < kWords * 64) words[n / 64] |= 1ull << n % 64;
    }
    void drop(u32 n) {
        if (n < kWords * 64) words[n / 64] &= ~(1ull << n % 64);
    }
    template <class F>
    void each(F&& f) const {  // f(number), in the order of the numbers
        for (u32 w = 0; w < kWords; ++w)
            for (u64 left = words[w]; left; left &= left - 1)
                f(static_cast<RecipeNumber>(w * 64 + static_cast<u32>(__builtin_ctzll(left))));
    }
};

// The packets of a book that say much, for whoever is to be told the very same: made once (AGENTS.md, "Serialize once"). `/recipe
// give @a *` is one frame for all who knew the same, and who joins knowing all shares it with the next. A few of them are kept,
// each known by what is in it; the one that was wanted longest ago goes.
//
// Whether anybody else will want it nobody knows when it is wanted first. What it costs to frame a book of so many recipes, with
// AES at 3 ns a byte (a thread's CPU time, the best of 200, of recipes drawn at random; the machine had other work):
//     recipes    stored              level 1             level 4 (the server's: proto/frame.cpp)
//      100        5.0 KB   16 us     2.1 KB   51 us      2.1 KB     90 us
//      900       51   KB  156 us    15   KB  478 us     15   KB    860 us
//     1700       97   KB  293 us    27   KB  850 us     26   KB   1487 us
// So a long one is stored for the first - who may be the only one -, and deflated for the second, and kept: from the third on it
// is a copy. One of up to kLong is deflated at once.
class BookFrames {
  public:
    enum class What : u8 {
        kAll,   // sendInitialRecipeBook: in the place of all its client has; as new those of `as_new`
        kMore,  // addRecipes: each as new, and with a toast where the recipe asks for one
        kLess,  // removeRecipes
    };
    static constexpr usize kWorth = 1024;  // what is shorter is written for each by itself (at the most some 25 us)
    static constexpr usize kLong = 8192;
    static constexpr u32 kMost = 8;  // (of 27 KB at the most, each)
    void write(base::ByteBuf& out, i32 threshold, What what, const RecipeSet& recipes, const RecipeSet& as_new = {});

    u32 deflated = 0;  // how many were made to be kept

  private:
    struct Kept {
        What what;
        i32 threshold;
        u64 hash;
        RecipeSet recipes, as_new;
        u64 wanted;           // when last, by clock_
        base::ByteBuf frame;  // nothing yet: it was wanted once, and is long
    };
    std::vector<Kept> kept_;
    u64 clock_ = 0;
    base::ByteBuf body_;
};

class RecipeBook {
  public:
    // RecipeBookType: which screen's book. Two settings each (RecipeBookSettings).
    enum Type : u8 { kCrafting, kFurnace, kBlastFurnace, kSmoker };
    static constexpr u8 kOpen = 1, kFiltering = 2;

    bool knows(RecipeNumber recipe) const { return known_.has(recipe); }  // RecipeBook.contains
    bool highlighted(RecipeNumber recipe) const { return highlight_.has(recipe); }
    void add(RecipeNumber recipe) { known_.put(recipe), highlight_.put(recipe); }  // add and addHighlight
    void remove(RecipeNumber recipe) { known_.drop(recipe), highlight_.drop(recipe); }
    void seen(RecipeNumber recipe) { highlight_.drop(recipe); }  // removeHighlight
    const RecipeSet& known() const { return known_; }
    const RecipeSet& highlights() const { return highlight_; }
    template <class F>
    void each_known(F&& f) const {
        known_.each(f);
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
    RecipeSet known_, highlight_;
    u8 settings_ = 0;
};

}  // namespace server
