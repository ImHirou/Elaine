// SPDX-License-Identifier: GPL-3.0-or-later
// Recipes: what a crafting grid makes, what a furnace, a smoker and a blast furnace cook, what burns.
//
// The recipes are the vanilla data pack's (tools/mcgen reduces data/minecraft/recipe to tables);
// the rules are vanilla's (26.3): RecipeManager.getRecipeFor - the first recipe, in id order, that
// matches -, CraftingInput (the grid without its empty border), ShapedRecipePattern.matches (as
// laid out, or mirrored), ShapelessRecipe.matches (every ingredient gets a cell of its own),
// TransmuteRecipe (one input, some material; the result keeps the input's components) - and the
// recipes that work their result out from what lies in the grid, each as its class does (DyeRecipe,
// ImbueRecipe, BannerDuplicateRecipe, BookCloningRecipe, the three of fireworks, MapExtendingRecipe,
// RepairItemRecipe, ShieldDecorationRecipe, DecoratedPotRecipe: 31 of the 1266 crafting recipes).
// (Stonecutting and smithing are item/stations.hpp, with what the other menus without a block entity make.)
//
// Lookup cost is what matters: a grid is matched on every change of it (a click), a furnace asks
// for its recipe every tick it burns. So: cooking is one table load per item; crafting walks
// only the recipes that name the grid's first item at all, a few dozen at worst (bench "craft").
//
// A thread with a patch store only (results with components hold patches of its item::patches()).
#pragma once

#include <span>
#include <string_view>

#include "item/stack.hpp"

