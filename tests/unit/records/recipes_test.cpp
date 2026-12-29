// SPDX-License-Identifier: GPL-3.0-or-later
// The recipe book: the displays as a client is sent them, the search for what serves which ingredient, a recipe laid into a
// grid, what a player knows as its file keeps it, and the packets.
//
// The displays are written out by hand from the recipes of the jar (data/minecraft/recipe) and the STREAM_CODECs of 26.3:
// RecipeDisplayEntry, RecipeDisplay, SlotDisplay, Ingredient.CONTENTS_STREAM_CODEC. What is laid where, and how often, was worked
// out from ServerPlaceRecipe, PlaceRecipeHelper and StackedContents.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <string>
#include <utility>
#include <vector>

#include "item/recipes.hpp"
#include "item/stations.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/items/inventory.hpp"
#include "server/records/place_recipe.hpp"
#include "server/records/recipe_book.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_RECIPE_BOOK_HPP

using namespace proto;
using item::ItemStack;
using item::Placement;
using item::RecipeTable;
using server::Containers;
using server::Effect;
using server::Effects;
using server::Furnace;
using server::kNoRecipe;
using server::Menu;
using server::RecipeBook;
using server::RecipeNumber;
using server::StackedItems;
using C = sb::ContainerClick;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace rb = proto::gen::recipe_book;

