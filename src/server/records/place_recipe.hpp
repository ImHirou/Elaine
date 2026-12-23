// SPDX-License-Identifier: GPL-3.0-or-later
// A recipe laid into the grid of the menu that is open, out of what its player carries: vanilla's (26.3) ServerPlaceRecipe,
// PlaceRecipeHelper, StackedContents (with its RecipePicker) and StackedItemContents. Pure: what it does to a menu is
// Menu::place_recipe (place_recipe.cpp), who may ask for it Game::on_place_recipe (recipe_book.cpp).
//
// Which stack serves which ingredient is a search - three planks and a stick of whatever wood there is so much of - and a client
// asks for it with a packet of eight bytes. Vanilla's goes over sets of bits one bit at a time; here an item's ingredients and
// an ingredient's items are a word each, so that a step costs a few instructions, and the steps are counted (`steps`): what a
// client has made is paid for as whatever else a menu makes for it (Menu::worked).
#pragma once

#include <algorithm>
#include <array>
#include <limits>

#include "base/types.hpp"
#include "item/recipes.hpp"
#include "item/stack.hpp"

namespace server {

// StackedItemContents: how many of each item there are for a recipe, in the order they were seen in (vanilla's is a hash map's:
// where several items would do, which is taken is nobody's to say). An item counts by what it is alone.
class StackedItems {
  public:
    static constexpr u32 kMost = 36 + 9;  // the inventory's items and a grid's: more kinds there cannot be

    // Inventory.isUsableForCrafting: "!item.isDamaged() && !item.isEnchanted() && !item.has(DataComponents.CUSTOM_NAME)"
    static bool usable(const item::ItemStack& s);
    void account_simple(const item::ItemStack& s) {  // accountSimpleStack
        if (usable(s)) account(s);
    }
    void account(const item::ItemStack& s) {  // accountStack: no more of one than a stack of it may be
        if (!s.empty()) account(s.item(), std::min(s.count(), s.max_stack()));
    }
    void account(u32 item, u32 count);

    // canCraft(recipe, amount, output): are there `amount` of something for each ingredient, no item given twice? `used`: the
    // item each of them gets (nothing is written where they are not there).
    bool can_craft(const item::Placement& needs, i32 amount, u16* used = nullptr);
    // getBiggestCraftableStack: the most of the recipe that can be made at once - as it is found by halving.
    i32 biggest(const item::Placement& needs);

    u64 steps = 0;  // of the searches so far

  private:
    void connect(const item::Placement& needs);  // new RecipePicker(ingredients)
    bool try_pick(i32 capacity, u16* used);
    i32 assign_path(i32 capacity);  // tryAssigningNewItem: how long path_ is; 0: there is none

    std::array<u16, kMost> item_{};
    std::array<i32, kMost> amount_{};
    u32 count_ = 0;
    // The picker of the recipe that was asked for last: of the items those that some ingredient takes, in their order.
    std::array<u8, kMost> pick_{};       // ...as indices of item_
    std::array<u16, kMost> takes_{};     // by item: the ingredients that take it
    std::array<u16, kMost> assigned_{};  // by item: those it is given to
    std::array<i8, 9> given_{};          // by ingredient: the item it has, -1 for none
    u32 items_ = 0, ingredients_ = 0;
    u16 satisfied_ = 0;
    std::array<u8, 2 * 9 + 2> path_{};
};

// PlaceRecipeHelper.placeRecipe: which cell of a grid each entry of the pattern goes into - a small one into the middle.
// put(entry, cell), in vanilla's order, until the entries or the cells end.
template <class F>
void lay_out(u32 grid_w, u32 grid_h, u32 recipe_w, u32 recipe_h, u32 entries, F&& put) {
    u32 next = 0, cell = 0;
    // "Mth.floor(gridHeight / 2.0f - recipeHeight / 2.0f)", where "recipeHeight < gridHeight / 2.0f"
    const bool mid_y = recipe_h * 2 < grid_h, mid_x = recipe_w * 2 < grid_w;
    const u32 top = mid_y ? (grid_h - recipe_h) / 2 : 0, left = mid_x ? (grid_w - recipe_w) / 2 : 0;
    for (u32 y = 0; y < grid_h; ++y) {
        if (mid_y && top > y) {
            cell += grid_w;
            ++y;
        }
        for (u32 x = 0; x < grid_w; ++x) {
            if (next >= entries) return;
            const u32 end = mid_x ? left + recipe_w : recipe_w;  // totalRecipeWidthInGrid
            const bool here = mid_x ? left <= x && x < end : x < recipe_w;
            if (here) {
                put(next++, cell);
            } else if (end == x) {
                cell += grid_w - x;
                break;
            }
            ++cell;
        }
    }
}

}  // namespace server
