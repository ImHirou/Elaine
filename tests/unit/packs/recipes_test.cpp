// SPDX-License-Identifier: GPL-3.0-or-later
// The recipes of data packs (server/packs/read/recipes.cpp): of the jar's files the reader makes the program's own tables, to the
// byte; a pack's recipe of each serializer makes what its class in the jar makes; what is wrong is named and what cannot be told
// is refused; and a player's book goes along when the recipes are others.
//
// What a client is sent of a display is written out by hand, from the STREAM_CODECs of 26.3 (tests/unit/records/recipes_test.cpp
// has the jar's own).
#include <algorithm>
#include <bit>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "item/codec.hpp"
#include "item/recipe_tables.hpp"
#include "item/stations.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/packets.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/items/inventory.hpp"
#include "server/packs/library.hpp"
#include "server/packs/read/readers.hpp"
#include "server/records/recipe_book.hpp"

#include PROTO_GEN_BLOBS_HPP
#include PROTO_GEN_ITEMS_HPP

using namespace pack_numbers;
using item::ItemStack;
using item::Recipes;
using item::RecipeTable;
using server::kNoRecipe;
using server::RecipeBook;
using server::RecipeNumber;
using server::Renumbering;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace rc = proto::gen::recipe;
namespace rb = proto::gen::recipe_book;

namespace {

using Bytes = std::vector<u8>;

struct PackRecipes : PackNumbers {
    ~PackRecipes() override { item::use_recipes(nullptr); }

    std::vector<Problems::Wrong> wrong;
    const proto::Tags* tags = nullptr;

    // The part of these packs, and what was wrong with them. Null: no pack says anything of recipes.
    std::shared_ptr<const Recipes> read(const Strings& packs, const Library* last = nullptr) {
        const Resources files = laid(packs);
        const Numbers numbers;
        Problems problems(files);
        Library out;
        read_recipes(Reading{files, numbers, problems, {}, last, tags}, out);
        wrong = problems.all();
        return out.recipes;
    }
    // ...of one pack, by which this thread goes from here on.
    void go_by(const Strings& files, const std::string& filter = {}) {
        put("a", files, filter);
        part = read({"a"});
        ASSERT_TRUE(part);
        for (const auto& w : wrong) ADD_FAILURE() << w.id << ": " << w.what;
        item::use_recipes(part.get());
    }
    std::shared_ptr<const Recipes> part;
};

std::string recipe(const std::string& name, const std::string& type, const std::string& rest) {
    return "x/recipe/" + name + ".json={\"type\":\"" + type + "\"," + rest + "}";
}

struct Grid {
    ItemStack cell[9];
    Grid(std::initializer_list<ItemStack> of) { std::copy(of.begin(), of.end(), cell); }
};
ItemStack crafted(const Grid& g, std::string* by = nullptr) {
    u32 row = item::kNoRecipe;
    ItemStack made = item::craft(g.cell, 3, 3, nullptr, &row);
    if (by)
        *by = row == item::kNoRecipe ? "" : std::string(server::recipe_id(server::recipe_number(RecipeTable::kCrafting, row)));
    return made;
}
ItemStack one(u32 item) { return ItemStack(item, 1); }
// A stack with one component, in its wire form.
ItemStack with(u32 item, u32 count, u32 type, const Bytes& value) {
    item::PatchBuilder patch(0);
    patch.set(type, value);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(item, count, id);
}
Bytes value_of(const ItemStack& s, u32 type) {
    const item::Patches::Found f = item::effective(s, type);
    return f.state == item::Patches::State::kSet ? Bytes(f.value.begin(), f.value.end()) : Bytes{};
}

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
Bytes shown(u32 item) { return Bytes{6, 2} + var(item); }  // TagSlotDisplay of a list of one
Bytes stack_shown(u32 item, u32 count, const Bytes& patch = {0, 0}) { return Bytes{5} + var(item) + var(count) + patch; }
Bytes item_shown(u32 item) { return Bytes{4} + var(item); }
Bytes display_of(const Recipes& t, const rb::Recipe& r, u32 which = 0) {
    const rb::Display& d = t.displays[r.display + which];
    const auto bytes = t.display_bytes.subspan(d.at + d.shown_at, d.shown_size);
    return {bytes.begin(), bytes.end()};
}
Bytes behind_of(const Recipes& t, const rb::Recipe& r) {  // the group, the category, what it takes
    const rb::Display& d = t.displays[r.display];
    const auto bytes = t.display_bytes.subspan(d.at, d.size).subspan(d.shown_at + d.shown_size);
    return {bytes.begin(), bytes.end()};
}

}  // namespace

// ---------------------------------------------------------------------------- the oracle

TEST(PackRecipesOracle, OfTheJarsFilesAreTheProgramsOwn) {
    oracle::Jar jar;
    Library made;
    read_recipes(jar.reading(), made);
    ASSERT_TRUE(made.recipes);
    const Recipes &got = *made.recipes, &own = Recipes::the_jars();

    std::vector<std::string_view> ids;
    for (const rb::Recipe& r : own.all) ids.push_back(r.id);
    EXPECT_TRUE(oracle::same_rows(got.all, own.all, ids));
    const auto named = [&](RecipeTable table) {
        std::vector<std::string_view> names;
        for (const u16 n : own.numbers[static_cast<u32>(table)]) names.push_back(ids[n]);
        return names;
    };
    EXPECT_TRUE(oracle::same_rows(got.crafting, own.crafting, named(RecipeTable::kCrafting)));
    EXPECT_TRUE(oracle::same_rows(got.cooking, own.cooking, named(RecipeTable::kCooking)));
    EXPECT_TRUE(oracle::same_rows(got.stonecutting, own.stonecutting, named(RecipeTable::kStonecutting)));
    EXPECT_TRUE(oracle::same_rows(got.smithing, own.smithing, named(RecipeTable::kSmithing)));
    EXPECT_TRUE(oracle::same_rows(got.brewing, own.brewing));
    for (u32 t = 0; t < Recipes::kTables; ++t) EXPECT_TRUE(std::ranges::equal(got.numbers[t], own.numbers[t])) << t;
    // (The program's own has some behind them that are no recipe's: the tags that the loom and the cartography table ask for.)
    ASSERT_LE(got.ingredient_first.size(), own.ingredient_first.size());
    for (u32 i = 0; i + 1 < got.ingredient_first.size(); ++i)
        ASSERT_TRUE(std::ranges::equal(got.items_of(i), own.items_of(i))) << "ingredient " << i;
    EXPECT_TRUE(oracle::same_rows(got.patch_first, own.patch_first));
    EXPECT_TRUE(std::ranges::equal(got.patch_bytes, own.patch_bytes));
    // What a client is told: each display with its number, and update_recipes.
    EXPECT_TRUE(oracle::same_rows(got.displays, own.displays));
    EXPECT_TRUE(std::ranges::equal(got.display_bytes, own.display_bytes));
    EXPECT_TRUE(std::ranges::equal(got.told, proto::gen::kUpdateRecipesBlob));
    // ...and every recipe has the number the generated tables know it by.
    for (u32 n = 0; n < own.all.size(); ++n) ASSERT_TRUE(got.of_the_jar[n] == n && got.in_the_jar[n] == n) << ids[n];
    EXPECT_TRUE(got.tests.empty());
}

TEST_F(PackRecipes, WithoutAnyThereIsNothingToMake) {
    put("a", {"x/enchantment/other.json"});
    EXPECT_FALSE(read({"a"}));
}

// ---------------------------------------------------------------------------- what they make

TEST_F(PackRecipes, AShapedOneAsItIsLaidOrMirrored) {
    go_by({recipe("shaped", "crafting_shaped",
                  R"("pattern":["   "," ab"],"key":{"a":"dirt","b":["stone","minecraft:granite"]},"category":"equipment",)"
                  R"("group":"boat","show_notification":false,)"
                  R"("result":{"id":"diamond","count":3,"components":{"minecraft:max_stack_size":16}})")});
    EXPECT_EQ(part->all.size(), 2108u);
    std::string by;
    const ItemStack made = crafted({one(it::kDirt), one(it::kStone)}, &by);
    EXPECT_EQ(by, "x:shaped");
    EXPECT_TRUE(item::matches(made, with(it::kDiamond, 3, comp::kMaxStackSize, {16})));
    EXPECT_TRUE(item::matches(made, crafted({{}, {}, {}, {}, one(it::kGranite), one(it::kDirt)})));  // mirrored, elsewhere
    EXPECT_TRUE(crafted({one(it::kDirt), one(it::kDirt)}).empty());
    EXPECT_TRUE(crafted({one(it::kDirt), {}, {}, one(it::kStone)}).empty());

    const rb::Recipe& r = part->all[server::find_recipe("x:shaped")];
    EXPECT_EQ(r.flags, 0u);  // no toast
    const Bytes stones = Bytes{6, 3} + var(it::kStone) + var(it::kGranite);
    EXPECT_EQ(display_of(*part, r), Bytes({1, 2, 1, 2}) + shown(it::kDirt) + stones +
                                        stack_shown(it::kDiamond, 3, Bytes{1, 0} + var(comp::kMaxStackSize) + Bytes{16}) +
                                        item_shown(it::kCraftingTable));
    // Of the group that the jar's boats are of, which is the first there is: 0, and one. Equipment. What it takes: two.
    EXPECT_EQ(behind_of(*part, r), Bytes({1, 2, 1, 2, 2}) + var(it::kDirt) + Bytes{3} + var(it::kStone) + var(it::kGranite));
}