namespace {

using Bytes = std::vector<u8>;
Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes var(u32 v) {
    Bytes out;
    for (; v > 0x7F; v >>= 7) out.push_back(static_cast<u8>(v | 0x80));
    out.push_back(static_cast<u8>(v));
    return out;
}
Bytes text(std::string_view s) { return var(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }

// ByteBufCodecs.holderSet: 0 and a tag's name, or how many and one, and each.
Bytes set_of(std::string_view tag) { return Bytes{0} + text(tag); }
Bytes set_of(std::initializer_list<u32> items) {
    Bytes out = var(static_cast<u32>(items.size()) + 1);
    for (const u32 i : items) out = out + var(i);
    return out;
}
// SlotDisplay, by the ids of SlotDisplays.bootstrap.
const Bytes kAnyFuel{1};
Bytes any_potion(const Bytes& of) { return Bytes{2} + of; }
Bytes with_component(const Bytes& of, u32 type) { return Bytes{3} + of + var(type); }
Bytes item_shown(u32 id) { return Bytes{4} + var(id); }
Bytes stack_shown(u32 id, u32 count, const Bytes& patch = {0, 0}) { return Bytes{5} + var(id) + var(count) + patch; }
Bytes shown(const Bytes& set) { return Bytes{6} + set; }  // TagSlotDisplay
Bytes dyed_shown(const Bytes& dye, const Bytes& target) { return Bytes{7} + dye + target; }
Bytes trim_shown(const Bytes& base, const Bytes& material, u32 pattern) { return Bytes{8} + base + material + var(pattern + 1); }
Bytes all_of(std::initializer_list<Bytes> parts) {
    Bytes out = var(static_cast<u32>(parts.size()));
    for (const Bytes& one : parts) out = out + one;
    return out;
}
Bytes be_float(float v) {
    const u32 bits = std::bit_cast<u32>(v);
    return {static_cast<u8>(bits >> 24), static_cast<u8>(bits >> 16), static_cast<u8>(bits >> 8), static_cast<u8>(bits)};
}

// RecipeBookCategories, by id.
enum Category : u8 {
    kBuilding,
    kRedstone,
    kEquipment,
    kMisc,
    kFood,
    kFurnaceBlocks,
    kFurnaceMisc,
    kBlastBlocks,
    kBlastMisc,
    kSmokerFood,
    kCutter,
    kSmithing,
    kCampfire
};

const rb::Recipe& row_of(std::string_view name) {
    const RecipeNumber n = server::find_recipe("minecraft:" + std::string(name));
    EXPECT_NE(n, kNoRecipe) << name;
    return rb::kRecipes[n == kNoRecipe ? 0 : n];
}
Bytes entry_of(u32 display) {
    const rb::Display& d = rb::kDisplays[display];
    return {rb::kBytes + d.at, rb::kBytes + d.at + d.size};
}
Bytes display_of(u32 display) {
    const rb::Display& d = rb::kDisplays[display];
    return {rb::kBytes + d.at + d.shown_at, rb::kBytes + d.at + d.shown_at + d.shown_size};
}
// The group of a recipe's first display, as it is written: 0 for none, else its number and one.
u32 group_of(std::string_view name) {
    const rb::Display& d = rb::kDisplays[row_of(name).display];
    Reader r({rb::kBytes + d.at + d.shown_at + d.shown_size, rb::kBytes + d.at + d.size});
    return r.varint();
}

// A recipe with one display is sent as this: the number of the display, what is shown, the group, the category and what
// it takes. (The two numbers are the server's to choose: they are looked at by themselves.)
void expect_shown(std::string_view name, const Bytes& display, u8 category, std::initializer_list<Bytes> needs) {
    const rb::Recipe& r = row_of(name);
    ASSERT_EQ(r.displays, 1u) << name;
    EXPECT_EQ(display_of(r.display), display) << name;
    const Bytes behind{category, 1};  // (1: what it takes can be said)
    EXPECT_EQ(entry_of(r.display), var(r.display) + display + var(group_of(name)) + behind + all_of(needs)) << name;
}

}  // namespace

// ---------------------------------------------------------------------------- the tables

TEST(Recipes, HaveANumberByTheirIdAndByTheRowThatMakesThem) {
    ASSERT_EQ(server::recipe_count(), 2107u);  // the files of data/minecraft/recipe
    for (u32 n = 0; n < server::recipe_count(); ++n) {
        const auto number = static_cast<RecipeNumber>(n);
        ASSERT_EQ(server::find_recipe(server::recipe_id(number)), number);
        if (n) {
            ASSERT_LT(server::recipe_id(static_cast<RecipeNumber>(n - 1)), server::recipe_id(number));
        }
        if (const rb::Recipe& r = rb::kRecipes[n]; r.table != rb::kBrewing) {
            ASSERT_EQ(server::recipe_number(static_cast<RecipeTable>(r.table), r.row), number) << r.id;
        }
    }
    EXPECT_EQ(server::find_recipe("minecraft:no_such_thing"), kNoRecipe);
    EXPECT_EQ(server::find_recipe("stick"), kNoRecipe);
    EXPECT_EQ(server::find_recipe(""), kNoRecipe);
    EXPECT_EQ(server::recipe_number(RecipeTable::kCrafting, item::kNoRecipe), kNoRecipe);
    EXPECT_EQ(server::recipe_number(RecipeTable::kSmithing, 100000), kNoRecipe);

    // ...the row that what is made is found in names the recipe it was made by.
    const auto named = [](RecipeTable table, u32 row) {
        return std::string(server::recipe_id(server::recipe_number(table, row)));
    };
    u32 row = item::kNoRecipe;
    const ItemStack planks[4] = {ItemStack(it::kOakPlanks, 1), {}, ItemStack(it::kBirchPlanks, 1), {}};
    EXPECT_EQ(item::craft(planks, 2, 2, nullptr, &row).item(), u32{it::kStick});
    EXPECT_EQ(named(RecipeTable::kCrafting, row), "minecraft:stick");
    EXPECT_EQ(named(RecipeTable::kStonecutting, item::stonecut_recipe(ItemStack(it::kEndStone, 1), 0)).substr(0, 14),
              "minecraft:end_");
    item::smith(ItemStack(it::kNetheriteUpgradeSmithingTemplate, 1), ItemStack(it::kDiamondSword, 1),
                ItemStack(it::kNetheriteIngot, 1), &row);
    EXPECT_EQ(named(RecipeTable::kSmithing, row), "minecraft:netherite_sword_smithing");
    item::smith(ItemStack(it::kStick, 1), ItemStack(it::kDiamondSword, 1), ItemStack(it::kNetheriteIngot, 1), &row);
    EXPECT_EQ(row, item::kNoRecipe);
}

TEST(Recipes, OnlyWhatCanBeLearntIsShown) {
    u32 learnable = 0, displays = 0;
    for (u32 n = 0; n < server::recipe_count(); ++n) {
        const rb::Recipe& r = rb::kRecipes[n];
        const bool special = server::recipe_special(static_cast<RecipeNumber>(n));
        ASSERT_EQ(special, r.displays == 0) << r.id;
        learnable += !special;
        for (u32 d = 0; d < r.displays; ++d) ASSERT_EQ(server::recipe_of_display(r.display + d), n) << r.id;
        displays += r.displays;
    }
    EXPECT_EQ(displays, u32{rb::kDisplayCount});
    EXPECT_EQ(server::learnable_recipes().size(), learnable);
    for (const RecipeNumber n : server::learnable_recipes()) ASSERT_FALSE(server::recipe_special(n));
    // CustomRecipe.isSpecial, and what is brewed.
    for (const char* name : {"repair_item", "firework_rocket", "shield_decoration", "decorated_pot"})
        EXPECT_EQ(row_of(name).flags & rb::kSpecial, u32{rb::kSpecial}) << name;
    for (const char* name : {"black_bundle", "leather_boots_dyed", "tipped_arrow", "map_cloning"})  // (these are none)
        EXPECT_EQ(row_of(name).flags & rb::kSpecial, 0u) << name;
    EXPECT_EQ(server::recipe_of_display(rb::kDisplayCount), kNoRecipe);
    EXPECT_EQ(server::recipe_of_display(~0u), kNoRecipe);
}

TEST(Recipes, OfOneGroupShareItsNumber) {
    // RecipeManager.unpackRecipeInfo: "groupIds.computeIfAbsent(group, _ -> groupIds.size())", over the recipes in the order of
    // their ids
    EXPECT_EQ(row_of("acacia_boat").display, 0u);
    EXPECT_EQ(group_of("acacia_boat"), 1u);  // "boat", the first
    EXPECT_EQ(group_of("oak_boat"), 1u);
    EXPECT_NE(group_of("oak_planks"), 0u);
    EXPECT_EQ(group_of("oak_planks"), group_of("birch_planks"));
    EXPECT_NE(group_of("oak_planks"), group_of("stick"));
    EXPECT_EQ(group_of("black_bundle"), group_of("white_bundle"));
    // "iron_ingot": out of a furnace, a blast furnace and a crafting grid
    EXPECT_EQ(group_of("iron_ingot_from_smelting_iron_ore"), group_of("iron_ingot_from_blasting_iron_ore"));
    EXPECT_EQ(group_of("iron_ingot_from_smelting_iron_ore"), group_of("iron_ingot_from_nuggets"));
    EXPECT_EQ(group_of("torch"), 0u);
}

TEST(Recipes, AreShownAsTheirClassesWriteThem) {
    const Bytes table = item_shown(it::kCraftingTable);
    // ShapedRecipe: width, height, a slot for each cell of the pattern, what it makes, where
    const Bytes coal = set_of({it::kCoal, it::kCharcoal}), stick = set_of({it::kStick});
    expect_shown("torch", Bytes{1, 1, 2} + all_of({shown(coal), shown(stick)}) + stack_shown(it::kTorch, 4) + table, kMisc,
                 {coal, stick});
    // ...of which a cell may be empty (SlotDisplay.Empty), and then is no ingredient
    const Bytes iron = set_of({it::kIronIngot}), none{0};
    expect_shown(
        "bucket",
        Bytes{1, 3, 2} + all_of({shown(iron), none, shown(iron), none, shown(iron), none}) + stack_shown(it::kBucket, 1) + table,
        kMisc, {iron, iron, iron});
    // ShapelessRecipe
    const Bytes logs = set_of("minecraft:oak_logs");
    expect_shown("oak_planks", Bytes{0} + all_of({shown(logs)}) + stack_shown(it::kOakPlanks, 4) + table, kBuilding, {logs});
    // ...whose result has a component: fire resistance, 60 ticks (MobEffect 11, both VarInts)
    const Bytes bowl = set_of({it::kBowl}), mushrooms = set_of("minecraft:mushrooms"), allium = set_of({it::kAllium});
    expect_shown("suspicious_stew_from_allium",
                 Bytes{0} + all_of({shown(bowl), shown(mushrooms), shown(mushrooms), shown(allium)}) +
                     stack_shown(it::kSuspiciousStew, 1, Bytes{1, 0} + var(comp::kSuspiciousStewEffects) + Bytes{1, 11, 60}) +
                     table,
                 kMisc, {bowl, mushrooms, mushrooms, allium});
    // TransmuteRecipe
    const Bytes bundles = set_of("minecraft:bundles"), black = set_of({it::kBlackDye});
    expect_shown("black_bundle", Bytes{0} + all_of({shown(bundles), shown(black)}) + stack_shown(it::kBlackBundle, 1) + table,
                 kEquipment, {bundles, black});
    // DyeRecipe: what has a dye's component among the dyes, and the boots dyed with it
    const Bytes boots = set_of({it::kLeatherBoots}), dyes = set_of("minecraft:dyes"),
                dye = with_component(shown(dyes), comp::kDye);
    expect_shown("leather_boots_dyed", Bytes{0} + all_of({shown(boots), dye}) + dyed_shown(dye, shown(boots)) + table, kMisc,
                 {boots, dyes});
    // ImbueRecipe: the bottle in the middle, of whichever potion
    const Bytes arrow = set_of({it::kArrow}), bottle = set_of({it::kLingeringPotion}), a = shown(arrow);
    expect_shown("tipped_arrow",
                 Bytes{1, 3, 3} + all_of({a, a, a, a, any_potion(shown(bottle)), a, a, a, a}) +
                     any_potion(stack_shown(it::kTippedArrow, 8)) + table,
                 kMisc, {arrow, arrow, arrow, arrow, bottle, arrow, arrow, arrow, arrow});
    // AbstractCookingRecipe: what goes in, any fuel, what comes out, where; how long, and what it is worth
    const auto cooked = [](const Bytes& in, u32 out, u32 where, u32 ticks, float experience) {
        return Bytes{2} + shown(in) + kAnyFuel + stack_shown(out, 1) + item_shown(where) + var(ticks) + be_float(experience);
    };
    const Bytes ore = set_of({it::kIronOre}), beef = set_of({it::kBeef});
    expect_shown("iron_ingot_from_smelting_iron_ore", cooked(ore, it::kIronIngot, it::kFurnace, 200, 0.7f), kFurnaceMisc, {ore});
    expect_shown("iron_ingot_from_blasting_iron_ore", cooked(ore, it::kIronIngot, it::kBlastFurnace, 200, 0.7f), kBlastMisc,
                 {ore});
    expect_shown("cooked_beef_from_smoking", cooked(beef, it::kCookedBeef, it::kSmoker, 200, 0.35f), kSmokerFood, {beef});
    expect_shown("cooked_beef_from_campfire_cooking", cooked(beef, it::kCookedBeef, it::kCampfire, 600, 0.35f), kCampfire,
                 {beef});
    // StonecutterRecipe
    const Bytes stone = set_of({it::kStone});
    expect_shown("stone_slab_from_stone_stonecutting",
                 Bytes{3} + shown(stone) + stack_shown(it::kStoneSlab, 2) + item_shown(it::kStonecutter), kCutter, {stone});
    // SmithingTransformRecipe, SmithingTrimRecipe
    const Bytes upgrade = set_of({it::kNetheriteUpgradeSmithingTemplate}), sword = set_of({it::kDiamondSword}),
                netherite = set_of("minecraft:netherite_tool_materials");
    expect_shown("netherite_sword_smithing",
                 Bytes{4} + shown(upgrade) + shown(sword) + shown(netherite) + stack_shown(it::kNetheriteSword, 1) +
                     item_shown(it::kSmithingTable),
                 kSmithing, {upgrade, sword, netherite});
    const Bytes coast = set_of({it::kCoastArmorTrimSmithingTemplate}), armor = set_of("minecraft:trimmable_armor"),
                materials = set_of("minecraft:trim_materials");
    expect_shown("coast_armor_trim_smithing_template_smithing_trim",
                 Bytes{4} + shown(coast) + shown(armor) + shown(materials) + trim_shown(shown(armor), shown(materials), 1) +
                     item_shown(it::kSmithingTable),
                 kSmithing, {coast, armor, materials});
}

// "display()" of a TransmuteRecipe that takes one to eight of its material: a display for each number, whose result - it names
// none - is each of what it may be made of, by one more than the material.
TEST(Recipes, OfSeveralDisplaysAreShownAsOneEach) {
    const rb::Recipe& r = row_of("map_cloning");
    ASSERT_EQ(r.displays, 8u);
    const Bytes maps = shown(set_of("minecraft:clonable_maps")), paper = shown(set_of({it::kMap}));
    for (u32 d = 0; d < 8; ++d) {
        const Bytes got = display_of(r.display + d);
        Bytes begins = Bytes{0} + var(d + 2) + maps;
        for (u32 k = 0; k <= d; ++k) begins = begins + paper;
        begins = begins + Bytes{10};  // SlotDisplay.Composite
        ASSERT_GT(got.size(), begins.size());
        EXPECT_EQ(Bytes(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(begins.size())), begins);
        const Bytes first = stack_shown(it::kFilledMap, d + 2);
        EXPECT_NE(std::search(got.begin(), got.end(), first.begin(), first.end()), got.end()) << d;
    }
}

// ---------------------------------------------------------------------------- what serves which ingredient

namespace {

u16 ingredient(std::string_view recipe, u32 which = 0) {
    const rb::Recipe& r = row_of(recipe);
    return item::placement_of(static_cast<RecipeTable>(r.table), r.row).ingredients[which];
}
Placement needing(std::initializer_list<u16> ingredients) {
    Placement p;
    for (const u16 i : ingredients) p.slots[p.slot_count++] = static_cast<i8>(p.count), p.ingredients[p.count++] = i;
    return p;
}
ItemStack with(u32 item_id, std::initializer_list<std::pair<u32, Bytes>> components, u32 count = 1) {
    item::PatchBuilder patch;
    for (const auto& [type, value] : components) patch.set(type, value);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(item_id, count, id);
}

}  // namespace

TEST(StackedItems, WhatIsWornEnchantedOrNamedIsNoIngredient) {
    EXPECT_TRUE(StackedItems::usable(ItemStack(it::kBow, 1)));
    EXPECT_FALSE(StackedItems::usable(with(it::kBow, {{comp::kDamage, {5}}})));
    EXPECT_FALSE(StackedItems::usable(with(it::kBow, {{comp::kEnchantments, {1, 0, 1}}})));
    EXPECT_FALSE(StackedItems::usable(with(it::kBow, {{comp::kCustomName, {8, 0, 1, 'b'}}})));
    EXPECT_TRUE(StackedItems::usable(with(it::kBow, {{comp::kRepairCost, {3}}})));  // (another component does not matter)
}

TEST(StackedItems, AnItemThatIsGivenAwayIsTakenBackWhereAnotherWillDo) {
    const u16 any_planks = ingredient("stick"), oak = ingredient("oak_slab");
    StackedItems have;
    have.account(it::kOakPlanks, 1);
    have.account(it::kBirchPlanks, 1);
    // The oak goes to the first, which any would do for: the second wants it, and the first gets the birch.
    u16 used[9] = {};
    EXPECT_TRUE(have.can_craft(needing({any_planks, oak}), 1, used));
    EXPECT_EQ(used[0], u32{it::kBirchPlanks});
    EXPECT_EQ(used[1], u32{it::kOakPlanks});
    EXPECT_FALSE(have.can_craft(needing({any_planks, oak, any_planks}), 1));
    EXPECT_FALSE(have.can_craft(needing({oak, oak}), 1));
    EXPECT_TRUE(have.can_craft(needing({any_planks, oak}), 1));  // (what a search took it has put back)
    EXPECT_FALSE(have.can_craft(Placement{}, 1));                // PlacementInfo.NOT_PLACEABLE
}

TEST(StackedItems, TheMostThatCanBeMadeIsOfOneItemForEachIngredient) {
    const u16 any_planks = ingredient("stick");
    const Placement stick = needing({any_planks, any_planks});
    StackedItems have;
    EXPECT_EQ(have.biggest(stick), 0);
    have.account(it::kOakPlanks, 7);
    EXPECT_EQ(have.biggest(stick), 3);
    have.account(it::kBirchPlanks, 5);
    EXPECT_EQ(have.biggest(stick), 5);  // five of each - not six of twelve: an ingredient is served by one item
    have.account(it::kOakPlanks, 6);
    EXPECT_EQ(have.biggest(stick), 6);  // thirteen of oak: six and six
}

// The worst there is: of every recipe with forty-five kinds of what it takes, a soul campfire's logs make the search the longest
// - 4809 steps for all that one click asks.
TEST(StackedItems, WhatAClickCostsHasABound) {
    const rb::Recipe& r = row_of("soul_campfire");
    const Placement p = item::placement_of(RecipeTable::kCrafting, r.row);
    StackedItems have;
    u32 kinds = 0;
    for (u32 i = 0; i < world::item_count() && kinds < StackedItems::kMost; ++i) {
        bool takes = false;
        for (u32 k = 0; k < p.count; ++k) takes |= item::accepts(p.ingredients[k], i);
        if (takes) have.account(i, 1 + (i * 7) % 64), ++kinds;
    }
    ASSERT_GE(kinds, 40u);
    u16 used[9];
    have.can_craft(p, 1);
    const i32 most = have.biggest(p);
    have.can_craft(p, most, used);
    have.can_craft(p, std::min(most, 16), used);
    EXPECT_GT(have.steps, 0u);
    EXPECT_LT(have.steps, 6000u);
}

TEST(PlaceRecipe, ASmallPatternLiesInTheMiddle) {
    const auto cells = [](u32 grid, u32 w, u32 h, u32 entries) {
        std::vector<u32> out;
        server::lay_out(grid, grid, w, h, entries, [&](u32 entry, u32 cell) {
            EXPECT_EQ(entry, out.size());
            out.push_back(cell);
        });
        return out;
    };
    using V = std::vector<u32>;
    EXPECT_EQ(cells(3, 1, 2, 2), (V{1, 4}));     // a stick's: the middle column, from the top
    EXPECT_EQ(cells(3, 3, 1, 3), (V{3, 4, 5}));  // bread's: the middle row
    EXPECT_EQ(cells(3, 1, 1, 1), (V{4}));
    EXPECT_EQ(cells(3, 2, 2, 4), (V{0, 1, 3, 4}));
    EXPECT_EQ(cells(3, 3, 3, 9), (V{0, 1, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(cells(2, 1, 2, 2), (V{0, 2}));  // (half of two is not less than one)
    EXPECT_EQ(cells(2, 1, 1, 1), (V{0}));
    EXPECT_EQ(cells(3, 3, 3, 2), (V{0, 1}));  // what has no pattern: cell by cell
    EXPECT_EQ(cells(1, 1, 1, 1), (V{0}));
}

// ---------------------------------------------------------------------------- a recipe laid into a menu

namespace {

struct Is {
    u32 item, count;
    bool operator==(const Is&) const = default;
};
void PrintTo(const Is& s, std::ostream* os) { *os << "item " << s.item << " x " << s.count; }
Is is(const ItemStack& s) { return {s.item(), s.count()}; }
const Is kNothing{0, 0};

struct Used {
    std::string recipe;
    std::vector<Is> items;
};
struct Fixture {
    Menu m;
    Effects fx;
    Furnace furnace;
    Containers c;
    bool creative = false;
    // The game behind the menu: which recipe may not be made.
    RecipeNumber forbidden = kNoRecipe;
    server::MenuWorld world{{this, nullptr}, [](void*, ItemStack&) {}, 0, &may};

    static bool may(void* game, u32, RecipeNumber recipe) { return recipe != static_cast<Fixture*>(game)->forbidden; }
    // What was made by which recipe, of what (Effect::kRecipeUsed and the stacks behind it) - each behind a statistic of its own.
    std::vector<Used> used() const {
        std::vector<Used> out;
        bool counted = false;
        for (usize i = 0; i < fx.size(); ++i) {
            counted |= fx[i].kind == Effect::kCrafted;
            if (fx[i].kind != Effect::kRecipeUsed) continue;
            EXPECT_TRUE(std::exchange(counted, false)) << "onCraftedBy comes first";
            Used u{std::string(server::recipe_id(fx[i].value)), {}};
            for (u32 k = 1; k <= fx[i].slot; ++k) {
                EXPECT_TRUE(i + k < fx.size() && fx[i + k].kind == Effect::kRecipeItem);
                u.items.push_back(is(fx[i + k].stack));
            }
            out.push_back(u);
        }
        return out;
    }
    Menu::Ctx cx() { return {creative, fx, c, 0, &world}; }
    void open_table() { m.open(Menu::Kind::kCrafting, 3); }
    void open_furnace() {
        c.furnace = &furnace;
        m.open(Menu::Kind::kFurnace, 2);
    }
    bool place(std::string_view name, bool all = false) {
        const rb::Recipe& r = row_of(name);
        return m.place_recipe(static_cast<RecipeTable>(r.table), r.row, all, cx());
    }
    // The slots 0 (the result) to 9 (or 4) of the crafting menu that is open.
    std::vector<Is> grid(u32 n = 10) {
        std::vector<Is> out;
        for (u32 k = 0; k < n; ++k) out.push_back(is(m.at(static_cast<i32>(k))));
        return out;
    }
    std::vector<Is> dropped() {
        std::vector<Is> out;
        for (const Effect& e : fx)
            if (e.kind == Effect::kDrop) out.push_back(is(e.stack));
        return out;
    }
    void fill(u32 item) {
        for (u32 i = 0; i < 36; ++i) m.inv.items[i] = ItemStack(item, 64);
    }
};

}  // namespace

TEST(PlaceRecipe, OneMoreWithEachClickAndNoMoreThanThereIs) {
    Fixture f;
    f.m.inv.items[9] = ItemStack(it::kOakPlanks, 5);
    f.open_table();
    const Is planks1{it::kOakPlanks, 1}, planks2{it::kOakPlanks, 2}, sticks{it::kStick, 4};
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(f.grid(),
              (std::vector<Is>{sticks, kNothing, planks1, kNothing, kNothing, planks1, kNothing, kNothing, kNothing, kNothing}));
    EXPECT_EQ(is(f.m.inv.items[9]), (Is{it::kOakPlanks, 3}));
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(f.grid(6), (std::vector<Is>{sticks, kNothing, planks2, kNothing, kNothing, planks2}));
    EXPECT_FALSE(f.place("stick"));  // five are two of each: nothing is done - and it is no ghost
    EXPECT_EQ(f.grid(6), (std::vector<Is>{sticks, kNothing, planks2, kNothing, kNothing, planks2}));
    u32 left = 0;
    for (const ItemStack& s : f.m.inv.items) left += s.count();
    EXPECT_EQ(left, 1u);
    EXPECT_GT(f.m.worked(), 0u);  // (and it is paid for)
}

TEST(PlaceRecipe, AllAtOnce) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 7);
    f.open_table();
    EXPECT_FALSE(f.place("stick", true));
    EXPECT_EQ(is(f.m.at(2)), (Is{it::kOakPlanks, 3}));
    EXPECT_EQ(is(f.m.at(5)), (Is{it::kOakPlanks, 3}));
    EXPECT_EQ(is(f.m.inv.items[0]), (Is{it::kOakPlanks, 1}));

    // ...but no more than a stack is of whichever of it stacks least: pearls, sixteen.
    Fixture g;
    for (u32 i = 0; i < 3; ++i) g.m.inv.items[i] = ItemStack(it::kEnderPearl, 16);
    g.m.inv.items[3] = ItemStack(it::kBlazePowder, 40);
    g.open_table();
    EXPECT_FALSE(g.place("ender_eye", true));
    EXPECT_EQ(g.grid(3), (std::vector<Is>{{it::kEnderEye, 1}, {it::kEnderPearl, 16}, {it::kBlazePowder, 16}}));
    EXPECT_EQ(is(g.m.inv.items[3]), (Is{it::kBlazePowder, 24}));
}

TEST(PlaceRecipe, WhatLiesInTheGridGoesBackFirst) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 2);
    f.m.inv.items[1] = ItemStack(it::kDirt, 60);
    f.open_table();
    f.m.at(1) = ItemStack(it::kDirt, 3);
    f.m.at(9) = ItemStack(it::kCobblestone, 1);
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(f.grid(), (std::vector<Is>{{it::kStick, 4},
                                         kNothing,
                                         {it::kOakPlanks, 1},
                                         kNothing,
                                         kNothing,
                                         {it::kOakPlanks, 1},
                                         kNothing,
                                         kNothing,
                                         kNothing,
                                         kNothing}));
    EXPECT_EQ(is(f.m.inv.items[1]), (Is{it::kDirt, 63}));
    EXPECT_EQ(is(f.m.inv.items[2]), (Is{it::kCobblestone, 1}));
    EXPECT_TRUE(f.dropped().empty());
}