namespace item {

// The RecipeType of an AbstractCookingRecipe, which is also what tells the three furnaces apart
// (AbstractFurnaceBlockEntity's recipeType): a furnace smelts, a smoker smokes, a blast furnace
// blasts. The values are the generated tables' (recipe::Cooker).
// (kCampfire: CampfireCookingRecipe - what lies on a campfire; no furnace is of that kind.)
enum class Cooker : u8 { kSmelting, kSmoking, kBlasting, kCampfire };
// #fast_cooking (data/minecraft/predicate/block/fast_cooking): a smoker and a blast furnace burn
// a fuel in half the time and cook twice as fast with it (mcgen holds every fuel to that).
constexpr bool fast_cooking(Cooker c) { return c == Cooker::kSmoking || c == Cooker::kBlasting; }

// A cooking recipe (SmeltingRecipe, SmokingRecipe, BlastingRecipe): what one `item` turns into.
struct Smelting {
    u16 result = 0;  // item id; 0 = the item does not cook there
    u8 count = 0;
    u16 ticks = 0;  // AbstractCookingRecipe.cookingTime
    float experience = 0;
    u16 recipe = 0;  // which recipe it is: cooking_name(recipe), where there is a result
};

// RecipeManager.getRecipeFor(type, new SingleRecipeInput(stack)): by item alone - no cooking
// ingredient looks at components.
Smelting cooking(Cooker type, u32 item);
inline Smelting smelting(u32 item) { return cooking(Cooker::kSmelting, item); }
// The recipe's key ("minecraft:iron_ingot_from_smelting_iron_ore"): what a furnace keeps the recipes it has
// used by (RecipesUsed) - and, of a key, what one use of that recipe gives of experience
// (AbstractCookingRecipe.experience); below 0: no cooking recipe is called that.
std::string_view cooking_name(u32 recipe);
float cooking_experience(std::string_view name);
// RecipePropertySet.FURNACE_INPUT / SMOKER_INPUT / BLAST_FURNACE_INPUT: AbstractFurnaceMenu.canSmelt.
inline bool cookable(Cooker type, const ItemStack& s) { return cooking(type, s.item()).result != 0; }
inline bool smeltable(const ItemStack& s) { return cookable(Cooker::kSmelting, s); }

// ---- brewing (BrewingRecipe, PotionIngredient, BrewingFuel)
// RecipeManager.getRecipeFor(RecipeType.BREWING, new BrewingInput(bottle, reagent)): what the reagent makes of the
// bottle - an item and the potion it holds - where a recipe's input is the bottle's item with the potion its
// potion_contents names (PotionsPredicate: one that has no potion matches none) and its reagent the reagent's item.
struct Brewed {
    u16 item = 0, potion = 0;
};
bool brewing(const ItemStack& bottle, const ItemStack& reagent, Brewed& out);
// RecipePropertySet.BREWING_REAGENTS: the reagent of some recipe.
bool brewing_reagent(const ItemStack& stack);
// PotionIngredient.isPotionInput: RecipePropertySet.BREWING_INPUTS, or #brewing_potion_inputs - what a brewing
// stand's three bottle slots take.
bool potion_input(const ItemStack& stack);
// (What is fuel to a brewing stand: item::brewing_fuel, item/food.hpp.)

// ItemStack.has(DataComponents.COOKING_FUEL), and AbstractFurnaceBlockEntity.getBurnDuration: 0
// for what does not burn; `fast`: in a smoker or a blast furnace. (A patch cannot set the
// component - it is not among those the server reads - only remove it.)
u32 fuel_ticks(const ItemStack& s, bool fast = false);
inline bool is_fuel(const ItemStack& s) { return fuel_ticks(s) != 0; }

// Item.getCraftingRemainder(): the item left behind when one of `item` is crafted with or burnt
// (a bucket for a lava bucket); 0 = nothing.
inline u32 crafting_remainder(u32 item) { return world::item_info(item).remainder; }

// What crafting asks of the level it is done in: MapExtendingRecipe extends only a map whose data the server has
// (MapItem.getSavedData) and that is not yet as large as a map gets. Without it (nullptr) no map is extended.
struct CraftWorld {
    void* game = nullptr;
    bool (*map_facts)(void* game, const ItemStack& map, u8& scale, bool& locked) = nullptr;
};

inline constexpr u32 kNoRecipe = ~0u;

// RecipeManager.getRecipeFor(RecipeType.CRAFTING, CraftingInput.of(width, height, grid)) and
// Recipe.assemble: what the grid - `width` x `height` cells, row by row - makes. Empty when no
// recipe matches. `recipe`: which one matched (for remaining), else kNoRecipe. `hint` (getRecipeFor's recipeHint): the
// recipe that is asked before all others.
ItemStack craft(const ItemStack* grid, u32 width, u32 height, const CraftWorld* world = nullptr, u32* recipe = nullptr,
                u32 hint = kNoRecipe);

// Recipe.matches of that one recipe: a grid that another one is found first for, too.
bool crafts(u32 recipe, const ItemStack* grid, u32 width, u32 height, const CraftWorld* world = nullptr);

// ---- what a recipe asks for, as a recipe book lays it out
// Which of the generated tables a recipe is a row of: what a crafting grid makes, what is cooked, cut, forged.
enum class RecipeTable : u8 { kCrafting, kCooking, kStonecutting, kSmithing };
// PlacementInfo: the ingredients, and which of them goes into each cell - row by row, of a shaped recipe the cells of its
// pattern (width x height; 0: it is no ShapedRecipe).
struct Placement {
    static constexpr i8 kEmptySlot = -1;  // PlacementInfo.EMPTY_SLOT
    u16 ingredients[9] = {};
    i8 slots[9] = {};  // slotsToIngredientIndex
    u8 count = 0;
    u8 slot_count = 0;  // 0: isImpossibleToPlace
    u8 width = 0, height = 0;
};
Placement placement_of(RecipeTable table, u32 row);  // Recipe.placementInfo
bool accepts(u32 ingredient, u32 item);              // Ingredient.acceptsItem

// Recipe.getRemainingItems of `recipe` (as craft found it for this grid): what each cell leaves behind when one of
// it is used, by cell (`out`: width x height). Mostly the item's crafting remainder (CraftingRecipe.
// defaultCraftingReminder: a bucket of a milk bucket); BannerDuplicateRecipe's leaves the banner with patterns,
// BookCloningRecipe's the book that was copied. kNoRecipe: a copy of every cell, as ResultSlot.getRemainingItems
// has it where the grid makes nothing.
void remaining(const ItemStack* grid, u32 width, u32 height, u32 recipe, ItemStack* out);

// DyedItemColor.applyDyes(stack, dyes): one of it, in its colour mixed with those of the dyes (DyeColor ids).
ItemStack with_dyes(const ItemStack& stack, std::span<const u8> dyes);

}  // namespace item
