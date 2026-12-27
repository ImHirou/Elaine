// SPDX-License-Identifier: GPL-3.0-or-later
// What the menus without a block entity make of the stacks in them: the stonecutter, the loom, the
// grindstone, the smithing table (the cartography table's maps are the game's: server/items/maps.cpp).
//
// The rules are vanilla's (26.3), each function names the method it is:
//   StonecutterMenu (setupRecipeList, setupResultSlot), SelectableRecipe.SingleInputSet
//   LoomMenu (isDyeItem, isPatternItem, getSelectablePatterns, setupResultSlot)
//   GrindstoneMenu (computeResult, mergeItems, mergeEnchantsFrom, removeNonCursesFrom, getExperienceFromItem)
//   SmithingMenu.createResult, SmithingRecipe.matches, SmithingTransformRecipe / SmithingTrimRecipe.assemble
// The recipes are this thread's (item/recipe_tables.hpp), the tags they ask the generated tables' (gen_game.py, Recipes); the
// code is in item/recipes.cpp.
//
// A thread with a patch store only (what they make holds patches of its item::patches()).
#pragma once

#include <span>

#include "item/stack.hpp"

namespace item {

// ---- the stonecutter
// `of`: by which recipes, where they are not this thread's - a menu goes on by those its client has listed (Menu::cuts_by_).
struct Recipes;
// SingleInputSet.acceptsInput: some stonecutting recipe takes the stack.
bool stonecut_accepts(const ItemStack& stack, const Recipes* of = nullptr);
// selectByInput(stack).size(): how many recipes take it - the buttons a client shows for it.
u32 stonecut_count(const ItemStack& stack, const Recipes* of = nullptr);
// The result of the `index`-th of them (StonecutterRecipe.assemble); nothing for an index there is none of.
ItemStack stonecut(const ItemStack& stack, u32 index, const Recipes* of = nullptr);
// ...and which recipe that is, as a row of its table (RecipeTable::kStonecutting); kNoRecipe for none.
u32 stonecut_recipe(const ItemStack& stack, u32 index, const Recipes* of = nullptr);

// ---- the loom
inline constexpr u32 kMaxLoomPatterns = 64;    // (of an item that lists its patterns one by one: the rest is not offered)
bool is_banner(const ItemStack& stack);        // "getItem() instanceof BannerItem"
bool is_loom_dye(const ItemStack& stack);      // #loom_dyes and a DYE
bool is_loom_pattern(const ItemStack& stack);  // #loom_patterns and PROVIDES_BANNER_PATTERNS
// getSelectablePatterns: the patterns (minecraft:banner_pattern) a loom offers with this in its pattern slot - with
// nothing there, those of #no_item_required. As many as were written to `out`.
u32 loom_patterns(const ItemStack& pattern_item, u16 out[kMaxLoomPatterns]);
// "getOrDefault(BANNER_PATTERNS, EMPTY).layers().size()"
u32 banner_layers(const ItemStack& banner);
// setupResultSlot: one of the banner with a layer of `pattern` in the dye's colour on top; nothing without a colour.
ItemStack loom_result(const ItemStack& banner, const ItemStack& dye, u32 pattern);

// ---- the grindstone
// Its two slots' mayPlace: what can wear, or has an enchantment (on it, or stored in it).
bool grindable(const ItemStack& stack);
// computeResult: one stack without what is no curse, or the two of one item repaired into one.
ItemStack grind(const ItemStack& input, const ItemStack& additional);
// getExperienceFromItem: the least cost of every enchantment that is no curse, summed - below nought where a pack says so.
i32 grind_experience(const ItemStack& stack);

// ---- the smithing table
// RecipePropertySet.SMITHING_TEMPLATE / _BASE / _ADDITION .test: what slot 0, 1, 2 takes.
bool smithing_slot_takes(u32 slot, const ItemStack& stack);
// getRecipeFor(RecipeType.SMITHING, ...) and its assemble: nothing where no recipe takes the three, or where the
// recipe makes nothing of them (a trim the armour has already).
// `recipe`: which one took them (RecipeTable::kSmithing), whether it makes anything or not; else kNoRecipe.
ItemStack smith(const ItemStack& tmpl, const ItemStack& base, const ItemStack& addition, u32* recipe = nullptr);

// ---- the cartography table
bool is_extendable_map(const ItemStack& stack);  // #extendable_maps

}  // namespace item