TEST(PlaceRecipe, AGhostIsShownOfWhatThereIsNotEnoughFor) {
    Fixture f;
    f.m.inv.items[0] = with(it::kBow, {{comp::kDamage, {5}}});  // (a worn bow makes no dispenser)
    f.m.inv.items[1] = ItemStack(it::kCobblestone, 64);
    f.m.inv.items[2] = ItemStack(it::kRedstone, 64);
    f.open_table();
    f.m.at(1) = ItemStack(it::kDirt, 3);
    EXPECT_TRUE(f.place("dispenser"));
    EXPECT_EQ(f.grid(), std::vector<Is>(10, kNothing));  // the grid is emptied for it
    EXPECT_EQ(is(f.m.inv.items[3]), (Is{it::kDirt, 3}));
    f.m.inv.items[4] = ItemStack(it::kBow, 1);
    EXPECT_FALSE(f.place("dispenser"));
    EXPECT_EQ(is(f.m.at(0)), (Is{it::kDispenser, 1}));
    EXPECT_EQ(f.m.inv.items[0].item(), u32{it::kBow});  // the whole one was taken
}

TEST(PlaceRecipe, WhereThereIsNoRoomForWhatLiesInTheGridNothingIsDone) {
    Fixture f;
    f.fill(it::kOakPlanks);
    f.open_table();
    f.m.at(1) = ItemStack(it::kDirt, 3);
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(is(f.m.at(1)), (Is{it::kDirt, 3}));
    EXPECT_EQ(is(f.m.at(2)), kNothing);
    EXPECT_TRUE(f.dropped().empty());
    // Who has infinite materials is not asked: what has no room falls to the ground.
    f.creative = true;
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(is(f.m.at(1)), kNothing);
    EXPECT_EQ(is(f.m.at(2)), (Is{it::kOakPlanks, 1}));
    EXPECT_EQ(f.dropped(), (std::vector<Is>{{it::kDirt, 3}}));
}