// RecipeMap.create: the first that matches, in the order of the files' names - a pack's among the jar's.
TEST_F(PackRecipes, AreTriedInTheOrderOfTheirNames) {
    const std::string sticks = R"("pattern":["p","p"],"key":{"p":"#planks"},"result":"emerald")";
    go_by({recipe("rick/ahead", "crafting_shaped", sticks)});
    std::string by;
    const Grid planks{one(it::kOakPlanks), {}, {}, one(it::kOakPlanks)};
    EXPECT_EQ(crafted(planks, &by).item(), it::kEmerald);
    EXPECT_EQ(by, "x:rick/ahead");
    go_by({recipe("tick", "crafting_shaped", sticks)});
    EXPECT_EQ(crafted(planks, &by).item(), it::kStick);
    EXPECT_EQ(by, "minecraft:stick");
    // A number is its place among all: the display's as well.
    const RecipeNumber mine = server::find_recipe("x:tick"), stick = server::find_recipe("minecraft:stick");
    EXPECT_EQ(server::recipe_id(static_cast<RecipeNumber>(mine - 1)).substr(0, 10), "minecraft:");
    EXPECT_GT(mine, stick);
    EXPECT_EQ(server::recipe_of_display(part->all[mine].display), mine);
    EXPECT_EQ(server::recipe_of_display(static_cast<u32>(part->displays.size())), kNoRecipe);
    // By the place it has among the jar's own, by which the generated tables know it.
    const RecipeNumber torch = server::find_recipe("minecraft:torch");
    EXPECT_EQ(server::recipe_of_the_jar(server::place_in_the_jar(torch)), torch);
    EXPECT_EQ(server::place_in_the_jar(torch) + 1, torch);
    EXPECT_EQ(server::place_in_the_jar(mine), kNoRecipe);
}

TEST_F(PackRecipes, OneOfTheJarsIsAnotherOrGone) {
    go_by({"minecraft/recipe/stick.json={\"type\":\"crafting_shapeless\",\"ingredients\":[\"dirt\"],\"result\":\"stick\"}"},
          "recipe/torch.json");
    EXPECT_EQ(part->all.size(), 2106u);
    EXPECT_TRUE(crafted({one(it::kOakPlanks), {}, {}, one(it::kOakPlanks)}).empty());
    EXPECT_EQ(crafted({one(it::kDirt)}).item(), it::kStick);
    EXPECT_TRUE(crafted({one(it::kCoal), {}, {}, one(it::kStick)}).empty());
    EXPECT_EQ(server::find_recipe("minecraft:torch"), kNoRecipe);
    const u32 torch = item::recipe_names(Recipes::the_jars()).find(Recipes::the_jars(), "minecraft:torch");
    EXPECT_EQ(server::recipe_of_the_jar(torch), kNoRecipe);
}

