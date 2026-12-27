// SPDX-License-Identifier: GPL-3.0-or-later
// Which recipes a player knows, and how its client shows them: ServerRecipeBook (docs/conventions/records.md, "The recipe book").
//
// A recipe is named by its number: its place among all recipes there are, in vanilla's order - of every type, special or not
// (item/recipe_tables.hpp). What a client calls it by is another number, a display's: a recipe may be shown in several ways, and
// a special one is not shown at all.
//
// **Both numbers are those of the recipes this thread goes by** (item::recipes), and others as soon as a `/reload` brings others:
// a book goes along (RecipeBook::follow), a file has names, and a client goes by those it was told of last until its turn comes
// (Game::Packs::tell_some): what it says is read by those (display_of_client), and what it is to be told of its book meanwhile
// waits (owe).
#pragma once

#include <algorithm>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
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
std::string_view recipe_id(RecipeNumber recipe);  // "minecraft:acacia_boat"
// The number of one of the jar's by its place among the jar's own, by which the generated tables know it (an advancement's
// reward, a criterion), and that place of a recipe. kNoRecipe: a data pack has taken it away; it is none of the jar's.
RecipeNumber recipe_of_the_jar(u32 place);
RecipeNumber place_in_the_jar(RecipeNumber recipe);
RecipeNumber find_recipe(std::string_view id);      // RecipeManager.byKey: by its whole id; kNoRecipe: there is none
bool recipe_special(RecipeNumber recipe);           // Recipe.isSpecial: nobody learns it, and anybody may make it
std::span<const RecipeNumber> learnable_recipes();  // RecipeManager.getLearnableRecipes: all the others
// RecipeManager.getRecipeFromDisplay: whose display that is; kNoRecipe of a number that is none's.
RecipeNumber recipe_of_display(u32 display);

// A bit a recipe: as many as the highest that is in it asks for.
class RecipeSet {
  public:
    bool operator==(const RecipeSet& o) const {
        const std::span<const u64> a = words(), b = o.words();
        return std::ranges::equal(a, b);
    }
    bool has(u32 n) const { return n / 64 < words_.size() && (words_[n / 64] >> n % 64 & 1); }
    void put(RecipeNumber n) {
        if (n / 64u >= words_.size()) words_.resize(n / 64u + 1);
        words_[n / 64u] |= 1ull << n % 64u;
    }
    void drop(u32 n) {
        if (n / 64 < words_.size()) words_[n / 64] &= ~(1ull << n % 64);
    }
    bool none() const { return words().empty(); }
    template <class F>
    void each(F&& f) const {  // f(number), in the order of the numbers
        for (u32 w = 0; w < words_.size(); ++w)
            for (u64 left = words_[w]; left; left &= left - 1)
                f(static_cast<RecipeNumber>(w * 64 + static_cast<u32>(__builtin_ctzll(left))));
    }
    // ...as far as there is anything in them: two sets of the same are the same, whatever was in one before.
    std::span<const u64> words() const {
        usize n = words_.size();
        while (n > 0 && words_[n - 1] == 0) --n;
        return {words_.data(), n};
    }

  private:
    std::vector<u64> words_;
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
    static constexpr u32 kMost = 8;  // (of 27 KB at the most, each, of the jar's recipes)
    void write(base::ByteBuf& out, i32 threshold, What what, const RecipeSet& recipes, const RecipeSet& as_new = {});
    // The recipes are others: what is kept was made of numbers that are none any more.
    void forget() { kept_.clear(); }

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

// Where each recipe of one lot is among another's, for the books of a whole game that go from one to the other: worked out once
// for all of them.
struct Renumbering {
    std::shared_ptr<const item::Recipes> from, to;  // null: the program's own
    std::vector<RecipeNumber> number;               // by the old number; kNoRecipe: it is there no more
    Renumbering(std::shared_ptr<const item::Recipes> of, std::shared_ptr<const item::Recipes> by);
    // The row that the recipe of a row has now; item::kNoRecipe: it has none in that table.
    u32 row(item::RecipeTable table, u32 old) const;
    // ...of what somebody keeps as `last` (item::cooking, item::Brewer): a row and one, 0 for none.
    u16 last_cooked(u16 last) const;
    u16 last_brewed(u16 last) const;
};

class RecipeBook {
  public:
    // RecipeBookType: which screen's book. Two settings each (RecipeBookSettings).
    enum Type : u8 { kCrafting, kFurnace, kBlastFurnace, kSmoker };
    static constexpr u8 kOpen = 1, kFiltering = 2;

    bool knows(RecipeNumber recipe) const { return known_.has(recipe); }  // RecipeBook.contains
    bool highlighted(RecipeNumber recipe) const { return highlight_.has(recipe); }
    void add(RecipeNumber recipe) {  // add and addHighlight
        known_.put(recipe), highlight_.put(recipe);
    }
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

    // ---- whose numbers these are
    // Null: the program's own recipes'.
    const std::shared_ptr<const item::Recipes>& of() const { return of_; }
    // Of one that knows none yet, and whose client is told of these before anything else.
    void begin(std::shared_ptr<const item::Recipes> of) { client_of_ = of_ = std::move(of); }
    // The same recipes by the numbers they have among `to`. One that is there no more is known all the same, and has a number
    // again when it is back (ServerRecipeBook.known is a set of names, which a `/reload` does not touch) - but not in the next
    // life of the player's file, if it is still gone then (load).
    void follow(const Renumbering& to);

    // ---- what its client goes by
    // The recipes its client was told of last: this book's own, but for who waits behind a `/reload` for its turn.
    const std::shared_ptr<const item::Recipes>& client_of() const { return client_of_; }
    bool client_waits() const { return client_of_ != of_; }
    // The display that its client means by a number: that recipe's by the number it has now, kNoDisplay where it is no more.
    static constexpr u32 kNoDisplay = ~0u;
    u32 display_of_client(u32 display) const;
    // Learnt while its client waits: a toast that it is owed, once it has its book. ...and unlearnt again before.
    void owe(std::span<const RecipeNumber> learnt) { owed_.insert(owed_.end(), learnt.begin(), learnt.end()); }
    void forgive(const RecipeSet& unlearnt) {
        std::erase_if(owed_, [&](RecipeNumber n) { return unlearnt.has(n); });
    }
    // Its client is told of this book's recipes now: what it is owed beside.
    std::vector<RecipeNumber> client_told() {
        client_of_ = of_;
        return std::exchange(owed_, {});
    }

    // ---- as the player's file keeps it (PlayerData::recipes): bytes that begin with a version of their own; none: a new
    // player's. Recipes stand there by their names (item::recipe_key); one that is none of this book's recipes is left out, as
    // vanilla leaves it out ("Tried to load unrecognized recipe: {} removed now.").
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);

  private:
    struct Gone {
        u64 key;
        bool highlighted;
    };
    const item::Recipes& mine() const;
    void enter(u64 key, bool highlighted);

    std::shared_ptr<const item::Recipes> of_, client_of_;
    RecipeSet known_, highlight_;
    std::vector<RecipeNumber> owed_;  // in the order they were learnt; each is known
    std::vector<Gone> gone_;          // known, and there no more
    u8 settings_ = 0;
};

}  // namespace server