TEST(PlaceRecipe, ThePlayersOwnGridTellsItsResultAsItIsFilled) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 2);
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(f.grid(5), (std::vector<Is>{{it::kStick, 4}, {it::kOakPlanks, 1}, kNothing, {it::kOakPlanks, 1}, kNothing}));
    // InventoryMenu.slotsChanged runs for every cell that is set: four emptied, two filled - of which the first alone, one
    // plank, makes a button.
    std::vector<Is> told;
    for (const Effect& e : f.fx)
        if (e.kind == Effect::kSetSlot) told.push_back(is(e.stack));
    EXPECT_EQ(told, (std::vector<Is>{kNothing, kNothing, kNothing, kNothing, {it::kOakButton, 1}, {it::kStick, 4}}));
}

TEST(PlaceRecipe, IntoAFurnace) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kIronOre, 10);
    f.furnace.items[Furnace::kInput] = ItemStack(it::kCobblestone, 5);
    f.furnace.items[Furnace::kFuel] = ItemStack(it::kCoal, 2);
    f.furnace.items[Furnace::kResult] = ItemStack(it::kStone, 3);
    f.open_furnace();
    EXPECT_FALSE(f.place("iron_ingot_from_smelting_iron_ore"));
    EXPECT_EQ(is(f.furnace.items[Furnace::kInput]), (Is{it::kIronOre, 1}));
    EXPECT_EQ(is(f.furnace.items[Furnace::kFuel]), (Is{it::kCoal, 2}));
    EXPECT_EQ(is(f.furnace.items[Furnace::kResult]), kNothing);  // (clearGrid: what is cooked goes back too)
    EXPECT_EQ(is(f.m.inv.items[1]), (Is{it::kCobblestone, 5}));
    EXPECT_EQ(is(f.m.inv.items[2]), (Is{it::kStone, 3}));
    EXPECT_FALSE(f.place("iron_ingot_from_smelting_iron_ore", true));
    EXPECT_EQ(is(f.furnace.items[Furnace::kInput]), (Is{it::kIronOre, 10}));
    EXPECT_TRUE(f.place("glass"));  // no sand
    EXPECT_EQ(is(f.furnace.items[Furnace::kInput]), kNothing);
}

