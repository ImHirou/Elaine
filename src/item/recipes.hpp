// SPDX-License-Identifier: GPL-3.0-or-later
// Recipes: what a crafting grid makes, what a furnace, a smoker and a blast furnace cook, what burns.
//
// The recipes are the vanilla data pack's (tools/mcgen reduces data/minecraft/recipe to tables), or those of a world whose data
// packs say something of them (item/recipe_tables.hpp has both; use_recipes says which this thread goes by); the rules are
// vanilla's (26.3): RecipeManager.getRecipeFor - the first recipe, in id order, that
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
// only the recipes that name the item of the grid that the fewest name, a few dozen of the jar's at worst (bench "craft").
//
// A thread with a patch store only (results with components hold patches of its item::patches()).
#pragma once

#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "item/patched.hpp"
#include "item/stack.hpp"

namespace item {

struct Recipes;  // item/recipe_tables.hpp
// The recipes this thread goes by from here on; null: the program's own. Whoever sets them keeps them for as long as the thread
// may ask, and what it has of the last ones' numbers - a row, a recipe - is no longer any (Game::follow_recipes).
void use_recipes(const Recipes* made);
// update_recipes of them, as a frame's body: the packet's number, the property sets, what a stonecutter cuts. Empty: it is the
// generated one.
std::span<const u8> recipes_told();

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
    u16 patch = 0;   // the components of what is made (cooked)
    u16 recipe = 0;  // which recipe it is: cooking_name(recipe), where there is a result
    u8 count = 0;    // 0: it cooks, and what it makes is no stack
    i32 ticks = 0;   // AbstractCookingRecipe.cookingTime: any int, of a data pack's
    float experience = 0;
};
// AbstractCookingRecipe.assemble: ItemStackTemplate.create. Of what does not cook, nothing.
ItemStack cooked(const Smelting& by);

// RecipeManager.getRecipeFor(type, new SingleRecipeInput(stack)): by item alone - no cooking
// ingredient looks at components.
Smelting cooking(Cooker type, u32 item);
// RecipeManager.createCheck: a furnace, a brewing stand and a campfire each keep the recipe they found last - `last`, its row and
// one, 0 before there was any -, and that is asked before all others: of two that take the same item it stays with the one it
// has. (No two of the jar's do. A `/reload` takes it along: Game::follow_recipes.)
Smelting cooking(Cooker type, u32 item, u16& last);
inline Smelting smelting(u32 item) { return cooking(Cooker::kSmelting, item); }
// The recipe's key ("minecraft:iron_ingot_from_smelting_iron_ore"): what a furnace keeps the recipes it has
// used by (RecipesUsed) - and, of a key, what one use of that recipe gives of experience
// (AbstractCookingRecipe.experience: any float); false: no cooking recipe is called that.
std::string_view cooking_name(u32 recipe);
bool cooking_experience(std::string_view name, float& out);
// RecipePropertySet.FURNACE_INPUT / SMOKER_INPUT / BLAST_FURNACE_INPUT: AbstractFurnaceMenu.canSmelt.
inline bool cookable(Cooker type, const ItemStack& s) { return cooking(type, s.item()).result != 0; }
inline bool smeltable(const ItemStack& s) { return cookable(Cooker::kSmelting, s); }

// ---- brewing (BrewingRecipe, PotionIngredient, BrewingFuel)
// RecipeManager.getRecipeFor(RecipeType.BREWING, new BrewingInput(bottle, reagent)): what the reagent makes of the
// bottle (ItemStackTemplate.create: a new stack), where the bottle is one of a recipe's input and the reagent one of its
// reagent's, and each holds the potion it is asked for (PotionsPredicate: one that has no potion matches none).
//
// Of the bottles that stand under one reagent, asked one after the other. What its recipes ask of effects is a pack's to say
// (Recipes::tests), of a potion that may have thousands: all of them together have what comes to some hundred microseconds, and
// what is beyond that is held by nothing.
class Brewer {
  public:
    // `last`: as with cooking. The reagent stays where it is for as long as somebody asks.
    Brewer(const ItemStack& reagent, u16& last) : reagent_(reagent), last_(last) {}
    bool makes(const ItemStack& bottle, ItemStack* out = nullptr);  // is there such a recipe - and what it makes

  private:
    struct Contents {
        bool there = false;
        u64 potion = 0;  // a bit of the 64 for the one it is, 0 for none
    };
    static Contents contents_of(const ItemStack& s);
    bool takes(const Recipes& t, u32 row, const ItemStack& bottle, const Contents& of_bottle);
    bool reagent_holds(const Recipes& t, u16 test);

    const ItemStack& reagent_;
    u16& last_;
    i64 left_ = 1 << 11;
    bool looked_ = false;
    Contents of_reagent_;                      // once somebody has looked
    std::vector<std::pair<u16, bool>> holds_;  // which tests of the reagent have been asked, and what they said
};
inline bool brewing(const ItemStack& bottle, const ItemStack& reagent, ItemStack& out) {
    u16 last = 0;
    return Brewer(reagent, last).makes(bottle, &out);
}
inline bool brews(const ItemStack& bottle, const ItemStack& reagent) {  // ...whether there is such a recipe
    u16 last = 0;
    return Brewer(reagent, last).makes(bottle);
}
// RecipePropertySet.BREWING_REAGENTS: the reagent of some recipe.
bool brewing_reagent(const ItemStack& stack);
// PotionIngredient.isPotionInput: RecipePropertySet.BREWING_INPUTS, or #brewing_potion_inputs - what a brewing
// stand's three bottle slots take.
bool potion_input(const ItemStack& stack);
// (What is fuel to a brewing stand: item::brewing_fuel, item/food.hpp.)

// AbstractFurnaceBlockEntity.getBurnDuration, of an item's own COOKING_FUEL: 0 for what does not burn; `fast`: in a smoker or a
// blast furnace.
u32 fuel_ticks(const ItemStack& s, bool fast = false);
// ...and what a patch says instead, or the item itself where packs have changed its numbers (item/food.hpp, OwnNumbers): for how
// long it burns, how fast it cooks by that. True: it says so.
bool said_fuel(const ItemStack& s, Resolvable& burns, Resolvable& speed);
// ItemStack.has(DataComponents.COOKING_FUEL)
bool is_fuel(const ItemStack& s);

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

// What it has taken this thread so far to hold grids against recipes: one for each recipe, and one for each time that something
// was held against one of its ingredients - some ten nanoseconds each. Of the jar's recipes a grid takes a few thousand at the
// worst (planks); of a pack's, thousands of which may name one item, whoever lays the grid is made to pay (Menu::looked).
inline constinit thread_local u64 recipe_steps = 0;

// RecipeManager.getRecipeFor(RecipeType.CRAFTING, CraftingInput.of(width, height, grid)) and
// Recipe.assemble: what the grid - `width` x `height` cells, row by row - makes. Empty when no
// recipe matches. `recipe`: which one matched (for remaining), else kNoRecipe. `hint` (getRecipeFor's recipeHint): the
// recipe that is asked before all others.
ItemStack craft(const ItemStack* grid, u32 width, u32 height, const CraftWorld* world = nullptr, u32* recipe = nullptr,
                u32 hint = kNoRecipe);

// Recipe.matches of that one recipe: a grid that another one is found first for, too.
bool crafts(u32 recipe, const ItemStack* grid, u32 width, u32 height, const CraftWorld* world = nullptr);

// ---- what a recipe asks for, as a recipe book lays it out
// Which of the tables a recipe is a row of: what a crafting grid makes, what is cooked, cut, forged.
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