TEST_F(PackRecipes, WhatHasTheComponentsOfItsInput) {
    go_by(
        {recipe(
             "transmute", "crafting_transmute",
             R"("input":["bow","crossbow"],"material":"dirt","material_count":{"min":2,"max":3},"add_material_count_to_result":true,)"
             R"("result":{"count":2,"components":{"minecraft:max_stack_size":5,"!minecraft:max_damage":{}}})"),
         recipe("dye", "crafting_dye", R"("target":"cobblestone","dye":"#dyes","result":{"id":"leather_boots"})"),
         recipe("smith", "smithing_transform", R"("base":"stone_sword","result":{"id":"stick","count":2})")});
    // TransmuteRecipe: an item of its own is the input's; the recipe's components over the input's
    const ItemStack bow = with(it::kBow, 1, comp::kRepairCost, {7});
    const ItemStack made = crafted({bow, one(it::kDirt), one(it::kDirt)});
    EXPECT_EQ(made.item(), it::kBow);
    EXPECT_EQ(made.count(), 4u);
    EXPECT_EQ(value_of(made, comp::kRepairCost), Bytes{7});
    EXPECT_EQ(value_of(made, comp::kMaxStackSize), Bytes{5});
    EXPECT_EQ(crafted({one(it::kCrossbow), one(it::kDirt), one(it::kDirt), one(it::kDirt)}).count(), 5u);
    EXPECT_TRUE(crafted({bow, one(it::kDirt)}).empty());  // of one there is no recipe
    // display: one for each number of the material, the first with one slot of it, however many it stands for
    const rb::Recipe& r = part->all[server::find_recipe("x:transmute")];
    ASSERT_EQ(r.displays, 2u);
    const Bytes patch = Bytes{1, 1} + var(comp::kMaxStackSize) + Bytes{5} + var(comp::kMaxDamage);
    const Bytes input = Bytes{6, 3} + var(it::kBow) + var(it::kCrossbow), dirt = shown(it::kDirt);
    EXPECT_EQ(display_of(*part, r, 0), Bytes({0, 2}) + input + dirt + Bytes({10, 2}) + stack_shown(it::kBow, 4, patch) +
                                           stack_shown(it::kCrossbow, 4, patch) + item_shown(it::kCraftingTable));
    EXPECT_EQ(display_of(*part, r, 1), Bytes({0, 3}) + input + dirt + dirt + Bytes({10, 2}) + stack_shown(it::kBow, 5, patch) +
                                           stack_shown(it::kCrossbow, 5, patch) + item_shown(it::kCraftingTable));
    // DyeRecipe: whatever it is made of, dyed
    EXPECT_FALSE(value_of(crafted({one(it::kCobblestone), one(it::kRedDye)}), comp::kDyedColor).empty());
    // SmithingTransformRecipe without a template and an addition: their slots are to be empty
    u32 row = item::kNoRecipe;
    const ItemStack sword = with(it::kStoneSword, 1, comp::kRepairCost, {3});
    const ItemStack forged = item::smith({}, sword, {}, &row);
    EXPECT_EQ(server::recipe_id(server::recipe_number(RecipeTable::kSmithing, row)), "x:smith");
    EXPECT_TRUE(forged.item() == it::kStick && forged.count() == 2 && value_of(forged, comp::kRepairCost) == Bytes{3});
    EXPECT_TRUE(item::smith(one(it::kStick), sword, {}).empty());
    EXPECT_TRUE(item::smithing_slot_takes(1, sword));
}

TEST_F(PackRecipes, TheOnesThatWorkTheirResultOut) {
    const std::string count3 = R"({"id":"brick","count":3})";
    go_by(
        {recipe("imbue", "crafting_imbue", R"("source":"dirt","material":"stone","result":)" + count3),
         recipe("pot", "crafting_decorated_pot",
                R"("back":"sand","left":"sand","right":"gravel","front":"sand","result":)" + count3),
         recipe(
             "rocket", "crafting_special_firework_rocket",
             R"("shell":"dirt","fuel":"sand","star":"gravel","result":{"id":"brick","components":{"minecraft:fireworks":{"flight_duration":9}}})"),
         // (Two shapes take gold nuggets: the first in the file has them.)
         recipe(
             "star", "crafting_special_firework_star",
             R"("shapes":{"burst":["gold_nugget","flint"],"star":["gold_nugget","clay_ball"]},"trail":"apple","twinkle":"bone",)"
             R"("fuel":"sand","dye":"#dyes","result":"brick")"),
         recipe("fade", "crafting_special_firework_star_fade", R"("target":"brick","dye":"#dyes","result":"nether_brick")"),
         recipe("banner", "crafting_special_bannerduplicate", R"("banner":"#banners","result":"brick")"),
         recipe("shield", "crafting_special_shielddecoration", R"("banner":"#banners","target":"stick","result":"brick")"),
         recipe("book", "crafting_special_bookcloning",
                R"("source":"written_book","material":"dirt","allowed_generations":2,"result":"written_book")"),
         recipe("map", "crafting_special_mapextending", R"("map":"filled_map","material":"dirt","result":{})")});
    const ItemStack s = one(it::kStone), d = one(it::kDirt), sand = one(it::kSand), dye = one(it::kRedDye);
    // ImbueRecipe: the source amid eight; what it holds is what the source holds - dirt nothing
    const ItemStack imbued = crafted({s, s, s, s, d, s, s, s, s});
    EXPECT_TRUE(imbued.item() == it::kBrick && imbued.count() == 3 && !imbued.has_patch());
    const ItemStack potion = with(it::kDirt, 1, comp::kPotionContents, {1, 5, 0, 0, 0});
    EXPECT_EQ(value_of(crafted({s, s, s, s, potion, s, s, s, s}), comp::kPotionContents), (Bytes{1, 5, 0, 0, 0}));
    // DecoratedPotRecipe: back, left, right, front
    const ItemStack pot = crafted({{}, sand, {}, sand, {}, one(it::kGravel), {}, sand});
    EXPECT_EQ(pot.count(), 3u);
    const auto side = [](u32 item) { return Bytes{1} + var(item) + Bytes{1, 0, 0}; };
    EXPECT_EQ(value_of(pot, comp::kPotDecorations), side(it::kSand) + side(it::kSand) + side(it::kGravel) + side(it::kSand));
    EXPECT_TRUE(crafted({{}, sand, {}, one(it::kGravel), {}, sand, {}, sand}).empty());
    // FireworkRocketRecipe: "this.result.apply(components)" - what the recipe says itself lies over what was worked out
    EXPECT_EQ(value_of(crafted({d, sand}), comp::kFireworks), (Bytes{9, 0}));
    // FireworkStarRecipe: gold nuggets are a burst (4), clay is a star (2)
    const auto shape = [&](u32 item) { return value_of(crafted({sand, dye, one(item)}), comp::kFireworkExplosion).at(0); };
    EXPECT_EQ(shape(it::kGoldNugget), 4);
    EXPECT_EQ(shape(it::kFlint), 4);
    EXPECT_EQ(shape(it::kClayBall), 2);
    EXPECT_TRUE(crafted({sand, dye, one(it::kGoldNugget), one(it::kClayBall)}).empty());  // one shape
    EXPECT_EQ(crafted({one(it::kBrick), dye}).item(), it::kNetherBrick);
    // BannerDuplicateRecipe, ShieldDecorationRecipe
    const ItemStack striped = with(it::kRedBanner, 1, comp::kBannerPatterns, {1, 2, 3});
    const Grid banners{striped, one(it::kRedBanner)};
    u32 row = item::kNoRecipe;
    const ItemStack copy = item::craft(banners.cell, 3, 3, nullptr, &row);
    EXPECT_TRUE(copy.item() == it::kBrick && value_of(copy, comp::kBannerPatterns) == (Bytes{1, 2, 3}));
    ItemStack left[9];
    item::remaining(banners.cell, 3, 3, row, left);
    EXPECT_TRUE(item::matches(left[0], striped) && left[1].empty());
    EXPECT_EQ(value_of(crafted({striped, one(it::kStick)}), comp::kBaseColor), Bytes{14});
    // BookCloningRecipe: of the generations it names - the jar's take 0 and 1
    const Bytes title{1, 't', 0, 1, 'a'};
    const auto book = [&](u8 generation) {
        return with(it::kWrittenBook, 1, comp::kWrittenBookContent, title + Bytes{generation, 0, 1});
    };
    EXPECT_EQ(crafted({book(2), d, d}).count(), 2u);
    EXPECT_EQ(value_of(crafted({book(2), d}), comp::kWrittenBookContent), title + Bytes({3, 0, 1}));
    EXPECT_TRUE(crafted({book(1), d}).empty());
    // MapExtendingRecipe: of a map that the world has data of
    const ItemStack map = with(it::kFilledMap, 1, comp::kMapId, {4});
    const Grid extend{d, d, d, d, map, d, d, d, d};
    const item::CraftWorld world{nullptr, [](void*, const ItemStack&, u8& scale, bool&) { return scale = 2, true; }};
    EXPECT_EQ(value_of(item::craft(extend.cell, 3, 3, &world), comp::kMapPostProcessing), Bytes{1});
    EXPECT_TRUE(crafted(extend).empty());
    // None of these is learnt or shown.
    for (const char* name : {"x:pot", "x:rocket", "x:star", "x:fade", "x:banner", "x:shield", "x:book", "x:map"}) {
        const RecipeNumber n = server::find_recipe(name);
        ASSERT_NE(n, kNoRecipe) << name;
        EXPECT_TRUE(server::recipe_special(n) && part->all[n].displays == 0) << name;
    }
}

// Where two ingredients of one recipe take the same item, what matches and what assembles may each take it for another thing.
TEST_F(PackRecipes, OneItemThatIsTwoThings) {
    go_by({recipe("fade", "crafting_special_firework_star_fade",
                  R"("target":"brick","dye":["red_dye","brick"],"result":"nether_brick")"),
           recipe("fire", "crafting_special_firework_star_fade",
                  R"("target":["flint","red_dye"],"dye":["red_dye"],"result":"flint")"),
           recipe("leather", "crafting_dye", R"("target":["red_dye","stick"],"dye":"#dyes","result":"stick")")});
    // FireworkStarFadeRecipe.matches: a brick has no DYE and is the star; .assemble: it is a dye (a white one), and there is no
    // star: ItemStack.EMPTY
    std::string by;
    EXPECT_TRUE(crafted({one(it::kBrick), one(it::kRedDye)}, &by).empty());
    EXPECT_EQ(by, "x:fade");
    // ...what has a DYE is a dye both times
    EXPECT_TRUE(crafted({one(it::kRedDye), one(it::kRedDye)}, &by).empty());
    EXPECT_EQ(by, "");
    EXPECT_EQ(crafted({one(it::kFlint), one(it::kRedDye)}, &by).item(), it::kFlint);
    // DyeRecipe asks for what is dyed first, both times: what is both is never a dye
    EXPECT_TRUE(crafted({one(it::kRedDye), one(it::kRedDye), one(it::kStick)}, &by).empty());
    EXPECT_EQ(by, "");
    EXPECT_EQ(crafted({one(it::kRedDye), one(it::kBlueDye)}, &by).item(), it::kStick);
    EXPECT_EQ(by, "x:leather");
}

// FireworkStarRecipe.matches asks for a twinkle first and for a shape last, .assemble for a shape first: a bone that is both is
// the one twinkle there may be, and what is made has its shape and does not twinkle. (FireworkExplosion.STREAM_CODEC: the shape,
// the colours, the fade colours, trail, twinkle.)
TEST_F(PackRecipes, AStarsShapeThatTwinkles) {
    go_by({recipe("star", "crafting_special_firework_star",
                  R"("shapes":{"burst":["bone","apple"]},"trail":["apple","feather"],"twinkle":["bone","flint"],)"
                  R"("fuel":"sand","dye":"#dyes","result":"brick")")});
    const auto made = [](std::initializer_list<ItemStack> more) {
        std::vector<ItemStack> all{one(it::kSand), one(it::kRedDye)};
        all.insert(all.end(), more);
        ItemStack cells[9];
        std::copy(all.begin(), all.end(), cells);
        const Bytes v = value_of(item::craft(cells, 3, 3), comp::kFireworkExplosion);
        return v.size() < 4 ? std::string("nothing")
                            : std::to_string(v[0]) + (v[v.size() - 2] ? " trail" : "") + (v.back() ? " twinkle" : "");
    };
    EXPECT_EQ(made({}), "0");
    EXPECT_EQ(made({one(it::kBone)}), "4");
    EXPECT_EQ(made({one(it::kApple)}), "4");
    EXPECT_EQ(made({one(it::kFlint), one(it::kFeather)}), "0 trail twinkle");
    EXPECT_EQ(made({one(it::kBone), one(it::kFeather)}), "4 trail");
    EXPECT_EQ(made({one(it::kBone), one(it::kFlint)}), "nothing");  // two that twinkle
}

TEST_F(PackRecipes, WhatACookerMakes) {
    go_by({recipe("melt", "smelting",
                  R"("ingredient":"dirt","cookingtime":-5,"experience":-2.5,"category":"food",)"
                  R"("result":{"id":"brick","count":2,"components":{"minecraft:max_stack_size":64,"minecraft:repair_cost":4}})"),
           recipe("much", "smelting", R"("ingredient":"stick","cookingtime":100000,"result":{"id":"diamond_sword","count":2})"),
           recipe("blast", "blasting", R"("ingredient":"dirt","cookingtime":7,"result":"stick")"),
           recipe("smoke", "smoking", R"("ingredient":"dirt","cookingtime":8,"result":"apple")"),
           recipe("camp", "campfire_cooking", R"("ingredient":"dirt","cookingtime":9,"result":"bone")")});
    const item::Smelting melt = item::smelting(it::kDirt);
    EXPECT_EQ(melt.ticks, -5);
    EXPECT_FLOAT_EQ(melt.experience, -2.5f);
    EXPECT_EQ(item::cooking_name(melt.recipe), "x:melt");
    float experience = 0.0f;
    EXPECT_TRUE(item::cooking_experience("x:melt", experience) && experience == -2.5f);
    EXPECT_FALSE(item::cooking_experience("minecraft:stick", experience));  // there is one, and it cooks nothing
    // What a brick has anyway is no part of its patch (PatchedDataComponentMap.fromPatch): 64 to a stack.
    EXPECT_TRUE(item::matches(item::cooked(melt), with(it::kBrick, 2, comp::kRepairCost, {4})));
    // ...but a client is shown the template as it stands.
    const rb::Recipe& r = part->all[server::find_recipe("x:melt")];
    const Bytes patch = Bytes{2, 0} + var(comp::kMaxStackSize) + Bytes{64} + var(comp::kRepairCost) + Bytes{4};
    const Bytes swapped = Bytes{2, 0} + var(comp::kRepairCost) + Bytes{4} + var(comp::kMaxStackSize) + Bytes{64};
    const Bytes ends = item_shown(it::kFurnace) + Bytes{0xFB, 0xFF, 0xFF, 0xFF, 0x0F, 0xC0, 0x20, 0, 0};  // -5, -2.5f
    EXPECT_EQ(display_of(*part, r), Bytes{2} + shown(it::kDirt) + Bytes{1} +
                                        stack_shown(it::kBrick, 2, comp::kMaxStackSize < comp::kRepairCost ? patch : swapped) +
                                        ends);
    EXPECT_EQ(item::cooking(item::Cooker::kBlasting, it::kDirt).result, it::kStick);
    EXPECT_EQ(item::cooking(item::Cooker::kSmoking, it::kDirt).ticks, 8);
    EXPECT_EQ(item::cooking(item::Cooker::kCampfire, it::kDirt).ticks, 9);

    // Two swords are no stack: the recipe is there, and nothing comes of it (ItemStackTemplate.create). No fuel is lit.
    const item::Smelting much = item::smelting(it::kStick);
    EXPECT_TRUE(much.result == it::kDiamondSword && much.ticks == 100000 && item::cooked(much).empty());
    server::Furnace f;
    f.set_item(server::Furnace::kInput, one(it::kStick));
    f.set_item(server::Furnace::kFuel, ItemStack(it::kCoal, 3));
    EXPECT_EQ(f.cook_total, 100000);
    EXPECT_FALSE(f.tick().lit);
    EXPECT_TRUE(f.items[server::Furnace::kFuel].count() == 3 && f.items[server::Furnace::kResult].empty());
    // One that takes less than no time is done with every tick - and the recipe goes while it burns.
    f.set_item(server::Furnace::kInput, ItemStack(it::kDirt, 3));
    EXPECT_NE(f.tick().cooked, 0);
    EXPECT_NE(f.tick().cooked, 0);
    EXPECT_EQ(f.items[server::Furnace::kResult].count(), 4u);
    item::use_recipes(nullptr);
    const server::Furnace::Ticked after = f.tick();
    EXPECT_TRUE(after.lit && after.cooked == 0 && f.items[server::Furnace::kInput].count() == 1);
}

TEST_F(PackRecipes, WhatIsCutForgedAndBrewed) {
    go_by(
        {recipe("cut", "stonecutting", R"("ingredient":"#logs","result":{"id":"stick","count":9})"),
         recipe("trim", "smithing_trim",
                R"("template":"stick","base":"leather_boots","addition":"amethyst_shard","pattern":"coast")"),
         recipe(
             "brew_a", "brewing",
             R"("input":{"item":"honey_bottle"},"reagent":{"item":"potion","potion_contents":{"potions":["swiftness","strength"]}},)"
             R"("output":{"id":"stick","count":2})"),
         recipe("brew_b", "brewing",
                R"("input":{"item":"honey_bottle","potion_contents":{}},"reagent":{"item":"potion"},"output":"bone")"),
         recipe(
             "brew_c", "brewing",
             R"("input":{"item":"honey_bottle"},"reagent":{"item":"potion","potion_contents":{"effects":{"contains":[{"minecraft:speed":{}}]}}},)"
             R"("output":"apple")")});
    const ItemStack log = one(it::kOakLog);
    ASSERT_EQ(item::stonecut_count(log), 1u);
    EXPECT_TRUE(item::stonecut(log, 0).item() == it::kStick && item::stonecut(log, 0).count() == 9);
    EXPECT_TRUE(item::stonecut(log, 1).empty());
    // A client counts them as the packet has them: x:cut stands among the jar's 351, by its name.
    const Bytes told(part->told.begin(), part->told.end());
    const Bytes cut =
        Bytes{0, 14} + Bytes{'m', 'i', 'n', 'e', 'c', 'r', 'a', 'f', 't', ':', 'l', 'o', 'g', 's'} + stack_shown(it::kStick, 9);
    EXPECT_EQ(std::ranges::search(told, cut).size(), cut.size());
    // SmithingTrimRecipe
    const ItemStack trimmed = item::smith(one(it::kStick), one(it::kLeatherBoots), one(it::kAmethystShard));
    EXPECT_EQ(value_of(trimmed, comp::kTrim).back(), proto::reg::trim_pattern::kCoast + 1);
    // PotionIngredient of both sides. A bottle of honey has no POTION_CONTENTS: brew_b is not asked a potion, and is none's.
    const auto bottle = [](u8 id) { return with(it::kPotion, 1, comp::kPotionContents, {1, id, 0, 0, 0}); };
    const Numbers numbers;
    const u8 strength = static_cast<u8>(numbers.find("potion", "minecraft:strength")),
             swiftness = static_cast<u8>(numbers.find("potion", "minecraft:swiftness")),
             long_swiftness = static_cast<u8>(numbers.find("potion", "minecraft:long_swiftness"));
    ItemStack made;
    const ItemStack honey = one(it::kHoneyBottle);
    ASSERT_TRUE(item::brewing(honey, bottle(strength), made));
    EXPECT_TRUE(made.item() == it::kStick && made.count() == 2);
    ASSERT_TRUE(item::brewing(honey, bottle(swiftness), made));
    EXPECT_EQ(made.item(), it::kStick);
    ASSERT_TRUE(item::brewing(honey, bottle(long_swiftness), made));  // ...by its effect
    EXPECT_EQ(made.item(), it::kApple);
    EXPECT_FALSE(item::brews(honey, bottle(0)));
    ASSERT_TRUE(item::brewing(with(it::kHoneyBottle, 1, comp::kPotionContents, {0, 0, 0, 0}), bottle(0), made));
    EXPECT_EQ(made.item(), it::kBone);
    EXPECT_TRUE(item::brewing_reagent(one(it::kPotion)) && item::potion_input(honey));
    EXPECT_FALSE(item::brewing_reagent(honey));
}

// RecipeManager: "Recipe {} can't be placed due to empty ingredients and will be ignored" - by the property sets and the
// stonecutter; in the book it is all the same.
TEST_F(PackRecipes, OfATagThatHoldsNothingNobodyMakesAnything) {
    std::vector<proto::Tags::Registry> all = proto::Tags::of_the_jar().all();
    std::ranges::find(all, "minecraft:item", &proto::Tags::Registry::key)->tags.push_back({"x:none", {}});
    const proto::Tags mine(std::move(all));
    tags = &mine;
    go_by({recipe("none", "crafting_shapeless", R"("ingredients":["dirt","#x:none"],"result":"stick")"),
           recipe("cut", "stonecutting", R"("ingredient":"#x:none","result":"stick")"),
           recipe("smith", "smithing_transform", R"("base":"oak_leaves","addition":"#x:none","result":"stick")")});
    const rb::Recipe& none = part->all[server::find_recipe("x:none")];
    EXPECT_EQ(none.displays, 1u);
    EXPECT_EQ(behind_of(*part, none), (Bytes{0, 3, 1, 0}));
    EXPECT_EQ(item::placement_of(RecipeTable::kCrafting, none.row).slot_count, 0u);
    EXPECT_FALSE(item::smithing_slot_takes(1, one(it::kOakLeaves)));
    const std::string_view told(reinterpret_cast<const char*>(part->told.data()), part->told.size());
    EXPECT_EQ(told.find("x:none"), told.npos);
}

// ---------------------------------------------------------------------------- what is wrong

TEST_F(PackRecipes, AMistakeIsNamedAndTheRestIsThere) {
    const std::string dirt = R"("ingredients":["dirt"],"result":)", ab = R"(,"result":"stick")";
    const struct {
        std::string type, rest, what;
    } kWrong[] = {
        {"x:none", "\"a\":1", "recipe_serializer]: x:none"},
        {"crafting_shaped", R"("pattern":["a"],"key":{"a":"dirt","c":"stone"})" + ab, "aren't used"},
        {"crafting_shaped", R"("pattern":["ab"],"key":{"a":"dirt"})" + ab, "symbol 'b'"},
        {"crafting_shaped", R"("pattern":["aaaa"],"key":{"a":"dirt"})" + ab, "too many columns"},
        {"crafting_shaped", R"("pattern":["a","a","a","a"],"key":{"a":"dirt"})" + ab, "too many rows"},
        {"crafting_shaped", R"("pattern":["aa","a"],"key":{"a":"dirt"})" + ab, "same width"},
        {"crafting_shaped", R"("pattern":[],"key":{"a":"dirt"})" + ab, "empty pattern"},
        {"crafting_shaped", R"("pattern":["  "," "],"key":{})" + ab, "same width"},
        {"crafting_shaped", R"("pattern":["  ","  "],"key":{})" + ab, "empty pattern"},
        {"crafting_shaped", R"("pattern":["a"],"key":{"a":"dirt"," ":"dirt"})" + ab, "reserved"},
        {"crafting_shaped", R"("pattern":["a"],"key":{"a":"dirt","ab":"dirt"})" + ab, "1 character"},
        {"crafting_shaped", "\"pattern\":[\"\U0001F600\"],\"key\":{\"\U0001F600\":\"dirt\"}" + ab, "1 character"},
        {"crafting_shaped", R"("pattern":["a"])" + ab, "No key key"},
        {"crafting_shapeless", R"("ingredients":[])" + ab, "too short"},
        {"crafting_shapeless", R"("ingredients":["dirt","dirt","dirt","dirt","dirt","dirt","dirt","dirt","dirt","dirt"])" + ab,
         "too long"},
        {"crafting_shapeless", R"("ingredients":["air"])" + ab, "minecraft:air"},
        {"crafting_shapeless", R"("ingredients":["no_such_thing"])" + ab, "no_such_thing"},
        {"crafting_shapeless", R"("ingredients":[[]])" + ab, "must have contents"},
        {"crafting_shapeless", R"("ingredients":["#x:none"])" + ab, "Missing tag: 'x:none'"},
        {"crafting_shapeless", R"("ingredients":[["#logs"]])" + ab, "#logs"},
        {"crafting_shapeless", R"("ingredients":[3])" + ab, "Not an ingredient"},
        {"crafting_shapeless", R"("ingredients":["dirt"])", "No key result"},
        {"crafting_shapeless", dirt + R"({"count":2})", "No key id"},
        {"crafting_shapeless", dirt + R"("air")", "minecraft:air"},
        {"crafting_shapeless", dirt + R"({"id":"stick","count":0})", "outside of range [1:99]"},
        {"crafting_shapeless", dirt + R"({"id":"stick","count":100})", "outside of range [1:99]"},
        {"crafting_shapeless", dirt + R"({"id":"stick","components":{"x:none":1}})", "Not item components"},
        {"crafting_shapeless", dirt + R"("stick","category":"none")", "none"},
        {"crafting_shapeless", dirt + R"("stick","show_notification":1)", "Not a boolean"},
        {"crafting_shapeless", dirt + R"("stick","group":3)", "Not a string"},
        {"crafting_transmute", R"("input":"dirt","material":"dirt","material_count":9,"result":"stick")", "within [1..8]"},
        {"crafting_transmute", R"("input":"dirt","material":"dirt","material_count":{"min":2},"result":"stick")",
         "within [1..8]"},
        {"crafting_transmute", R"("input":"dirt","material":"dirt","material_count":{"min":4,"max":2},"result":"stick")",
         "Swapped"},
        {"crafting_special_bookcloning", R"("source":"dirt","material":"dirt","allowed_generations":3,"result":"stick")",
         "within [0..2]"},
        {"crafting_special_firework_star",
         R"("shapes":{"cube":"dirt"},"trail":"dirt","twinkle":"dirt","fuel":"dirt","dye":"dirt","result":"stick")", "cube"},
        {"smelting", R"("ingredient":"dirt","result":"stick")", "No key cookingtime"},
        {"smelting", R"("ingredient":"dirt","result":"stick","cookingtime":1,"experience":"1")", "Not a number"},
        {"smithing_transform", R"("template":"dirt","result":"stick")", "No key base"},
        {"smithing_trim", R"("template":"dirt","base":"dirt","result":"stick")", "No key addition"},
        {"smithing_trim", R"("template":"dirt","base":"dirt","addition":"dirt","pattern":"none")", "minecraft:none"},
        {"brewing", R"("input":{"item":"dirt","potion_contents":{"potions":"none"}},"reagent":{"item":"dirt"},"output":"stick")",
         "minecraft:none"},
        // (Vanilla has one object for all of its kind, which its registry takes once: the jar's repair_item stands ahead of
        // this.)
        {"crafting_special_repairitem", R"("more":1)", "duplicate value"},
        {"brewing", R"("input":"dirt","reagent":{"item":"dirt"},"output":"stick")", "Not a JSON object"},
    };
    Strings files = {recipe("good", "crafting_shapeless", dirt + "\"stick\""), "x/recipe/untyped.json={}",
                     "x/recipe/none.json=[1"};
    for (usize i = 0; i < std::size(kWrong); ++i)
        files.push_back(recipe("w" + std::to_string(100 + i), kWrong[i].type, kWrong[i].rest));
    put("a", files);
    const std::shared_ptr<const Recipes> made = read({"a"});
    ASSERT_TRUE(made);
    EXPECT_EQ(made->all.size(), 2108u);
    ASSERT_EQ(wrong.size(), std::size(kWrong) + 2);
    for (usize i = 0; i < std::size(kWrong); ++i) {
        const auto at = std::ranges::find(wrong, "x:w" + std::to_string(100 + i), &Problems::Wrong::id);
        ASSERT_NE(at, wrong.end()) << kWrong[i].rest;
        EXPECT_NE(at->what.find(kWrong[i].what), std::string::npos) << kWrong[i].rest << ": " << at->what;
        EXPECT_EQ(at->folder, "recipe");
    }
}

// ...and what looks like one is none: each of these a vanilla server takes (asked of 26.3, 2026-12-27; so was each of the
// mistakes).
TEST_F(PackRecipes, WhatLooksWrongAndIsTaken) {
    go_by(
        {recipe("more", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick","more":3)"),
         recipe("twice", "crafting_shapeless", R"("ingredients":[["mud","mud"]],"result":"stick")"),
         recipe("half", "crafting_shapeless", R"("ingredients":["clay"],"result":{"id":"stick","count":2.5})"),
         recipe("shapes", "crafting_special_firework_star",
                R"("shapes":{},"trail":"apple","twinkle":"bone","fuel":"sand","dye":"#dyes","result":"brick")"),
         recipe("time", "smelting", R"("ingredient":"dirt","cookingtime":7.9,"experience":1e39,"result":"stick")"),
         recipe(
             "potion", "brewing",
             R"("input":{"item":"honey_bottle"},"reagent":{"item":"potion","potion_contents":{"potions":[]}},"output":"stick")")});
    EXPECT_EQ(crafted({one(it::kDirt)}).item(), it::kStick);
    EXPECT_EQ(crafted({one(it::kMud)}).item(), it::kStick);
    EXPECT_EQ(crafted({one(it::kClay)}).count(), 2u);
    EXPECT_EQ(value_of(crafted({one(it::kSand), one(it::kRedDye)}), comp::kFireworkExplosion).at(0), 0);
    EXPECT_TRUE(crafted({one(it::kSand), one(it::kRedDye), one(it::kFlint)}).empty());
    EXPECT_EQ(item::smelting(it::kDirt).ticks, 7);
    EXPECT_TRUE(std::isinf(item::smelting(it::kDirt).experience));
    EXPECT_FALSE(item::brews(one(it::kHoneyBottle), with(it::kPotion, 1, comp::kPotionContents, {1, 5, 0, 0, 0})));
}

// What is right and what this server lacks is left out, and is no reason for a reload to fail.
TEST_F(PackRecipes, WhatCannotBeCarriedYetIsLeftOut) {
    put("a",
        {recipe(
             "inline", "smithing_trim",
             R"("template":"dirt","base":"dirt","addition":"dirt","pattern":{"asset_id":"x:y","description":"z","decal":false})"),
         recipe("good", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")")});
    const std::shared_ptr<const Recipes> made = read({"a"});
    ASSERT_TRUE(made);
    EXPECT_TRUE(wrong.empty());
    EXPECT_EQ(made->all.size(), 2108u);
}

TEST_F(PackRecipes, WhatNoClientCouldBeToldOfIsRefused) {
    std::string list = "[\"dirt\"";
    for (u32 i = 0; i < 40'000; ++i) list += ",\"stick\"";
    list += "]";
    put("a", {recipe("long", "crafting_shapeless", R"("ingredients":[)" + list + R"(],"result":"stick")"),
              // (Each of the planks in turn, with a name of twelve kilobytes.)
              recipe("much", "crafting_transmute",
                     R"("input":"#planks","material":"dirt","result":{"components":{"minecraft:custom_name":")" +
                         std::string(12'000, 'n') + R"("}})")});
    ASSERT_TRUE(read({"a"}));
    ASSERT_EQ(wrong.size(), 2u);
    for (const auto& w : wrong) EXPECT_NE(w.what.find("than a client can be told of"), std::string::npos) << w.id << w.what;
}

// ---------------------------------------------------------------------------- from one lot to another

TEST_F(PackRecipes, WhatSaysTheSameIsHandedOn) {
    put("a", {recipe("good", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")")});
    Library last;
    last.recipes = read({"a"});
    ASSERT_TRUE(last.recipes);
    EXPECT_EQ(read({"a"}, &last), last.recipes);
    put("a", {recipe("good", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stone")")});
    const std::shared_ptr<const Recipes> other = read({"a"}, &last);
    EXPECT_TRUE(other && other != last.recipes);
    // ...one that asks for effects too: it is told apart by what it asks for.
    const auto asks = [](const std::string& effect) {
        return recipe(
            "brew", "brewing",
            R"("input":{"item":"honey_bottle"},"reagent":{"item":"potion","potion_contents":{"effects":{"contains":[{")" +
                effect + R"(":{}}]}}},"output":"bone")");
    };
    put("a", {asks("minecraft:speed")});
    last.recipes = read({"a"});
    ASSERT_TRUE(last.recipes && last.recipes->tests.size() == 1);
    EXPECT_EQ(read({"a"}, &last), last.recipes);
    put("a", {asks("minecraft:luck")});
    EXPECT_NE(read({"a"}, &last), last.recipes);
}

TEST_F(PackRecipes, ABookGoesAlong) {
    go_by({recipe("ahead", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")")}, "recipe/stick.json");
    const std::shared_ptr<const Recipes> none;  // the program's own
    item::use_recipes(nullptr);
    RecipeBook book;
    book.begin(none);
    const RecipeNumber stick = server::find_recipe("minecraft:stick"), torch = server::find_recipe("minecraft:torch"),
                       boat = server::find_recipe("minecraft:acacia_boat");
    for (const RecipeNumber n : {stick, torch, boat}) book.add(n);
    book.seen(torch);
    book.set(RecipeBook::kFurnace, true, true);

    const Renumbering there(none, part);
    EXPECT_EQ(there.number[torch], torch);  // one is new ahead of it, one is gone
    EXPECT_EQ(there.number[boat], boat);
    EXPECT_EQ(there.number[stick], kNoRecipe);
    EXPECT_EQ(there.row(RecipeTable::kCrafting, item::kNoRecipe), item::kNoRecipe);
    book.follow(there);
    item::use_recipes(part.get());
    std::vector<std::string> known;
    book.each_known([&](RecipeNumber n) { known.emplace_back(server::recipe_id(n)); });
    EXPECT_EQ(known, (std::vector<std::string>{"minecraft:acacia_boat", "minecraft:torch"}));
    const RecipeNumber mine = server::find_recipe("x:ahead");
    book.add(mine);

    // On disk by name: those that are gone too, as vanilla writes its set of keys.
    base::ByteBuf out;
    book.save(out);
    ASSERT_EQ(out.len, 10u + 4 * 8);
    EXPECT_EQ(Bytes(out.data, out.data + 10), (Bytes{2, 0b1100, 0, 0, 0, 4, 0, 0, 0, 3}));
    // Who reads that where the recipe is back has it back; here it is left out for good.
    RecipeBook here, elsewhere;
    here.begin(part);
    ASSERT_TRUE(here.load({out.data, out.len}));
    base::ByteBuf again;
    here.save(again);
    EXPECT_EQ(again.len, 10u + 3 * 8);
    elsewhere.begin(none);
    ASSERT_TRUE(elsewhere.load({out.data, out.len}));
    EXPECT_TRUE(elsewhere.knows(stick) && elsewhere.highlighted(stick) && elsewhere.knows(torch) &&
                !elsewhere.highlighted(torch));

    // ...and a `/reload` that brings it back finds it known, and new to its player still.
    book.follow(Renumbering(part, none));
    EXPECT_TRUE(book.knows(stick) && book.highlighted(stick) && book.knows(torch) && !book.highlighted(torch) &&
                book.knows(boat));
    EXPECT_EQ(book.settings(), 0b1100);
}

TEST_F(PackRecipes, ARowIsFoundAgain) {
    const u32 stick = [] {
        u32 row = item::kNoRecipe;
        const Grid planks{one(it::kOakPlanks), {}, {}, one(it::kOakPlanks)};
        item::craft(planks.cell, 3, 3, nullptr, &row);
        return row;
    }();
    go_by({recipe("ahead", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")"),
           "minecraft/recipe/torch.json={\"type\":\"stonecutting\",\"ingredient\":\"dirt\",\"result\":\"torch\"}"});
    const Renumbering to(nullptr, part);
    EXPECT_EQ(to.row(RecipeTable::kCrafting, stick), stick + 1);
    const Recipes& jar = Recipes::the_jars();
    const u32 torch = item::recipe_names(jar).find(jar, "minecraft:torch");
    EXPECT_EQ(to.row(RecipeTable::kCrafting, jar.all[torch].row), item::kNoRecipe);  // it is cut now
}

// StonecutterMenu.recipesForInput is set as another item comes to lie in it, and by nothing else - here and at its client: a
// `/reload` in between leaves both with the list they have, and a button with what its picture shows.
TEST_F(PackRecipes, AnOpenStonecutterKeepsItsList) {
    using server::Effect;
    using server::Menu;
    using C = proto::sb::ContainerClick;
    const auto cut = [](const std::string& name, const std::string& result) {
        return recipe(name, "stonecutting", R"("ingredient":"dirt","result":)" + result);
    };
    go_by({cut("b", R"("brick")"), cut("c", R"({"id":"clay_ball","count":2,"components":{"repair_cost":3}})"),
           cut("d", R"("stick")")});
    const std::shared_ptr<const Recipes> before = part;
    std::shared_ptr<const Recipes> client = before;  // what its client was told of last
    server::Effects fx;
    Menu m;
    const Menu::Ctx cx{false, fx, {}, 0, nullptr, 0, &client};
    const auto lies = [&](i32 slot) { return std::pair{m.at(slot).item(), m.at(slot).count()}; };
    const auto made_of = [&] {  // by which recipes what was taken was made
        std::vector<std::string> ids;
        for (const Effect& e : fx)
            if (e.kind == Effect::kRecipeUsed) ids.emplace_back(server::recipe_id(e.value));
        fx.clear();
        return ids;
    };
    m.inv.items[0] = ItemStack(it::kDirt, 6);
    m.inv.items[1] = ItemStack(it::kSand, 1);
    m.open(Menu::Kind::kStonecutter, 4);
    ASSERT_TRUE(m.click(29, 0, C::kQuickMove, cx));
    EXPECT_TRUE(m.button(1, cx));
    EXPECT_EQ(lies(1), std::pair(u32{it::kClayBall}, 2u));

    // One comes ahead of them all, one is another now and one is gone.
    go_by({cut("a", R"("diamond")"), cut("c", R"("emerald")"), cut("d", R"("stick")")});
    m.follow_recipes(Renumbering(before, part));
    ASSERT_TRUE(m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(made_of(), std::vector<std::string>{"x:c"});
    EXPECT_EQ(lies(1), std::pair(u32{it::kClayBall}, 2u)) << "the next is what the first was";
    EXPECT_EQ(value_of(m.at(1), comp::kRepairCost), Bytes{3});
    EXPECT_TRUE(item::same_item_same_components(m.carried, m.at(1)));
    ASSERT_TRUE(m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(made_of(), std::vector<std::string>{"x:c"});
    EXPECT_EQ(m.carried.count(), 4u);
    // It is told, and its screen shows what it showed: so do the buttons.
    client = part;
    EXPECT_TRUE(m.button(2, cx));
    EXPECT_EQ(lies(1), std::pair(u32{it::kStick}, 1u));
    EXPECT_TRUE(m.button(0, cx));  // (gone, and cut all the same: vanilla's list holds the recipe itself)
    EXPECT_EQ(lies(1), std::pair(u32{it::kBrick}, 1u));
    ASSERT_TRUE(m.click(2, 0, C::kPickup, cx));  // (the cursor is empty again)
    ASSERT_TRUE(m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(made_of(), std::vector<std::string>{});
    EXPECT_EQ(m.carried.item(), u32{it::kBrick});
    ASSERT_TRUE(m.click(3, 0, C::kPickup, cx));
    // Another item, and the dirt again: what there is now.
    ASSERT_TRUE(m.click(0, 0, C::kPickup, cx));
    EXPECT_EQ(m.carried.count(), 3u);
    ASSERT_TRUE(m.click(0, 0, C::kPickup, cx));
    EXPECT_TRUE(m.button(0, cx));
    EXPECT_EQ(lies(1), std::pair(u32{it::kDiamond}, 1u));
    EXPECT_TRUE(m.button(1, cx));
    EXPECT_EQ(lies(1), std::pair(u32{it::kEmerald}, 1u));
    // Whoever is not told of the next yet lists by the last ones, whatever it lays there.
    const std::shared_ptr<const Recipes> second = part;
    go_by({cut("z", R"("stone")")});
    m.follow_recipes(Renumbering(second, part));
    ASSERT_TRUE(m.click(0, 0, C::kPickup, cx));
    ASSERT_TRUE(m.click(0, 0, C::kPickup, cx));
    EXPECT_TRUE(m.button(1, cx));
    EXPECT_EQ(lies(1), std::pair(u32{it::kEmerald}, 1u));
    m.close(cx);
}

// What a client says and is told between a `/reload` and its turn: it goes by the numbers of what it was told of last.
TEST_F(PackRecipes, AClientThatWaitsIsHeardByTheNumbersItHas) {
    const std::shared_ptr<const Recipes> none;  // the program's own
    RecipeBook book;
    book.begin(none);
    EXPECT_FALSE(book.client_waits());
    const Recipes& jar = Recipes::the_jars();
    const RecipeNumber torch = server::find_recipe("minecraft:torch"), stick = server::find_recipe("minecraft:stick");
    // (One that is shown in several ways: a smithing table's trims have a display a pattern.)
    u32 many = 0;
    while (many < jar.all.size() && jar.all[many].displays < 2) ++many;
    book.add(torch), book.add(stick);
    EXPECT_EQ(book.display_of_client(jar.all[torch].display), jar.all[torch].display);
    EXPECT_EQ(book.display_of_client(static_cast<u32>(jar.displays.size())), RecipeBook::kNoDisplay);

    go_by({recipe("ahead", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")"),
           "minecraft/recipe/aaa.json={\"type\":\"crafting_shapeless\",\"ingredients\":[\"dirt\"],\"result\":\"torch\"}"},
          "recipe/stick.json");
    book.follow(Renumbering(none, part));
    EXPECT_TRUE(book.client_waits());
    const RecipeNumber now = server::find_recipe("minecraft:torch");
    ASSERT_NE(now, torch);
    EXPECT_EQ(book.display_of_client(jar.all[torch].display), part->all[now].display);
    EXPECT_EQ(book.display_of_client(jar.all[stick].display), RecipeBook::kNoDisplay);  // it is gone
    EXPECT_EQ(book.display_of_client(~0u), RecipeBook::kNoDisplay);
    if (many < jar.all.size()) {
        const u32 its = item::recipe_names(*part).find(*part, jar.all[many].id);
        EXPECT_EQ(book.display_of_client(jar.all[many].display + 1), part->all[its].display + 1);
    }
    // What it learns meanwhile it is owed, in that order; what it unlearns again it is not; and another reload takes it along.
    const RecipeNumber mine = server::find_recipe("x:ahead"), first = server::find_recipe("minecraft:aaa");
    const RecipeNumber learnt[] = {mine, first, now};
    for (const RecipeNumber n : learnt) book.add(n);
    book.owe(learnt);
    server::RecipeSet gone;
    gone.put(first);
    book.remove(first);
    book.forgive(gone);
    const std::shared_ptr<const Recipes> last = part;
    go_by({recipe("ahead", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")"),
           recipe("aa", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")")});
    book.follow(Renumbering(last, part));
    EXPECT_TRUE(book.client_waits());
    EXPECT_EQ(book.client_told(),
              (std::vector<RecipeNumber>{server::find_recipe("x:ahead"), server::find_recipe("minecraft:torch")}));
    EXPECT_FALSE(book.client_waits());
    EXPECT_TRUE(book.client_told().empty());
}

// RecipeManager.createCheck: whoever asks again and again asks for the recipe it found last before all others.
TEST_F(PackRecipes, WhatCooksStaysWithTheRecipeItHas) {
    using item::Cooker;
    using server::Furnace;
    const auto melts = [](const std::string& name, const std::string& of, const std::string& to) {
        return recipe(name, "smelting", R"("ingredient":)" + of + R"(,"cookingtime":1,"result":")" + to + "\"");
    };
    const std::string a = melts("a", R"(["dirt","clay"])", "brick"), b = melts("b", R"(["dirt","sand"])", "glass");
    go_by({a, b, recipe("a_blast", "blasting", R"("ingredient":"dirt","cookingtime":1,"result":"bone")")});
    u16 last = 0;
    const auto of = [&](u32 item) { return item::cooking(Cooker::kSmelting, item, last).result; };
    EXPECT_EQ(of(it::kDirt), it::kBrick);  // the first of the two
    EXPECT_EQ(of(it::kSand), it::kGlass);
    EXPECT_EQ(of(it::kDirt), it::kGlass);
    EXPECT_EQ(of(it::kStick), 0u);  // (nothing cooks it, and nothing is forgotten by that)
    EXPECT_EQ(of(it::kDirt), it::kGlass);
    EXPECT_EQ(item::cooking(Cooker::kBlasting, it::kDirt, last).result, it::kBone);
    EXPECT_EQ(of(it::kClay), it::kBrick);
    EXPECT_EQ(of(it::kDirt), it::kBrick);
    EXPECT_EQ(item::smelting(it::kDirt).result, it::kBrick);  // whoever asks once has the first
    // A furnace, which goes on with it.
    Furnace f;
    f.set_item(Furnace::kFuel, ItemStack(it::kCoal, 1));
    f.set_item(Furnace::kInput, one(it::kSand));
    EXPECT_NE(f.tick().cooked, 0);
    f.set_item(Furnace::kInput, ItemStack(it::kDirt, 2));
    EXPECT_NE(f.tick().cooked, 0);
    EXPECT_EQ(std::pair(f.items[Furnace::kResult].item(), f.items[Furnace::kResult].count()), std::pair(u32{it::kGlass}, 2u));
    // ...over a `/reload` as well, whatever stands ahead of it then; and where it is gone it is none.
    const std::shared_ptr<const Recipes> before = part;
    go_by({melts("0", R"(["dirt"])", "stick"), a, b});
    const Renumbering to(before, part);
    f.last_recipe = to.last_cooked(f.last_recipe);
    EXPECT_EQ(item::cooking(Cooker::kSmelting, it::kDirt, f.last_recipe).result, it::kGlass);
    EXPECT_EQ(to.last_cooked(0), 0);
    const std::shared_ptr<const Recipes> second = part;
    go_by({a});
    EXPECT_EQ(Renumbering(second, part).last_cooked(f.last_recipe), 0);
    EXPECT_EQ(Renumbering(part, nullptr).last_cooked(9999), 0);
}

TEST_F(PackRecipes, ABrewingStandStaysWithTheRecipeItHas) {
    const auto brews = [](const std::string& name, const std::string& of, const std::string& to) {
        return recipe(name, "brewing", R"("input":{"item":)" + of + R"(},"reagent":{"item":"sand"},"output":")" + to + "\"");
    };
    const std::string a = brews("a", R"(["dirt","clay"])", "brick"), b = brews("b", R"(["dirt","stick"])", "glass");
    go_by({a, b});
    const ItemStack sand = one(it::kSand), dirt = one(it::kDirt), stick = one(it::kStick), clay = one(it::kClay);
    u16 last = 0;
    ItemStack made;
    {
        // Within one brew, from bottle to bottle.
        item::Brewer brewer(sand, last);
        EXPECT_TRUE(brewer.makes(dirt, &made) && made.item() == it::kBrick);
        EXPECT_TRUE(brewer.makes(stick, &made) && made.item() == it::kGlass);
        EXPECT_TRUE(brewer.makes(dirt, &made) && made.item() == it::kGlass);
        EXPECT_FALSE(brewer.makes(sand));
    }
    EXPECT_TRUE(item::brewing(dirt, sand, made) && made.item() == it::kBrick);  // whoever asks once has the first
    u16 of_another = last;
    EXPECT_FALSE(item::Brewer(clay, of_another).makes(dirt)) << "it is a recipe of sand's";
    const std::shared_ptr<const Recipes> before = part;
    go_by({brews("0", R"("dirt")", "bone"), a, b});
    const Renumbering to(before, part);
    last = to.last_brewed(last);
    EXPECT_TRUE(item::Brewer(sand, last).makes(dirt, &made) && made.item() == it::kGlass);
    EXPECT_TRUE(to.last_brewed(0) == 0 && to.last_brewed(9999) == 0);
    EXPECT_EQ(Renumbering(part, nullptr).last_brewed(last), 0);

    // isBrewable, asked with every tick: anew where one of the four is another.
    server::Chest stand;
    EXPECT_FALSE(server::brewable_now(stand));
    stand.items[3] = sand;
    EXPECT_FALSE(server::brewable_now(stand));
    stand.items[1] = clay;
    EXPECT_TRUE(server::brewable_now(stand) && server::brewable_now(stand));
    EXPECT_NE(stand.last_recipe, 0);
    stand.items[1] = {};
    EXPECT_FALSE(server::brewable_now(stand));
    stand.items[0] = stick;
    EXPECT_TRUE(server::brewable_now(stand));
    stand.items[3] = clay;
    EXPECT_FALSE(server::brewable_now(stand));
    stand.items[3] = {};
    EXPECT_FALSE(server::brewable_now(stand));
}

// (The same item with other components is another bottle: what is remembered of a potion is not said of the next.)
TEST_F(PackRecipes, ABottleIsAskedAnewForWhatIsInIt) {
    const auto water = [](u8 id) { return with(it::kPotion, 1, comp::kPotionContents, {1, id, 0, 0, 0}); };
    server::Chest stand;
    stand.items[3] = one(it::kNetherWart);
    stand.items[0] = water(0);
    EXPECT_TRUE(server::brewable_now(stand));
    stand.items[0] = water(3);  // awkward: no wart makes anything of it
    EXPECT_FALSE(server::brewable_now(stand));
    stand.items[0] = water(0);
    EXPECT_TRUE(server::brewable_now(stand));
}

// What a pack's recipes ask of a potion's effects is asked of each bottle, and a potion may have thousands: all of them together
// have one purse, and with nothing in it none of them holds. What asks for no effects goes on.
TEST_F(PackRecipes, WhatBrewersAskOfEffectsComesToAnEnd) {
    const auto asks = [](const std::string& name, const std::string& effect, const std::string& to) {
        return recipe(
            name, "brewing",
            R"("input":{"item":"honey_bottle"},"reagent":{"item":"potion","potion_contents":{"effects":{"contains":[{")" +
                effect + R"(":{}}]}}},"output":")" + to + "\"");
    };
    Strings all;
    for (u32 i = 10; i < 40; ++i) all.push_back(asks("a" + std::to_string(i), "minecraft:luck", "stick"));
    all.push_back(asks("speed", "minecraft:speed", "glass"));
    all.push_back(recipe("zz", "brewing", R"("input":{"item":"honey_bottle"},"reagent":{"item":"potion"},"output":"bone")"));
    go_by(all);
    // MobEffectInstance.STREAM_CODEC: the effect (speed is the first), its amplifier, duration, three flags, none hidden under it
    const auto potion = [](u32 effects) {
        Bytes v = Bytes{0, 0} + var(effects);
        for (u32 i = 0; i < effects; ++i) v = v + Bytes{0, 0, 100, 0, 1, 1, 0};
        v.push_back(0);
        return with(it::kPotion, 1, comp::kPotionContents, v);
    };
    const ItemStack honey = one(it::kHoneyBottle), few = potion(2), many = potion(2000);
    ItemStack made;
    ASSERT_TRUE(item::brewing(honey, few, made));
    EXPECT_EQ(made.item(), it::kGlass);
    ASSERT_TRUE(item::brewing(honey, many, made));
    EXPECT_EQ(made.item(), it::kBone);
}

// What lies in a result slot over a `/reload` is what it was, and says as it is taken by which recipe it was made; what is used
// up is asked of the recipes there are then (ResultSlot.getRemainingItems), and what lies there next is theirs.
TEST_F(PackRecipes, AResultThatWasMadeBeforeAReload) {
    using server::Effect;
    using server::Menu;
    using C = proto::sb::ContainerClick;
    const auto forged = [](const std::string& name, const std::string& to) {
        return recipe(name, "smithing_transform", R"("base":"stick","addition":"dirt","result":")" + to + "\"");
    };
    const auto mixed = [](const std::string& name, const std::string& to) {
        return recipe(name, "crafting_shapeless", R"("ingredients":["dirt"],"result":")" + to + "\"");
    };
    go_by({mixed("m", "brick"), forged("s", "bone")});
    const std::shared_ptr<const Recipes> before = part;
    server::Effects fx;
    const auto made_of = [&] {
        std::vector<std::string> ids;
        for (const Effect& e : fx)
            if (e.kind == Effect::kRecipeUsed) ids.emplace_back(server::recipe_id(e.value));
        fx.clear();
        return ids;
    };
    Menu table, own, smith;
    const Menu::Ctx cx{false, fx};
    table.carried = own.carried = ItemStack(it::kDirt, 2);
    ASSERT_TRUE(own.click(1, 0, C::kPickup, cx));
    table.carried = {};
    table.open(Menu::Kind::kCrafting, 3);
    table.carried = ItemStack(it::kDirt, 2);
    ASSERT_TRUE(table.click(5, 0, C::kPickup, cx));
    smith.inv.items[0] = ItemStack(it::kStick, 2);
    smith.inv.items[1] = ItemStack(it::kDirt, 2);
    smith.open(Menu::Kind::kSmithing, 5);
    for (const auto& [from, to] : {std::pair{31, 1}, std::pair{32, 2}}) {
        ASSERT_TRUE(smith.click(from, 0, C::kPickup, cx));
        ASSERT_TRUE(smith.click(to, 0, C::kPickup, cx));
    }
    EXPECT_TRUE(table.at(0).item() == it::kBrick && own.at(0).item() == it::kBrick && smith.at(3).item() == it::kBone);
    fx.clear();

    go_by({mixed("a", "glass"), mixed("m", "brick"), forged("a_s", "apple"), forged("s", "bone")});
    const Renumbering to(before, part);
    for (Menu* const m : {&table, &own, &smith}) m->follow_recipes(to);
    for (Menu* const m : {&table, &own}) {
        EXPECT_EQ(m->at(0).item(), it::kBrick);
        ASSERT_TRUE(m->click(0, 0, C::kPickup, cx));
        EXPECT_EQ(made_of(), std::vector<std::string>{"x:m"});
        EXPECT_EQ(m->carried.item(), it::kBrick);
        EXPECT_EQ(m->at(m == &table ? 5 : 1).count(), 1u);
        EXPECT_EQ(m->at(0).item(), it::kGlass);
    }
    ASSERT_TRUE(smith.click(3, 0, C::kPickup, cx));
    EXPECT_EQ(made_of(), std::vector<std::string>{"x:s"});
    EXPECT_TRUE(smith.carried.item() == it::kBone && smith.at(1).count() == 1 && smith.at(2).count() == 1);
    EXPECT_EQ(smith.at(3).item(), it::kApple);
    // ...and one that is gone by then is said of nobody.
    const std::shared_ptr<const Recipes> second = part;
    go_by({mixed("z", "glass")});
    table.follow_recipes(Renumbering(second, part));
    table.carried = {};
    ASSERT_TRUE(table.click(0, 0, C::kPickup, cx));
    EXPECT_EQ(made_of(), std::vector<std::string>{});
}

// ResourceManagerRegistryLoadTask goes by the files' own identifiers, whose paths end in `.json`: a hyphen comes before the dot,
// and so `a-b` before `a`. (No two of the jar's names tell that from the order of the ids.)
TEST_F(PackRecipes, TheOrderIsTheFiles) {
    go_by({recipe("a", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stone")"),
           recipe("a-b", "crafting_shapeless", R"("ingredients":["dirt"],"result":"stick")"),
           recipe("a/b", "crafting_shapeless", R"("ingredients":["dirt"],"result":"bone")")});
    std::string by;
    EXPECT_EQ(crafted({one(it::kDirt)}, &by).item(), it::kStick);
    EXPECT_EQ(by, "x:a-b");
    EXPECT_LT(server::find_recipe("x:a-b"), server::find_recipe("x:a"));
    EXPECT_LT(server::find_recipe("x:a"), server::find_recipe("x:a/b"));
}

TEST_F(PackRecipes, AsManyAsNameOneItem) {
    // A grid is held against all that name its rarest item: of those there are 2048 at the most. (No grid of the jar's asks for a
    // sword.) One that is refused is no reason to take the next.
    const auto many = [](const std::string& item, const std::string& other) {
        Strings all;
        for (u32 i = 0; i <= 2050; ++i)
            all.push_back(recipe("r" + std::to_string(10000 + i), "crafting_shapeless",
                                 "\"ingredients\":[\"" + item + "\",[\"" + item + "\",\"" + other + "\"]],\"result\":\"stick\""));
        return all;
    };
    put("a", many("diamond_sword", "iron_sword"));
    const std::shared_ptr<const Recipes> made = read({"a"});
    ASSERT_EQ(wrong.size(), 3u);
    for (u32 i = 0; i < 3; ++i) {
        EXPECT_EQ(wrong[i].id, "x:r" + std::to_string(12048 + i));
        EXPECT_NE(wrong[i].what.find("More recipes name minecraft:diamond_sword"), std::string::npos) << wrong[i].what;
    }
    // What the jar has is counted with them and refused for none of them: sandstone and TNT stand behind them all.
    put("a", many("sand", "red_sand"));
    const std::shared_ptr<const Recipes> beside = read({"a"});
    ASSERT_GT(wrong.size(), 3u);
    for (const auto& w : wrong) EXPECT_TRUE(w.id.starts_with("x:r")) << w.id;
    for (const char* own : {"minecraft:sandstone", "minecraft:tnt"})
        EXPECT_NE(item::recipe_names(*beside).find(*beside, own), item::kNoRecipe) << own;

    // What that costs is told: a grid of the jar's is nowhere near what is paid for (Menu::looked).
    const u64 before = item::recipe_steps;
    ItemStack planks[9];
    for (ItemStack& s : planks) s = one(it::kOakPlanks);
    item::craft(planks, 3, 3);
    EXPECT_LT(item::recipe_steps - before, server::Menu::kLongLook / 2);
    item::use_recipes(made.get());
    const u64 then = item::recipe_steps;
    ItemStack full[9];
    for (ItemStack& s : full) s = one(it::kIronSword);
    EXPECT_TRUE(item::craft(full, 3, 3).empty());
    EXPECT_GE(item::recipe_steps - then, 2048u);
    part = made;
}

// A book that is more than a packet's worth comes in several, and only the first takes the place of what there was.
TEST_F(PackRecipes, ABookInSeveralPackets) {
    std::string list = "[[";  // an ingredient of so many: twice in its display, some 60 KB
    for (u32 i = 0; i < 15000; ++i) list += i ? ",\"diamond_sword\"" : "\"diamond_sword\"";
    list += "]]";
    Strings all;
    for (u32 i = 0; i < 40; ++i)
        all.push_back(
            recipe("r" + std::to_string(10 + i), "crafting_shapeless", R"("ingredients":)" + list + R"(,"result":"stick")"));
    go_by(all);
    server::RecipeSet known;
    for (u32 i = 0; i < 40; ++i) known.put(server::find_recipe("x:r" + std::to_string(10 + i)));
    base::ByteBuf out;
    server::BookFrames frames;
    frames.write(out, -1, server::BookFrames::What::kAll, known);  // (-1: nothing is deflated)
    u32 entries = 0;
    std::vector<bool> replaces;
    for (usize at = 0; at < out.len;) {
        proto::Reader r(std::span<const u8>(out.data + at, out.len - at));
        const u32 length = r.varint();
        const usize head = out.len - at - r.remaining();
        ASSERT_LE(at + head + length, out.len);
        EXPECT_LE(length, (1u << 20) + 64);
        EXPECT_EQ(r.varint(), u32{proto::ids::play::cb::kRecipeBookAdd});
        entries += r.varint();
        at += head + length;
        replaces.push_back(out.data[at - 1] != 0);
    }
    EXPECT_EQ(entries, 40u);
    ASSERT_GE(replaces.size(), 3u);
    EXPECT_TRUE(replaces[0]);
    EXPECT_EQ(std::count(replaces.begin(), replaces.end(), true), 1);
}

TEST_F(PackRecipes, WhatIsCutIsNoMoreThanAPacketHolds) {
    // (30 KB each, which stand twice in the display of one: that takes 64. Of the packet's megabyte that is thirty-four of them.)
    std::string list = "[";
    for (u32 i = 0; i < 15000; ++i) list += i ? ",\"diamond_sword\"" : "\"diamond_sword\"";
    list += "]";
    Strings all;
    for (u32 i = 0; i < 40; ++i)
        all.push_back(recipe("c" + std::to_string(10 + i), "stonecutting", R"("ingredient":)" + list + R"(,"result":"stick")"));
    put("a", all);
    part = read({"a"});
    ASSERT_TRUE(part);
    ASSERT_FALSE(wrong.empty());
    EXPECT_LT(wrong.size(), 10u);
    for (const auto& w : wrong) {  // the last of them, and none of the jar's that stand behind
        EXPECT_TRUE(w.id.starts_with("x:c4")) << w.id;
        EXPECT_NE(w.what.find("There are more stonecutting recipes than a client can be told of"), std::string::npos) << w.what;
    }
    EXPECT_LE(part->told.size(), (1u << 20) + (1u << 16));
    // One that is refused for another reason takes nothing of that: of an ingredient that is too long for its display.
    all.clear();
    std::string longer = list;
    longer.pop_back();
    longer += "," + list.substr(1);
    for (u32 i = 0; i < 20; ++i)
        all.push_back(recipe("c" + std::to_string(10 + i), "stonecutting", R"("ingredient":)" + longer + R"(,"result":"stick")"));
    put("a", all);
    read({"a"});
    ASSERT_EQ(wrong.size(), 20u);
    for (const auto& w : wrong) EXPECT_NE(w.what.find("It has more to show"), std::string::npos) << w.what;
}