// What no client's book shows in that menu.
TEST(PlaceRecipe, OfAnotherKindOfMenuDoesNothing) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 2);
    f.m.inv.items[1] = ItemStack(it::kIronOre, 2);
    EXPECT_FALSE(f.place("iron_ingot_from_smelting_iron_ore"));
    f.open_furnace();
    EXPECT_FALSE(f.place("stick"));
    EXPECT_FALSE(f.place("repair_item"));
    EXPECT_EQ(is(f.furnace.items[Furnace::kInput]), kNothing);
    EXPECT_EQ(is(f.m.inv.items[0]), (Is{it::kOakPlanks, 2}));
    EXPECT_EQ(is(f.m.inv.items[1]), (Is{it::kIronOre, 2}));
    // A furnace cooks: what a stonecutter cuts of the one stack it takes is no recipe of it (AbstractCookingRecipe).
    f.m.inv.items[2] = ItemStack(it::kStone, 4);
    EXPECT_FALSE(f.place("stone_slab_from_stone_stonecutting"));
    EXPECT_EQ(is(f.furnace.items[Furnace::kInput]), kNothing);
    EXPECT_EQ(is(f.m.inv.items[2]), (Is{it::kStone, 4}));
    Fixture g;
    g.m.open(Menu::Kind::kStonecutter, 4);
    EXPECT_FALSE(g.m.has_book());
}

// ---------------------------------------------------------------------------- which recipe it was

TEST(RecipeUsed, IsSaidOnceForEachThatIsTakenBeforeAnythingIsUsedUp) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 4);
    f.open_table();
    EXPECT_FALSE(f.place("stick", true));
    EXPECT_TRUE(f.used().empty());
    EXPECT_TRUE(f.m.click(0, 0, C::kPickup, f.cx()));
    ASSERT_EQ(f.used().size(), 1u);
    EXPECT_EQ(f.used()[0].recipe, "minecraft:stick");
    std::vector<Is> grid(9, kNothing);
    grid[1] = grid[4] = {it::kOakPlanks, 2};
    EXPECT_EQ(f.used()[0].items, grid);
    EXPECT_TRUE(f.m.click(0, 0, C::kQuickMove, f.cx()));  // the other one, by a shift-click
    ASSERT_EQ(f.used().size(), 2u);
    grid[1] = grid[4] = {it::kOakPlanks, 1};
    EXPECT_EQ(f.used()[1].items, grid);
}

TEST(RecipeUsed, OfAStonecutterAndASmithingTable) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kStone, 2);
    f.m.open(Menu::Kind::kStonecutter, 4);
    EXPECT_TRUE(f.m.click(29, 0, C::kQuickMove, f.cx()));  // (the hotbar's first: with an input that is new nothing is chosen)
    EXPECT_TRUE(f.m.button(0, f.cx()));
    EXPECT_TRUE(f.m.click(1, 0, C::kPickup, f.cx()));
    ASSERT_EQ(f.used().size(), 1u);
    const u32 row = item::stonecut_recipe(ItemStack(it::kStone, 1), 0);
    EXPECT_EQ(f.used()[0].recipe, server::recipe_id(server::recipe_number(RecipeTable::kStonecutting, row)));
    EXPECT_EQ(f.used()[0].items, (std::vector<Is>{{it::kStone, 2}}));

    Fixture g;
    g.m.inv.items[0] = ItemStack(it::kNetheriteUpgradeSmithingTemplate, 1);
    g.m.inv.items[1] = ItemStack(it::kDiamondSword, 1);
    g.m.inv.items[2] = ItemStack(it::kNetheriteIngot, 1);
    g.m.open(Menu::Kind::kSmithing, 5);
    for (i32 slot = 31; slot < 34; ++slot) EXPECT_TRUE(g.m.click(slot, 0, C::kQuickMove, g.cx()));  // (the hotbar's first three)
    ASSERT_EQ(is(g.m.at(3)), (Is{it::kNetheriteSword, 1}));
    EXPECT_TRUE(g.m.click(3, 0, C::kPickup, g.cx()));
    ASSERT_EQ(g.used().size(), 1u);
    EXPECT_EQ(g.used()[0].recipe, "minecraft:netherite_sword_smithing");
    EXPECT_EQ(g.used()[0].items,
              (std::vector<Is>{{it::kNetheriteUpgradeSmithingTemplate, 1}, {it::kDiamondSword, 1}, {it::kNetheriteIngot, 1}}));
}

// RecipeCraftingHolder.setRecipeUsed: what may not be made makes nothing.
TEST(RecipeUsed, WhatMayNotBeMadeHasNoResult) {
    Fixture f;
    f.forbidden = server::find_recipe("minecraft:stick");
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 4);
    f.open_table();
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(is(f.m.at(0)), kNothing);
    EXPECT_EQ(is(f.m.at(2)), (Is{it::kOakPlanks, 1}));
    f.forbidden = kNoRecipe;
    EXPECT_FALSE(f.place("stick"));
    EXPECT_EQ(is(f.m.at(0)), (Is{it::kStick, 4}));
}

TEST(RecipeUsed, AHintIsAskedFirstAndIsNoMoreThanAHint) {
    const ItemStack planks[4] = {ItemStack(it::kOakPlanks, 1), {}, ItemStack(it::kOakPlanks, 1), {}};
    u32 row = item::kNoRecipe;
    EXPECT_EQ(item::craft(planks, 2, 2, nullptr, &row, row_of("stick").row).item(), u32{it::kStick});
    EXPECT_EQ(row, row_of("stick").row);
    EXPECT_EQ(item::craft(planks, 2, 2, nullptr, &row, row_of("torch").row).item(), u32{it::kStick});
    EXPECT_EQ(row, row_of("stick").row);
    EXPECT_TRUE(item::crafts(row, planks, 2, 2));
    EXPECT_FALSE(item::crafts(row_of("torch").row, planks, 2, 2));
    EXPECT_FALSE(item::crafts(item::kNoRecipe, planks, 2, 2));
}

// ---------------------------------------------------------------------------- the book

TEST(RecipeBook, KeepsWhatItKnowsAndHowItWasLeft) {
    RecipeBook book;
    base::ByteBuf out;
    book.save(out);
    EXPECT_EQ(out.len, 0u);  // a new player's is nothing
    const RecipeNumber last = static_cast<RecipeNumber>(server::recipe_count() - 1);
    for (const RecipeNumber n : {RecipeNumber{0}, RecipeNumber{63}, RecipeNumber{64}, last}) book.add(n);
    book.seen(63);
    book.set(RecipeBook::kCrafting, true, false);
    book.set(RecipeBook::kSmoker, true, true);
    book.set(RecipeBook::kSmoker, false, true);
    EXPECT_EQ(book.settings(), 0b10'00'00'01);
    book.save(out);
    // The version, the settings, four recipes, three of them highlighted: those first, each by the 64 bits of FNV-1a over its
    // name.
    ASSERT_EQ(out.len, 2u + 4 + 4 + 4 * 8);
    EXPECT_EQ((Bytes(out.data, out.data + 10)), (Bytes{2, 0b10'00'00'01, 0, 0, 0, 4, 0, 0, 0, 3}));
    ASSERT_EQ(server::recipe_id(0), "minecraft:acacia_boat");
    EXPECT_EQ((Bytes(out.data + 10, out.data + 18)), (Bytes{0xE3, 0x1C, 0x4B, 0xAB, 0x04, 0x0F, 0x5C, 0x7F}));

    RecipeBook back;
    ASSERT_TRUE(back.load({out.data, out.len}));
    std::vector<u32> known;
    back.each_known([&](RecipeNumber n) { known.push_back(n); });
    EXPECT_EQ(known, (std::vector<u32>{0, 63, 64, last}));
    EXPECT_TRUE(back.highlighted(0) && !back.highlighted(63) && back.highlighted(64) && back.highlighted(last));
    EXPECT_EQ(back.settings(), book.settings());

    // What it cannot read leaves it new.
    const Bytes good(out.data, out.data + out.len);
    const auto refused = [&](Bytes bytes) {
        RecipeBook b;
        b.add(5);
        return !b.load(bytes) && !b.knows(5) && !b.knows(0) && b.settings() == 0;
    };
    Bytes bad = good;
    bad[0] = 3;  // a version that is not there yet
    EXPECT_TRUE(refused(bad));
    bad = good, bad[9] = 5;  // more that are highlighted than there are
    EXPECT_TRUE(refused(bad));
    bad = good, bad[2] = 0x80;  // more than there are bytes for
    EXPECT_TRUE(refused(bad));
    EXPECT_TRUE(refused(Bytes(good.begin(), good.end() - 1)));
    EXPECT_TRUE(refused(good + Bytes{0}));
    // One of a name that there is no recipe of is left out, and the rest is there.
    bad = good, bad[10] ^= 1;
    RecipeBook less;
    ASSERT_TRUE(less.load(bad));
    EXPECT_TRUE(!less.knows(0) && less.knows(63) && less.highlighted(64) && less.knows(last));
    EXPECT_TRUE(back.load({}));
    EXPECT_FALSE(back.knows(0));

    back.add(64), back.remove(64);
    EXPECT_FALSE(back.knows(64) || back.highlighted(64));
}

// Until 2026-12-27: the version (1), the settings, how many recipes the jar has (2042), then a bit for each that is known, and
// for each that is highlighted - 32 words each, the highest byte of a word first. Only 26.3 wrote it: which is which goes by its
// jar.
TEST(RecipeBook, ReadsTheOldFormOnce) {
    Bytes old{1, 0b01, 0x07, 0xFA};
    old.resize(4 + 2 * 32 * 8);
    const auto put = [&](u32 set, u32 n) { old[4 + set * 256 + n / 64 * 8 + 7 - n % 64 / 8] |= static_cast<u8>(1 << n % 8); };
    for (const u32 n : {0u, 64u, 140u, 1000u, 2041u}) put(0, n);
    put(1, 64);
    RecipeBook book;
    ASSERT_TRUE(book.load(old));
    std::vector<std::string_view> known;
    book.each_known([&](RecipeNumber n) { known.push_back(server::recipe_id(n)); });
    EXPECT_EQ(known,
              (std::vector<std::string_view>{"minecraft:acacia_boat", "minecraft:birch_stairs",
                                             "minecraft:brewing/lingering_potion_awkward_magma_cream",
                                             "minecraft:gray_dye_from_closed_eyeblossom", "minecraft:yellow_wool_stairs"}));
    EXPECT_TRUE(!book.highlighted(0) && book.highlighted(64) && book.settings() == 0b01);
    base::ByteBuf out;
    book.save(out);
    EXPECT_EQ(out.data[0], 2);

    const auto refused = [&](const Bytes& bytes) {
        RecipeBook b;
        return !b.load(bytes) && !b.knows(0) && b.settings() == 0;
    };
    Bytes bad = old;
    bad[3] ^= 1;  // the recipes of another data version
    EXPECT_TRUE(refused(bad));
    EXPECT_TRUE(refused(Bytes(old.begin(), old.end() - 1)));
    bad = old, bad[4 + 31 * 8] |= 0x80;  // a recipe behind the last
    EXPECT_TRUE(refused(bad));
    bad = old, bad[4 + 256 + 7] |= 2;  // one that is highlighted and not known
    EXPECT_TRUE(refused(bad));
}

// ---------------------------------------------------------------------------- the packets

namespace {

template <class P>
Bytes body_of(u32 id, const P& packet) {
    base::ByteBuf buf;
    write_packet(buf, kNoCompression, packet);
    std::span<const u8> frame;
    u32 used = 0;
    EXPECT_EQ(frame_split(buf.data, buf.data + buf.len, kMaxFrame, frame, used), FrameStatus::Ok);
    EXPECT_EQ(used, buf.len);
    Reader r(frame);
    EXPECT_EQ(r.varint(), id);
    return {r.p, r.end};
}

}  // namespace

TEST(RecipePackets, AsAClientReadsThem) {
    const Bytes one{0xAA, 0xBB}, two{0xCC};
    const cb::RecipeBookAdd::Entry entries[] = {{one, cb::RecipeBookAdd::kNotification | cb::RecipeBookAdd::kHighlight},
                                                {two, 0}};
    EXPECT_EQ(body_of(ids::play::cb::kRecipeBookAdd, cb::RecipeBookAdd{entries, false}), (Bytes{2, 0xAA, 0xBB, 3, 0xCC, 0, 0}));
    EXPECT_EQ(body_of(ids::play::cb::kRecipeBookAdd, cb::RecipeBookAdd{{}, true}), (Bytes{0, 1}));
    const u32 displays[] = {5, 300};
    EXPECT_EQ(body_of(ids::play::cb::kRecipeBookRemove, cb::RecipeBookRemove{displays}), (Bytes{2, 5, 0xAC, 0x02}));
    // RecipeBookSettings: crafting, furnace, blast furnace, smoker; each: open, filtering
    EXPECT_EQ(body_of(ids::play::cb::kRecipeBookSettings, cb::RecipeBookSettings{0b10'00'01'11}),
              (Bytes{1, 1, 1, 0, 0, 0, 0, 1}));
    EXPECT_EQ(body_of(ids::play::cb::kPlaceGhostRecipe, cb::PlaceGhostRecipe{7, one}), (Bytes{7, 0xAA, 0xBB}));
}

// What several are told is made once: the first is sent a long one as it is - nobody else may want it -, the second has it
// deflated and kept, and from then on it is a copy. All three read the same.
TEST(BookFrames, AreMadeOnceForWhoeverWantsTheVerySame) {
    using What = server::BookFrames::What;
    constexpr i32 kThreshold = 256;
    server::RecipeSet all, less;
    for (const RecipeNumber n : server::learnable_recipes()) all.put(n);
    less = all, less.drop(server::find_recipe("minecraft:stick"));
    server::BookFrames frames;
    const auto sent = [&](What what, const server::RecipeSet& recipes, const server::RecipeSet& as_new, bool stored) {
        base::ByteBuf out;
        frames.write(out, kThreshold, what, recipes, as_new);
        std::span<const u8> frame, body;
        u32 used = 0;
        EXPECT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, frame, used), FrameStatus::Ok);
        EXPECT_EQ(used, out.len);
        EXPECT_EQ(frame[0] == 0, stored);
        EXPECT_TRUE(frame_inflate(frame, kThreshold, body));
        return Bytes(body.begin(), body.end());
    };
    // ...as the packet says it: how many, each with its flags, and whether it takes the place of all.
    Bytes expected = var(ids::play::cb::kRecipeBookAdd) + var(rb::kDisplayCount);
    for (u32 d = 0; d < rb::kDisplayCount; ++d) expected = expected + entry_of(d) + Bytes{2};
    expected = expected + Bytes{1};
    EXPECT_EQ(sent(What::kAll, all, all, true), expected);
    EXPECT_EQ(frames.deflated, 0u);
    EXPECT_EQ(sent(What::kAll, all, all, false), expected);
    EXPECT_EQ(sent(What::kAll, all, all, false), expected);
    EXPECT_EQ(frames.deflated, 1u);
    // Another book by one recipe, one that is new to nobody, and what is given are other packets.
    EXPECT_NE(sent(What::kAll, less, less, true), expected);
    EXPECT_NE(sent(What::kAll, all, {}, true), expected);
    const Bytes given = sent(What::kMore, all, {}, true);
    EXPECT_EQ(given.size(), expected.size());
    EXPECT_EQ(given.back(), 0);
    EXPECT_EQ(frames.deflated, 1u);
    // What is taken away is short, and deflated at once.
    Bytes removed = var(ids::play::cb::kRecipeBookRemove) + var(rb::kDisplayCount);
    for (u32 d = 0; d < rb::kDisplayCount; ++d) removed = removed + var(d);
    EXPECT_EQ(sent(What::kLess, all, {}, false), removed);
    EXPECT_EQ(sent(What::kLess, all, {}, false), removed);
    EXPECT_EQ(frames.deflated, 2u);
    // As many others as are kept, and the first is forgotten: wanted once more, it is as if it were for the first time.
    for (u32 k = 0; k < server::BookFrames::kMost; ++k) {
        server::RecipeSet other = all;
        other.drop(server::learnable_recipes()[k]);
        sent(What::kAll, other, {}, true);
    }
    EXPECT_EQ(sent(What::kAll, all, all, true), expected);
}

TEST(RecipePackets, OfAClient) {
    const Bytes settings{3, 1, 0};
    Reader r(settings);
    const auto s = sb::RecipeBookChangeSettings::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_TRUE(s.book == 3 && s.open && !s.filtering);
    const Bytes beyond{4, 1, 0};  // RecipeBookType has four
    Reader b(beyond);
    sb::RecipeBookChangeSettings::decode(b);
    EXPECT_FALSE(b.done());
    const Bytes seen{0xAC, 0x02};
    Reader q(seen);
    EXPECT_EQ(sb::RecipeBookSeenRecipe::decode(q).recipe, 300u);
    EXPECT_TRUE(q.done());
}
