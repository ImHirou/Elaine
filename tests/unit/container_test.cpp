// SPDX-License-Identifier: GPL-3.0-or-later
// Recipes, the furnace, and the menus over a chest, a furnace and a crafting grid.
//
// Expected outcomes are worked out by hand from vanilla (26.3): RecipeManager / ShapedRecipePattern
// / ShapelessRecipe / TransmuteRecipe, AbstractFurnaceBlockEntity.serverTick, ChestMenu,
// AbstractFurnaceMenu, CraftingMenu, ResultSlot. The recipes themselves are the jar's (mcgen).
// The same flows, end to end, are what tools/vanilla/container_probe.py replays against a
// vanilla server and this one.
#include <gtest/gtest.h>

#include <limits>
#include <vector>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/food.hpp"
#include "item/recipes.hpp"
#include "item/stations.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/items/inventory.hpp"

#include PROTO_GEN_ITEMS_HPP

using namespace proto;
using item::ItemStack;
using server::Chest;
using server::Containers;
using server::Effect;
using server::Effects;
using server::Furnace;
using server::Menu;
namespace it = proto::gen::item;
namespace inv = server::inv;
using C = sb::ContainerClick;

namespace {

struct Is {
    u32 item, count;
    bool operator==(const Is&) const = default;
};
Is is(const ItemStack& s) { return {s.item(), s.count()}; }
Is is(u32 item_id, u32 count) { return {item_id, count}; }
const Is kNothing{0, 0};
void PrintTo(const Is& s, std::ostream* os) { *os << "item " << s.item << " x " << s.count; }

// A grid from a picture: one letter per cell, '.' for an empty one.
struct Grid {
    ItemStack cell[9];
    Grid(std::string_view rows, std::initializer_list<std::pair<char, u32>> key) {
        u32 k = 0;
        for (const char ch : rows) {
            if (ch == ' ') continue;
            for (const auto& [letter, item_id] : key)
                if (letter == ch) cell[k] = ItemStack(item_id, 1);
            ++k;
        }
    }
};
Is craft3(std::string_view rows, std::initializer_list<std::pair<char, u32>> key) {
    const Grid g(rows, key);
    return is(item::craft(g.cell, 3, 3));
}
Is craft2(std::string_view rows, std::initializer_list<std::pair<char, u32>> key) {
    const Grid g(rows, key);
    return is(item::craft(g.cell, 2, 2));
}

struct Sent {
    u32 id;
    std::vector<u8> body;
};
std::vector<Sent> packets(base::ByteBuf& buf) {
    std::vector<Sent> out;
    const u8* p = buf.data;
    const u8* end = buf.data + buf.len;
    while (p < end) {
        std::span<const u8> frame;
        u32 used = 0;
        EXPECT_EQ(frame_split(p, end, kMaxFrame, frame, used), FrameStatus::Ok);
        Reader r(frame);
        const u32 id = r.varint();
        out.push_back({id, {r.p, r.end}});
        p += used;
    }
    buf.clear();
    return out;
}

// A menu with a chest or a furnace behind it.
struct Fixture {
    Menu m;
    Effects fx;
    Chest chest[2];
    Furnace furnace;
    Containers c;
    Menu::Ctx cx() { return {false, fx, c}; }
    void open_chest(u32 rows) {
        c.chest[0] = chest[0].items;
        c.chest[1] = rows == 6 ? chest[1].items : nullptr;
        m.open(Menu::Kind::kChest, 1, rows);
    }
    void open_furnace() {
        c.furnace = &furnace;
        m.open(Menu::Kind::kFurnace, 2);
    }
    void open_table() { m.open(Menu::Kind::kCrafting, 3); }
    bool click(i32 slot, i32 button, u32 input) { return m.click(slot, button, input, cx()); }
    bool left(i32 slot) { return click(slot, 0, C::kPickup); }
    bool right(i32 slot) { return click(slot, 1, C::kPickup); }
    bool shift(i32 slot) { return click(slot, 0, C::kQuickMove); }
    Is at(i32 slot) {
        m.send_changes(scratch, kNoCompression, c);  // binds the containers for at()
        return is(m.at(slot));
    }
    // The result slot packets (Effect::kSetSlot) since the last call, as what they showed.
    std::vector<Is> results() {
        std::vector<Is> out;
        for (const Effect& e : fx)
            if (e.kind == Effect::kSetSlot) out.push_back(is(e.stack));
        fx.clear();
        return out;
    }
    base::ByteBuf scratch;
};

}  // namespace

// ---------------------------------------------------------------------------- recipes

TEST(Recipes, ShapedAnywhereInTheGridAndMirrored) {
    const auto planks = std::pair{'p', it::kOakPlanks};
    EXPECT_EQ(craft2("pp pp", {planks}), is(it::kCraftingTable, 1));
    EXPECT_EQ(craft3("pp. pp. ...", {planks}), is(it::kCraftingTable, 1));
    EXPECT_EQ(craft3("... .pp .pp", {planks}), is(it::kCraftingTable, 1));  // CraftingInput: the empty border is cut off
    EXPECT_EQ(craft3("..p ..p ...", {planks}), is(it::kStick, 4));
    EXPECT_EQ(craft2("p. p.", {planks}), is(it::kStick, 4));
    EXPECT_EQ(craft3("ppp p.p ppp", {planks}), is(it::kChest, 1));
    // An ingredient is a tag here (#planks): any mix of woods makes a chest.
    EXPECT_EQ(craft3("pbp b.b pbp", {planks, {'b', it::kBirchPlanks}}), is(it::kChest, 1));
    EXPECT_EQ(craft3("ppp ppp ppp", {planks}), kNothing);
    EXPECT_EQ(craft3("p.p ... ...", {planks}), kNothing);  // two planks, but not on top of each other
    // The hoe's pattern is "XX", " #", " #": as laid out, and mirrored - but not upside down.
    const auto iron = std::pair{'i', it::kIronIngot}, stick = std::pair{'s', it::kStick};
    EXPECT_EQ(craft3("ii. .s. .s.", {iron, stick}), is(it::kIronHoe, 1));
    EXPECT_EQ(craft3(".ii .s. .s.", {iron, stick}), is(it::kIronHoe, 1));
    EXPECT_EQ(craft3(".s. .s. ii.", {iron, stick}), kNothing);
    EXPECT_EQ(craft3("... ... ...", {}), kNothing);
}

TEST(Recipes, ShapelessAndTransmute) {
    EXPECT_EQ(craft2("l. ..", {{'l', it::kOakLog}}), is(it::kOakPlanks, 4));
    EXPECT_EQ(craft3("... ..l ...", {{'l', it::kOakLog}}), is(it::kOakPlanks, 4));
    // Every ingredient takes a cell of its own, wherever it lies.
    const auto iron = std::pair{'i', it::kIronIngot}, flint = std::pair{'f', it::kFlint};
    EXPECT_EQ(craft3("f.. ... ..i", {iron, flint}), is(it::kFlintAndSteel, 1));
    EXPECT_EQ(craft2("if ..", {iron, flint}), is(it::kFlintAndSteel, 1));
    EXPECT_EQ(craft2("ii f.", {iron, flint}), kNothing);  // one cell too many
    EXPECT_EQ(craft2("ff ..", {iron, flint}), kNothing);

    // A result with components of its own: the stew remembers its flower.
    const Grid stew("bm rp", {{'b', it::kBowl}, {'m', it::kBrownMushroom}, {'r', it::kRedMushroom}, {'p', it::kPoppy}});
    const ItemStack made = item::craft(stew.cell, 2, 2);
    EXPECT_EQ(is(made), is(it::kSuspiciousStew, 1));
    ASSERT_TRUE(made.has_patch());
    EXPECT_EQ(item::patches().find(made.patch(), item::component::kSuspiciousStewEffects).state, item::Patches::State::kSet);
    EXPECT_TRUE(item::same_item_same_components(made, item::craft(stew.cell, 2, 2)));  // one patch, however often it is made

    // TransmuteRecipe: a bundle and a dye. Dyeing a black bundle black is no recipe.
    EXPECT_EQ(craft2("bd ..", {{'b', it::kBundle}, {'d', it::kBlackDye}}), is(it::kBlackBundle, 1));
    EXPECT_EQ(craft2("d. .b", {{'b', it::kPinkBundle}, {'d', it::kBlackDye}}), is(it::kBlackBundle, 1));
    EXPECT_EQ(craft2("bd ..", {{'b', it::kBlackBundle}, {'d', it::kBlackDye}}), kNothing);
    EXPECT_EQ(craft2("bd d.", {{'b', it::kBundle}, {'d', it::kBlackDye}}), kNothing);  // one dye, no more
}

TEST(Recipes, SmeltingAndFuel) {
    EXPECT_EQ(item::smelting(it::kIronOre).result, it::kIronIngot);
    EXPECT_EQ(item::smelting(it::kIronOre).ticks, 200);
    EXPECT_FLOAT_EQ(item::smelting(it::kIronOre).experience, 0.7f);
    EXPECT_EQ(item::smelting(it::kCobblestone).result, it::kStone);
    EXPECT_EQ(item::smelting(it::kStone).result, it::kSmoothStone);
    EXPECT_EQ(item::smelting(it::kOakLog).count, 1);  // charcoal, from any of #logs_that_burn
    EXPECT_EQ(item::smelting(it::kDirt).result, 0u);
    EXPECT_FALSE(item::smeltable(ItemStack(it::kDirt, 1)));
    EXPECT_TRUE(item::smeltable(ItemStack(it::kCobblestone, 1)));

    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kCoal, 1)), 1600u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kOakPlanks, 3)), 300u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kStick, 1)), 100u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kLavaBucket, 1)), 20000u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kStone, 1)), 0u);
    EXPECT_EQ(item::fuel_ticks({}), 0u);
    EXPECT_EQ(item::crafting_remainder(it::kLavaBucket), it::kBucket);
    EXPECT_EQ(item::crafting_remainder(it::kMilkBucket), it::kBucket);
    EXPECT_EQ(item::crafting_remainder(it::kCoal), 0u);
}

// ---------------------------------------------------------------------------- the furnace

TEST(Furnace, BurnsFuelAndCooks) {
    Furnace f;
    EXPECT_TRUE(f.idle());
    f.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 2));
    EXPECT_EQ(f.cook_total, 200);  // setItem asks the recipe how long it takes
    EXPECT_TRUE(f.idle());         // nothing to burn
    f.set_item(Furnace::kFuel, ItemStack(it::kCoal, 1));
    EXPECT_FALSE(f.idle());

    Furnace::Ticked t = f.tick();  // the coal catches fire, and the first tick of cooking is this one
    EXPECT_TRUE(t.lit_changed);
    EXPECT_TRUE(t.lit);
    EXPECT_TRUE(f.items[Furnace::kFuel].empty());
    EXPECT_EQ(f.lit_remaining, 1600);
    EXPECT_EQ(f.lit_total, 1600);
    EXPECT_EQ(f.cook, 1);
    for (int i = 0; i < 198; ++i) EXPECT_FALSE(f.tick().lit_changed);
    EXPECT_EQ(f.cook, 199);
    EXPECT_TRUE(f.items[Furnace::kResult].empty());
    f.tick();  // the 200th
    EXPECT_EQ(is(f.items[Furnace::kResult]), is(it::kStone, 1));
    EXPECT_EQ(is(f.items[Furnace::kInput]), is(it::kCobblestone, 1));
    EXPECT_EQ(f.cook, 0);
    EXPECT_EQ(f.lit_remaining, 1600 - 199);
    for (int i = 0; i < 200; ++i) f.tick();
    EXPECT_EQ(is(f.items[Furnace::kResult]), is(it::kStone, 2));
    EXPECT_TRUE(f.items[Furnace::kInput].empty());
    EXPECT_EQ(f.data(0), f.lit_remaining);
    EXPECT_EQ(f.data(3), 200);

    // Nothing left to cook: the fire burns down all the same, and only then the block goes dark.
    while (f.lit_remaining > 1) EXPECT_FALSE(f.tick().lit_changed);
    t = f.tick();
    EXPECT_TRUE(t.lit_changed);
    EXPECT_FALSE(t.lit);
    EXPECT_TRUE(f.idle());
}

// A stack of `item` that holds the potion `potion` (its id in minecraft:potion), as PotionContents is kept: the
// potion, no colour, no effects of its own, no name.
ItemStack bottle_of(u32 item, u8 potion) {
    const u8 contents[] = {1, potion, 0, 0, 0};
    item::PatchBuilder patch(0);
    patch.set(proto::gen::component::kPotionContents, contents);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(item, 1, id);
}

// BrewingRecipe, as the table the generator makes of data/minecraft/recipe/brewing: a reagent makes of a bottle
// that holds one potion a bottle that holds another (the potions by their ids in minecraft:potion: water 0,
// awkward 3, strength 34) - and of the bottle another kind of bottle, by gunpowder and dragon's breath.
TEST(Recipes, Brewing) {
    constexpr u8 kWater = 0, kAwkward = 3, kStrength = 34;
    ItemStack made;
    ASSERT_TRUE(item::brewing(bottle_of(it::kPotion, kWater), ItemStack(it::kNetherWart, 1), made));
    EXPECT_TRUE(item::matches(made, bottle_of(it::kPotion, kAwkward)));
    ASSERT_TRUE(item::brewing(bottle_of(it::kLingeringPotion, kAwkward), ItemStack(it::kBlazePowder, 3), made));
    EXPECT_TRUE(item::matches(made, bottle_of(it::kLingeringPotion, kStrength)));
    ASSERT_TRUE(item::brewing(bottle_of(it::kPotion, kStrength), ItemStack(it::kGunpowder, 1), made));
    EXPECT_TRUE(item::matches(made, bottle_of(it::kSplashPotion, kStrength)));
    // What no recipe names: an awkward potion and nether wart, a bottle without a potion, a reagent that is none,
    // nothing.
    EXPECT_FALSE(item::brewing(bottle_of(it::kPotion, kAwkward), ItemStack(it::kNetherWart, 1), made));
    EXPECT_FALSE(item::brewing(ItemStack(it::kPotion, 1), ItemStack(it::kNetherWart, 1), made));
    EXPECT_FALSE(item::brewing(ItemStack(it::kGlassBottle, 1), ItemStack(it::kNetherWart, 1), made));
    // (Stone is a reagent in 26.x: it makes the mundane potion of water.)
    ASSERT_TRUE(item::brewing(bottle_of(it::kPotion, kWater), ItemStack(it::kStone, 1), made));
    EXPECT_TRUE(item::matches(made, bottle_of(it::kPotion, 1)));
    EXPECT_FALSE(item::brewing(bottle_of(it::kPotion, kWater), ItemStack(it::kDirt, 1), made));
    EXPECT_FALSE(item::brewing(bottle_of(it::kPotion, kWater), ItemStack(), made));
    // The slots of its menu: what a bottle's place takes, what is a reagent, what is fuel and for how many brews.
    EXPECT_TRUE(item::potion_input(ItemStack(it::kGlassBottle, 1)) && item::potion_input(ItemStack(it::kSplashPotion, 1)));
    EXPECT_FALSE(item::potion_input(ItemStack(it::kNetherWart, 1)) || item::potion_input(ItemStack()));
    EXPECT_TRUE(item::brewing_reagent(ItemStack(it::kNetherWart, 1)) && item::brewing_reagent(ItemStack(it::kBlazePowder, 1)));
    EXPECT_FALSE(item::brewing_reagent(ItemStack(it::kDirt, 1)) || item::brewing_reagent(ItemStack(it::kPotion, 1)));
    EXPECT_EQ(item::brewing_fuel(ItemStack(it::kBlazePowder, 2)), 20u);
    EXPECT_EQ(item::brewing_fuel(ItemStack(it::kBlazeRod, 1)), 0u);
}

// BrewingStandMenu, over five stacks and four numbers: where a shift-click sends a stack, and what each slot takes.
TEST(Menu, BrewingStand) {
    Menu m;
    Chest stand;
    Effects fx;
    Containers c;
    c.chest[0] = stand.items;
    c.numbers = stand.num;
    const Menu::Ctx cx{false, fx, c};
    m.open(Menu::Kind::kBrewing, 3);
    EXPECT_EQ(m.slot_count(), 41);  // 5 + 27 + 9
    // The hotbar is slots 32 .. 40: blaze powder, nether wart, three bottles of water, stone.
    m.inv.items[0] = ItemStack(it::kBlazePowder, 5);
    m.inv.items[1] = ItemStack(it::kNetherWart, 4);
    m.inv.items[2] = bottle_of(it::kPotion, 0);
    m.inv.items[3] = bottle_of(it::kPotion, 0);
    m.inv.items[4] = ItemStack(it::kGlassBottle, 3);
    m.inv.items[5] = ItemStack(it::kDirt, 7);
    ASSERT_TRUE(m.click(32, 0, C::kQuickMove, cx));  // fuel: all of it
    EXPECT_EQ(stand.items[4].count(), 5u);
    EXPECT_TRUE(m.inv.items[0].empty());
    ASSERT_TRUE(m.click(33, 0, C::kQuickMove, cx));  // the reagent
    EXPECT_EQ(stand.items[3].count(), 4u);
    ASSERT_TRUE(m.click(34, 0, C::kQuickMove, cx));  // bottles: one a place
    ASSERT_TRUE(m.click(35, 0, C::kQuickMove, cx));
    ASSERT_TRUE(m.click(36, 0, C::kQuickMove, cx));
    EXPECT_EQ(stand.items[0].item(), it::kPotion);
    EXPECT_EQ(stand.items[1].item(), it::kPotion);
    EXPECT_EQ(stand.items[2].item(), it::kGlassBottle);
    EXPECT_EQ(stand.items[2].count(), 1u);
    EXPECT_EQ(m.inv.items[4].count(), 2u);
    ASSERT_TRUE(m.click(37, 0, C::kQuickMove, cx));  // dirt: into the inventory's other half
    EXPECT_TRUE(m.inv.items[5].empty());
    EXPECT_EQ(m.inv.items[9].item(), it::kDirt);
    // A click with dirt on the cursor puts nothing into a bottle's place, the reagent's or the fuel's.
    ASSERT_TRUE(m.click(5, 0, C::kPickup, cx));
    ASSERT_EQ(m.carried.item(), it::kDirt);
    for (const i32 slot : {0, 3, 4}) {
        const ItemStack before = stand.items[slot];
        ASSERT_TRUE(m.click(slot, 0, C::kPickup, cx));
        EXPECT_TRUE(item::matches(stand.items[slot], before)) << "slot " << slot;
    }
    EXPECT_EQ(m.carried.item(), it::kDirt);
    // Out of the stand a shift-click goes to the far end of the inventory.
    ASSERT_TRUE(m.click(5, 0, C::kPickup, cx));
    ASSERT_TRUE(m.click(3, 0, C::kQuickMove, cx));
    EXPECT_TRUE(stand.items[3].empty());
    EXPECT_EQ(m.inv.items[8].item(), it::kNetherWart);
}

TEST(Recipes, ThreeCookers) {
    using item::Cooker;
    // Each of the three has recipes of its own type; a blasting recipe takes as long as the
    // smelting one (it is the fuel that is twice as fast in a blast furnace).
    EXPECT_EQ(item::cooking(Cooker::kBlasting, it::kIronOre).result, it::kIronIngot);
    EXPECT_EQ(item::cooking(Cooker::kBlasting, it::kIronOre).ticks, 200);
    EXPECT_EQ(item::cooking(Cooker::kBlasting, it::kCobblestone).result, 0u);
    EXPECT_EQ(item::cooking(Cooker::kBlasting, it::kBeef).result, 0u);
    // A campfire cooks what a smoker does, in six hundred ticks - and no ore.
    EXPECT_EQ(item::cooking(Cooker::kCampfire, it::kBeef).result, it::kCookedBeef);
    EXPECT_EQ(item::cooking(Cooker::kCampfire, it::kBeef).ticks, 600);
    EXPECT_EQ(item::cooking(Cooker::kCampfire, it::kIronOre).result, 0u);
    EXPECT_FALSE(item::fast_cooking(Cooker::kCampfire));
    EXPECT_EQ(item::cooking(Cooker::kSmoking, it::kBeef).result, it::kCookedBeef);
    EXPECT_EQ(item::cooking(Cooker::kSmoking, it::kBeef).ticks, 200);
    EXPECT_EQ(item::cooking(Cooker::kSmoking, it::kIronOre).result, 0u);
    EXPECT_EQ(item::cooking(Cooker::kSmelting, it::kBeef).result, it::kCookedBeef);
    EXPECT_TRUE(item::cookable(Cooker::kSmoking, ItemStack(it::kKelp, 1)));
    EXPECT_FALSE(item::cookable(Cooker::kBlasting, ItemStack(it::kKelp, 1)));
    // #fast_cooking: a fuel burns half as long there.
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kCoal, 1), true), 800u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kStick, 1), true), 50u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kLavaBucket, 1), true), 10000u);
    EXPECT_EQ(item::fuel_ticks(ItemStack(it::kStone, 1), true), 0u);
}

TEST(Furnace, ASmokerCooksTwiceAsFastOnHalfTheFuel) {
    Furnace f;
    f.type = item::Cooker::kSmoking;
    f.set_item(Furnace::kInput, ItemStack(it::kBeef, 2));
    EXPECT_EQ(f.cook_total, 200);  // no fuel has been lit: the speed is still one
    f.set_item(Furnace::kFuel, ItemStack(it::kCoal, 1));
    EXPECT_TRUE(f.tick().lit_changed);
    EXPECT_EQ(f.lit_remaining, 800);
    EXPECT_EQ(f.lit_total, 800);
    EXPECT_EQ(f.speed, 2.0f);
    EXPECT_EQ(f.cook_total, 100);  // the time is worked out again as the fuel catches
    EXPECT_EQ(f.cook, 1);
    for (int i = 0; i < 98; ++i) f.tick();
    EXPECT_TRUE(f.items[Furnace::kResult].empty());
    f.tick();  // the 100th
    EXPECT_EQ(is(f.items[Furnace::kResult]), is(it::kCookedBeef, 1));
    EXPECT_EQ(f.cook_total, 100);
    // Another input while that fuel burns: its time is the faster one from the start.
    f.set_item(Furnace::kInput, ItemStack(it::kPorkchop, 1));
    EXPECT_EQ(f.cook_total, 100);
    // What a smoker does not smoke takes the standard time, and never begins.
    f.set_item(Furnace::kInput, ItemStack(it::kIronOre, 1));
    EXPECT_EQ(f.cook_total, 200);
    f.tick();
    EXPECT_EQ(f.cook, 0);

    // A blast furnace: ore, not stone. A stick burns for 50 ticks there - half an ingot.
    Furnace b;
    b.type = item::Cooker::kBlasting;
    b.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 1));
    b.set_item(Furnace::kFuel, ItemStack(it::kStick, 1));
    EXPECT_FALSE(b.tick().lit_changed);
    EXPECT_EQ(is(b.items[Furnace::kFuel]), is(it::kStick, 1));
    b.set_item(Furnace::kInput, ItemStack(it::kIronOre, 1));
    EXPECT_TRUE(b.tick().lit_changed);
    EXPECT_EQ(b.lit_total, 50);
    EXPECT_EQ(b.cook_total, 100);
    for (int i = 0; i < 48; ++i) b.tick();
    EXPECT_EQ(b.cook, 49);
    EXPECT_EQ(b.lit_remaining, 2);
    EXPECT_FALSE(b.tick().lit_changed);
    EXPECT_TRUE(b.tick().lit_changed);  // out, with nothing to light: what was cooked cools
    EXPECT_FALSE(b.idle());
    EXPECT_TRUE(b.items[Furnace::kResult].empty());
    // A second stick: the half that was done is kept, at the speed of the new fuel.
    b.set_item(Furnace::kFuel, ItemStack(it::kStick, 1));
    const i32 before = b.cook;
    b.tick();
    EXPECT_EQ(b.cook_total, 100);
    EXPECT_EQ(b.cook, before + 1);
}

TEST(Furnace, EdgesOfTheTick) {
    // A lava bucket leaves its bucket in the fuel slot.
    Furnace f;
    f.set_item(Furnace::kInput, ItemStack(it::kIronOre, 1));
    f.set_item(Furnace::kFuel, ItemStack(it::kLavaBucket, 1));
    f.tick();
    EXPECT_EQ(is(f.items[Furnace::kFuel]), is(it::kBucket, 1));
    EXPECT_EQ(f.lit_total, 20000);

    // A result slot that cannot take the result: nothing is lit.
    Furnace full;
    full.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 1));
    full.set_item(Furnace::kFuel, ItemStack(it::kCoal, 1));
    full.set_item(Furnace::kResult, ItemStack(it::kIronIngot, 1));
    EXPECT_FALSE(full.tick().lit_changed);
    EXPECT_EQ(is(full.items[Furnace::kFuel]), is(it::kCoal, 1));
    full.set_item(Furnace::kResult, ItemStack(it::kStone, 64));
    EXPECT_FALSE(full.tick().lit_changed);
    full.set_item(Furnace::kResult, ItemStack(it::kStone, 63));
    EXPECT_TRUE(full.tick().lit_changed);

    // The fuel runs out half-way: what was cooked cools off at twice the speed.
    Furnace cold;
    cold.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 1));
    cold.set_item(Furnace::kFuel, ItemStack(it::kStick, 1));  // 100 ticks
    for (int i = 0; i < 100; ++i) cold.tick();
    EXPECT_EQ(cold.cook, 100);
    EXPECT_EQ(cold.lit_remaining, 1);
    EXPECT_TRUE(cold.tick().lit_changed);  // out: this tick still counted as cooking? no - the fire is gone
    EXPECT_EQ(cold.cook, 98);
    cold.tick();
    EXPECT_EQ(cold.cook, 96);
    // Another kind of input starts from nothing; more of the same does not.
    cold.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 5));
    EXPECT_EQ(cold.cook, 96);
    cold.set_item(Furnace::kInput, ItemStack(it::kIronOre, 1));
    EXPECT_EQ(cold.cook, 0);
    cold.set_item(Furnace::kInput, {});
    EXPECT_EQ(cold.cook_total, 200);  // BURN_TIME_STANDARD for nothing

    // A wet sponge dries into the bucket standing in the fuel slot.
    Furnace sponge;
    sponge.set_item(Furnace::kInput, ItemStack(it::kWetSponge, 1));
    sponge.set_item(Furnace::kFuel, ItemStack(it::kCoal, 1));
    sponge.tick();
    sponge.set_item(Furnace::kFuel, ItemStack(it::kBucket, 1));
    for (int i = 0; i < 199; ++i) sponge.tick();
    EXPECT_EQ(is(sponge.items[Furnace::kResult]), is(it::kSponge, 1));
    EXPECT_EQ(is(sponge.items[Furnace::kFuel]), is(it::kWaterBucket, 1));
}

// A tag may give a furnace any ints and any speed: Java's sums wrap, its casts stop at an int's ends, and "Math.clamp" (the
// smaller of the upper end and what is not below the lower) gives the upper end where that is the lesser of the two.
TEST(Furnace, NumbersOnlyATagGives) {
    constexpr i32 kMost = std::numeric_limits<i32>::max(), kLeast = std::numeric_limits<i32>::min();
    Furnace f;
    f.lit_remaining = f.lit_total = 1000;
    f.speed = 1e-30f;
    f.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 2));
    EXPECT_EQ(f.cook_total, kMost);  // two hundred ticks at that speed
    f.cook = kMost;
    f.tick();
    EXPECT_EQ(f.cook, kLeast);  // one more than the most: it has all its time to cook still
    EXPECT_TRUE(f.items[Furnace::kResult].empty());
    f.cook_total = kLeast;
    f.tick();  // ...and with so little to do it is done
    EXPECT_EQ(is(f.items[Furnace::kResult]), is(it::kStone, 1));
    EXPECT_EQ(f.cook, 0);
    EXPECT_EQ(f.cook_total, kMost);

    // Fuel that is lit keeps the share that is done, a float's: of all but one tick all.
    Furnace late;
    late.set_item(Furnace::kInput, ItemStack(it::kCobblestone, 1));
    late.set_item(Furnace::kFuel, ItemStack(it::kCoal, 1));
    late.cook = kMost - 1, late.cook_total = kMost;
    EXPECT_TRUE(late.tick().lit_changed);
    EXPECT_EQ(is(late.items[Furnace::kResult]), is(it::kStone, 1));

    Furnace cold;
    cold.cook = 10, cold.cook_total = -5;
    cold.tick();
    EXPECT_EQ(cold.cook, 0);  // "Math.clamp(cookingTimer - 2, 0, Math.max(0, cookingTotalTime))"
}

// ---------------------------------------------------------------------------- menus

TEST(ContainerMenu, ChestSlotsAndShiftClicks) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kStone, 10);  // hotbar 0
    f.m.inv.items[9] = ItemStack(it::kDirt, 5);    // the first slot above the hotbar
    f.chest[0].items[3] = ItemStack(it::kStone, 60);
    f.open_chest(3);
    EXPECT_EQ(f.m.slot_count(), 63);
    EXPECT_EQ(f.m.container_id(), 1u);
    EXPECT_EQ(f.at(3), is(it::kStone, 60));
    EXPECT_EQ(f.at(27), is(it::kDirt, 5));    // the inventory follows the chest
    EXPECT_EQ(f.at(54), is(it::kStone, 10));  // ...and the hotbar the inventory

    EXPECT_TRUE(f.shift(54));  // onto the stack in the chest, the rest into its first free slot
    EXPECT_EQ(is(f.chest[0].items[3]), is(it::kStone, 64));
    EXPECT_EQ(is(f.chest[0].items[0]), is(it::kStone, 6));
    EXPECT_TRUE(f.m.inv.items[0].empty());
    EXPECT_TRUE(f.shift(3));  // out of the chest: the hotbar first, from its far end
    EXPECT_EQ(is(f.m.inv.items[8]), is(it::kStone, 64));
    EXPECT_TRUE(f.chest[0].items[3].empty());

    EXPECT_TRUE(f.left(0));  // pick up, put down half
    EXPECT_EQ(is(f.m.carried), is(it::kStone, 6));
    EXPECT_TRUE(f.right(26));
    EXPECT_EQ(is(f.chest[0].items[26]), is(it::kStone, 1));
    EXPECT_FALSE(f.m.at(26).empty());

    // Closing: the cursor goes back, and the player's own menu knows what the client holds.
    base::ByteBuf out;
    f.m.send_all(out, kNoCompression, f.c);
    out.clear();
    f.m.close(f.cx());
    EXPECT_EQ(f.m.kind(), Menu::Kind::kInventory);
    EXPECT_TRUE(f.m.carried.empty());
    EXPECT_EQ(f.m.container_id(), 0u);
    f.c = {};
    f.m.send_changes(out, kNoCompression);
    // Only what the own menu never told: its 10 slots that the chest menu does not show
    // (result, grid, armour, off hand) - plus the slot the cursor went back into, and the cursor.
    const auto sent = packets(out);
    u32 slots = 0;
    for (const Sent& s : sent) slots += s.id == ids::play::cb::kContainerSetSlot;
    EXPECT_EQ(slots, 10u + 1u);
}

TEST(ContainerMenu, DoubleChestIsTwoContainers) {
    Fixture f;
    f.chest[1].items[0] = ItemStack(it::kDirt, 1);
    f.open_chest(6);
    EXPECT_EQ(f.m.slot_count(), 90);
    EXPECT_EQ(f.at(27), is(it::kDirt, 1));  // the second half begins at slot 27
    f.m.inv.items[9] = ItemStack(it::kStone, 3);
    EXPECT_EQ(f.at(54), is(it::kStone, 3));
    EXPECT_TRUE(f.shift(54));
    EXPECT_EQ(is(f.chest[0].items[0]), is(it::kStone, 3));
    // A drag over slots of both halves and of the inventory, 80 and above.
    f.m.carried = ItemStack(it::kStone, 9);
    EXPECT_TRUE(f.click(-999, 0, C::kQuickCraft));
    for (const i32 slot : {1, 53, 89}) EXPECT_TRUE(f.click(slot, 1, C::kQuickCraft));
    EXPECT_TRUE(f.click(-999, 2, C::kQuickCraft));
    EXPECT_EQ(is(f.chest[0].items[1]), is(it::kStone, 3));
    EXPECT_EQ(is(f.chest[1].items[26]), is(it::kStone, 3));
    EXPECT_EQ(is(f.m.inv.items[8]), is(it::kStone, 3));
    EXPECT_TRUE(f.m.carried.empty());
}

TEST(ContainerMenu, FurnaceSlots) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kCoal, 8);
    f.m.inv.items[1] = ItemStack(it::kCobblestone, 20);
    f.m.inv.items[2] = ItemStack(it::kDirt, 4);
    f.m.inv.items[3] = ItemStack(it::kBucket, 16);
    f.open_furnace();
    EXPECT_EQ(f.m.slot_count(), 39);
    // AbstractFurnaceMenu.quickMoveStack: what smelts goes to the input, what burns to the fuel,
    // everything else between the hotbar and the rest of the inventory.
    EXPECT_TRUE(f.shift(30));
    EXPECT_EQ(is(f.furnace.items[Furnace::kFuel]), is(it::kCoal, 8));
    EXPECT_TRUE(f.shift(31));
    EXPECT_EQ(is(f.furnace.items[Furnace::kInput]), is(it::kCobblestone, 20));
    EXPECT_EQ(f.furnace.cook_total, 200);  // Slot.set reached the furnace's setItem
    EXPECT_TRUE(f.shift(32));
    EXPECT_EQ(is(f.m.inv.items[9]), is(it::kDirt, 4));
    EXPECT_TRUE(f.furnace.items[Furnace::kResult].empty());

    // The fuel slot takes fuel and a single empty bucket; the result slot takes nothing.
    f.m.carried = ItemStack(it::kDirt, 1);
    EXPECT_TRUE(f.left(1));
    EXPECT_EQ(is(f.m.carried), is(it::kDirt, 1));
    EXPECT_TRUE(f.left(2));
    EXPECT_EQ(is(f.m.carried), is(it::kDirt, 1));
    f.m.carried = {};
    f.furnace.items[Furnace::kFuel] = {};
    EXPECT_TRUE(f.left(33));  // the buckets
    EXPECT_TRUE(f.left(1));
    EXPECT_EQ(is(f.furnace.items[Furnace::kFuel]), is(it::kBucket, 1));
    EXPECT_EQ(is(f.m.carried), is(it::kBucket, 15));
    EXPECT_TRUE(f.left(33));

    // The result comes out by a click or a shift-click, into the hotbar's far end first.
    f.furnace.items[Furnace::kResult] = ItemStack(it::kStone, 7);
    EXPECT_TRUE(f.shift(2));
    EXPECT_EQ(is(f.m.inv.items[8]), is(it::kStone, 7));

    // What the menu shows of the fire: four numbers, sent whole and then as they change.
    base::ByteBuf out;
    f.furnace.lit_remaining = 77;
    f.furnace.lit_total = 1600;
    f.m.send_all(out, kNoCompression, f.c);
    auto sent = packets(out);
    ASSERT_EQ(sent.size(), 5u);
    EXPECT_EQ(sent[0].id, ids::play::cb::kContainerSetContent);
    for (u32 i = 0; i < 4; ++i) {
        ASSERT_EQ(sent[1 + i].id, ids::play::cb::kContainerSetData);
        Reader r(sent[1 + i].body.data(), sent[1 + i].body.size());
        EXPECT_EQ(r.varint(), 2u);  // the container id
        EXPECT_EQ(r.be16(), i);
        EXPECT_EQ(static_cast<i16>(r.be16()), i == 0 ? 77 : i == 1 ? 1600 : i == 3 ? 200 : 0);
        EXPECT_TRUE(r.done());
    }
    f.m.send_changes(out, kNoCompression, f.c);
    EXPECT_EQ(out.len, 0u);
    f.furnace.lit_remaining = 76;
    f.m.send_changes(out, kNoCompression, f.c);
    sent = packets(out);
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].id, ids::play::cb::kContainerSetData);
}

TEST(ContainerMenu, CraftingTable) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kOakPlanks, 64);
    f.open_table();
    EXPECT_EQ(f.m.slot_count(), 46);
    EXPECT_EQ(f.at(37), is(it::kOakPlanks, 64));
    // Planks onto the cursor, one into each of two cells on top of each other: sticks.
    EXPECT_TRUE(f.left(37));
    EXPECT_TRUE(f.right(1));
    EXPECT_EQ(f.results(), (std::vector<Is>{is(it::kOakButton, 1)}));  // one plank alone is a button
    EXPECT_TRUE(f.right(4));
    EXPECT_EQ(f.results(), (std::vector<Is>{is(it::kStick, 4)}));
    EXPECT_EQ(f.at(0), is(it::kStick, 4));
    EXPECT_TRUE(f.left(37));  // the rest of the planks back
    // Taking the result uses one of each ingredient - and the grid says what it makes after
    // every one of them (TransientCraftingContainer.removeItem): two cells, two packets, the
    // first of them about the plank that is left for a moment.
    EXPECT_TRUE(f.left(0));
    EXPECT_EQ(is(f.m.carried), is(it::kStick, 4));
    EXPECT_EQ(f.results(), (std::vector<Is>{is(it::kOakButton, 1), kNothing}));
    EXPECT_EQ(f.at(1), kNothing);
    EXPECT_EQ(f.at(4), kNothing);
    EXPECT_EQ(f.at(0), kNothing);
    f.m.carried = {};

    // Shift-click on the result crafts for as long as the grid makes the same thing.
    f.m.carried = ItemStack(it::kOakPlanks, 6);
    EXPECT_TRUE(f.click(-999, 0, C::kQuickCraft));  // a drag: three planks each in two cells
    EXPECT_TRUE(f.click(2, 1, C::kQuickCraft));
    EXPECT_TRUE(f.click(5, 1, C::kQuickCraft));
    EXPECT_TRUE(f.click(-999, 2, C::kQuickCraft));
    EXPECT_EQ(f.at(0), is(it::kStick, 4));
    f.fx.clear();
    EXPECT_TRUE(f.shift(0));
    EXPECT_EQ(f.at(0), kNothing);
    EXPECT_EQ(f.at(2), kNothing);
    u32 sticks = 0;
    for (u32 i = 0; i < inv::kItems; ++i) sticks += f.m.inv.items[i].item() == it::kStick ? f.m.inv.items[i].count() : 0;
    EXPECT_EQ(sticks, 12u);

    // What an ingredient leaves behind stays in its cell: a cake's three buckets.
    f.fx.clear();
    const u32 cake[9] = {it::kMilkBucket, it::kMilkBucket, it::kMilkBucket, it::kSugar, it::kEgg,
                         it::kSugar,      it::kWheat,      it::kWheat,      it::kWheat};
    for (i32 k = 0; k < 9; ++k) {
        f.m.carried = ItemStack(cake[k], 1);
        EXPECT_TRUE(f.left(1 + k));
    }
    EXPECT_EQ(f.at(0), is(it::kCake, 1));
    EXPECT_TRUE(f.left(0));
    EXPECT_EQ(is(f.m.carried), is(it::kCake, 1));
    EXPECT_EQ(f.at(1), is(it::kBucket, 1));
    EXPECT_EQ(f.at(3), is(it::kBucket, 1));
    EXPECT_EQ(f.at(4), kNothing);
    EXPECT_EQ(f.at(0), kNothing);

    // Closing hands the grid back (CraftingMenu.removed) along with the cursor.
    f.m.close(f.cx());
    u32 buckets = 0;
    for (u32 i = 0; i < inv::kItems; ++i) buckets += f.m.inv.items[i].item() == it::kBucket ? f.m.inv.items[i].count() : 0;
    EXPECT_EQ(buckets, 3u);
    EXPECT_EQ(f.m.kind(), Menu::Kind::kInventory);
}

TEST(ContainerMenu, TheInventorysOwnGrid) {
    // InventoryMenu: the same result slot over a 2x2 grid, container id 0.
    Menu m;
    Effects fx;
    const Menu::Ctx cx{false, fx};
    m.inv.items[0] = ItemStack(it::kOakLog, 3);
    EXPECT_TRUE(m.click(36, 0, C::kPickup, cx));
    EXPECT_TRUE(m.click(1, 0, C::kPickup, cx));
    ASSERT_EQ(fx.size(), 1u);
    EXPECT_EQ(fx[0].kind, Effect::kSetSlot);
    EXPECT_EQ(fx[0].slot, 0);  // the container id
    EXPECT_EQ(is(fx[0].stack), is(it::kOakPlanks, 4));
    EXPECT_EQ(is(m.at(0)), is(it::kOakPlanks, 4));
    fx.clear();
    EXPECT_TRUE(m.click(0, 0, C::kQuickMove, cx));  // three logs, twelve planks
    EXPECT_TRUE(m.at(0).empty());
    EXPECT_TRUE(m.at(1).empty());
    u32 planks = 0;
    for (u32 i = 0; i < inv::kItems; ++i) planks += m.inv.items[i].item() == it::kOakPlanks ? m.inv.items[i].count() : 0;
    EXPECT_EQ(planks, 12u);
    // The result cannot be put back, and a double click does not gather it.
    m.craft[0] = ItemStack(it::kOakLog, 1);
    m.carried = ItemStack(it::kOakPlanks, 1);
    EXPECT_TRUE(m.click(1, 0, C::kPickup, cx));  // swaps the log out: a plank alone makes a button
    m.carried = ItemStack(it::kStone, 1);
    const Is before = is(m.at(0));
    EXPECT_TRUE(m.click(0, 0, C::kPickup, cx));
    EXPECT_EQ(is(m.at(0)), before);
    EXPECT_EQ(is(m.carried), is(it::kStone, 1));
}

// ---------------------------------------------------------------------------- what is copied is counted

namespace {

// `s` with a tag of its own of `bytes` bytes and nine more (CUSTOM_DATA as a client sends it: {a:"xxx..."}).
ItemStack laden(ItemStack s, u16 bytes) {
    std::vector<u8> tag = {10, 8, 0, 1, 'a', static_cast<u8>(bytes >> 8), static_cast<u8>(bytes)};
    tag.insert(tag.end(), bytes, 'x');
    tag.push_back(0);
    item::PatchBuilder b(s.patch());
    b.set(item::component::kCustomData, tag);
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(s.item(), s.count(), id);
}

}  // namespace

// Whatever is made of a stack has its components copied into it, at each change of what lies there. What that came to is what a
// player pays for (Menu::worked, Game::pay_copy), and whether a click may do it is asked before (Menu::at_work).
TEST(ContainerMenu, WhatIsMadeOfHeavyStacksIsCounted) {
    const ItemStack box = laden(ItemStack(it::kShulkerBox, 1), 5000);
    const u32 bytes = item::patch_bytes(box);
    ASSERT_GT(bytes, 5000u);
    Menu m;
    Effects fx;
    const Menu::Ctx cx{false, fx};
    m.inv.items[0] = box;
    m.inv.items[1] = ItemStack(it::kRedDye, 2);
    EXPECT_EQ(m.at_work(36), 0u);  // to lie in the inventory, and to be moved there, is no work
    EXPECT_TRUE(m.click(36, 0, C::kPickup, cx));
    EXPECT_EQ(m.at_work(37), 0u);
    EXPECT_EQ(m.at_work(1), bytes);     // to be laid into the grid is
    EXPECT_EQ(m.at_work(-999), bytes);  // ...and a drag over it ends with a click outside of the window
    EXPECT_EQ(m.worked(), 0u);
    EXPECT_TRUE(m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), bytes);
    EXPECT_EQ(m.worked(), 0u);
    EXPECT_EQ(m.at_work(37), bytes);  // it lies there: a double click elsewhere may take it out
    EXPECT_TRUE(m.click(37, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), 0u);
    EXPECT_TRUE(m.click(2, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), bytes);
    EXPECT_EQ(is(m.at(0)), is(it::kRedShulkerBox, 1));
    EXPECT_EQ(item::patch_bytes(m.at(0)), bytes);
    // Taken: the recipe is looked up once more, and then the box is gone.
    EXPECT_TRUE(m.click(0, 0, C::kQuickMove, cx));
    EXPECT_EQ(m.worked(), bytes);
    EXPECT_EQ(m.at_work(37), 0u);

    // A shift-click makes as many as there are, and each of them of all four stacks as each of the four grows less. Three each:
    // the first two times five looks at four stacks, the last time at four, three, two, one and none.
    for (ItemStack& cell : m.craft) cell = laden(ItemStack(it::kStone, 3), 1000);
    const u32 stone = item::patch_bytes(m.craft[0]);
    EXPECT_TRUE(m.click(1, 1, C::kPickup, cx));  // half of one is taken and put back: the grid sees what lies in it
    EXPECT_TRUE(m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), 8u * stone);
    EXPECT_EQ(is(m.at(0)), is(it::kStoneBricks, 4));
    EXPECT_TRUE(m.click(0, 0, C::kQuickMove, cx));
    EXPECT_EQ(m.worked(), (5u * 4 + 5 * 4 + 4 + 3 + 2 + 1) * stone);

    // The player's own grid is the same one while another menu is open, and that one's work is its own.
    m.craft[0] = box;
    m.open(Menu::Kind::kCrafting, 1);
    EXPECT_EQ(m.at_work(10), 0u);
    EXPECT_EQ(m.own_at_work(1), bytes);
    m.carried = box;
    EXPECT_TRUE(m.click(5, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), bytes);
    EXPECT_EQ(m.at_work(10), bytes);
    m.close(cx);
    m.craft[0] = {};
    EXPECT_EQ(m.at_work(9), 0u);

    // An anvil, with each name that is typed; a loom, a grindstone with each change and each button.
    m.open(Menu::Kind::kAnvil, 2);
    m.carried = laden(ItemStack(it::kDiamondSword, 1), 5000);
    EXPECT_EQ(m.at_work(-1), bytes);
    EXPECT_TRUE(m.click(0, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), bytes);
    EXPECT_TRUE(m.rename("Sting", cx));
    EXPECT_EQ(m.worked(), bytes);
    m.close(cx);
    m.open(Menu::Kind::kLoom, 3);
    m.carried = laden(ItemStack(it::kWhiteBanner, 1), 5000);
    EXPECT_TRUE(m.click(0, 0, C::kPickup, cx));
    m.carried = ItemStack(it::kRedDye, 1);
    EXPECT_TRUE(m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(m.worked(), 2u * bytes);
    EXPECT_TRUE(m.button(1, cx));
    EXPECT_EQ(m.worked(), bytes);
    EXPECT_EQ(m.at_work(-1), bytes);
    m.close(cx);

    // A chest makes nothing of what it holds.
    ItemStack items[Chest::kSlots];
    items[0] = box;
    Containers c;
    c.chest[0] = items;
    m.open(Menu::Kind::kChest, 4, 3);
    EXPECT_EQ(m.at_work(0, c), 0u);
}

// CrafterMenu shows what its nine would make. They are looked at every tick; what they make is made when one of them changed.
TEST(ContainerMenu, WhatACrafterShowsIsMadeOnce) {
    Fixture f;
    f.c.chest[0] = f.chest[0].items;
    f.c.crafter = &f.chest[0];
    f.m.open(Menu::Kind::kChest, 1, 1, 9, true);
    const i32 shown = 9 + 36;
    EXPECT_EQ(f.at(shown), kNothing);
    const ItemStack box = laden(ItemStack(it::kShulkerBox, 1), 5000);
    const u32 bytes = item::patch_bytes(box);
    f.chest[0].items[0] = box;
    EXPECT_EQ(f.m.at_work(0, f.c), bytes);
    EXPECT_EQ(f.at(shown), kNothing);  // a box alone makes nothing - which was found out
    EXPECT_EQ(f.m.worked(), bytes);
    f.chest[0].items[4] = ItemStack(it::kRedDye, 2);
    EXPECT_EQ(f.at(shown), is(it::kRedShulkerBox, 1));
    EXPECT_EQ(f.m.worked(), bytes);
    for (u32 tick = 0; tick < 20; ++tick) EXPECT_EQ(f.at(shown), is(it::kRedShulkerBox, 1));
    f.m.send_all(f.scratch, kNoCompression, f.c);
    EXPECT_EQ(f.m.worked(), 0u);
    f.chest[0].items[4] = ItemStack(it::kBlueDye, 2);
    EXPECT_EQ(f.at(shown), is(it::kBlueShulkerBox, 1));
    EXPECT_EQ(item::patch_bytes(f.m.at(shown)), bytes);
    EXPECT_EQ(f.m.worked(), bytes);
    f.chest[0].items[0] = {};
    EXPECT_EQ(f.at(shown), kNothing);
    EXPECT_EQ(f.m.worked(), 0u);
    // Another crafter's: nothing of the last one is left.
    f.m.close(f.cx());
    f.m.open(Menu::Kind::kChest, 2, 1, 9, true);
    EXPECT_EQ(f.at(shown), kNothing);
}

// ---------------------------------------------------------------------------- the anvil

namespace {

// An AnvilMenu, by somebody of `level` levels. Slots: 0 and 1 the anvil, 2 the result, 3.. the inventory.
struct Anvil {
    Menu m;
    Effects fx;
    bool creative = false;
    i32 level = 30;
    Anvil() { m.open(Menu::Kind::kAnvil, 1); }
    Menu::Ctx cx() { return {creative, fx, {}, level}; }
    void put(i32 slot, ItemStack stack) {
        m.carried = std::move(stack);
        EXPECT_TRUE(m.click(slot, 0, C::kPickup, cx()));
    }
    bool take() { return m.click(2, 0, C::kPickup, cx()) && !m.carried.empty(); }
    // The levels the last taking cost, -1 if nothing was taken.
    i32 paid() {
        i32 cost = -1;
        for (const Effect& e : fx)
            if (e.kind == Effect::kAnvilTaken) cost = e.value;
        fx.clear();
        return cost;
    }
};

ItemStack with(ItemStack s, u32 type, std::initializer_list<u8> value) {
    item::PatchBuilder b(s.patch());
    b.set(type, std::span<const u8>(value.begin(), value.size()));
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(s.item(), s.count(), id);
}
// (`damage` under 128: a VarInt of one byte.)
ItemStack worn(u32 what, u8 damage) { return with(ItemStack(what, 1), item::component::kDamage, {damage}); }
// (ItemEnchantments on the wire: how many, then the enchantment and its level.)
ItemStack enchanted(ItemStack s, u8 enchantment, u8 level, u32 type = item::component::kEnchantments) {
    return with(std::move(s), type, {1, enchantment, level});
}
u32 number(const ItemStack& s, u32 type) {
    const item::Patches::Found f = item::effective(s, type);
    u32 v = 0;
    if (f.state == item::Patches::State::kSet) proto::get_varint_slow(f.value.data(), f.value.data() + f.value.size(), v);
    return v;
}
u32 level_of(const ItemStack& s, u32 enchantment, u32 type = item::component::kEnchantments) {
    const item::Patches::Found f = item::effective(s, type);
    if (f.state != item::Patches::State::kSet) return 0;
    proto::Reader r(f.value);
    for (u32 n = r.varint(); n > 0; --n) {
        const u32 e = r.varint(), lv = r.varint();
        if (e == enchantment) return lv;
    }
    return 0;
}

}  // namespace

// AnvilMenu.createResult, of what its item is made of: a quarter of what it can take for each piece, a level a piece.
TEST(AnvilMenu, MendsWithWhatTheItemIsMadeOf) {
    namespace comp = item::component;
    item::load_defaults();
    Anvil a;
    a.put(0, worn(it::kIronPickaxe, 126));  // (of 250)
    EXPECT_TRUE(a.m.at(2).empty());         // alone, and under no other name: nothing to do
    EXPECT_EQ(a.m.anvil_cost(), 0);
    a.put(1, ItemStack(it::kIronIngot, 9));
    EXPECT_EQ(a.m.anvil_cost(), 3);  // 62, 62 and the last 2
    EXPECT_EQ(number(a.m.at(2), comp::kDamage), 0u);
    EXPECT_EQ(number(a.m.at(2), comp::kRepairCost), 1u);  // calculateIncreasedRepairCost(0)
    ASSERT_TRUE(a.take());
    EXPECT_EQ(a.paid(), 3);
    EXPECT_TRUE(a.m.at(0).empty());
    EXPECT_EQ(is(a.m.at(1)), is(it::kIronIngot, 6));  // the three that were used are gone
    EXPECT_EQ(a.m.anvil_cost(), 0);
    // What has been worked on costs more the next time: its repair cost is a tax.
    a.m.carried = {};
    a.put(1, {});  // (takes the ingots)
    a.m.carried = {};
    a.put(0, with(worn(it::kIronPickaxe, 30), comp::kRepairCost, {3}));
    a.put(1, ItemStack(it::kIronIngot, 1));
    EXPECT_EQ(a.m.anvil_cost(), 4);  // one piece, and three
    EXPECT_EQ(number(a.m.at(2), comp::kRepairCost), 7u);
    // Stone mends no pickaxe of iron, and is no pickaxe.
    a.m.carried = {};
    a.put(1, {});
    a.m.carried = {};
    a.put(1, ItemStack(it::kStone, 1));
    EXPECT_TRUE(a.m.at(2).empty());
    EXPECT_EQ(a.m.anvil_cost(), 0);
}

// ...of two of a kind: what both have left and twelve in a hundred, and the enchantments of the second - one of the
// same level makes the next, up to the most there is; one that does not go with the first's costs a level and stays out.
TEST(AnvilMenu, CombinesTwoOfAKindAndBooks) {
    namespace comp = item::component;
    namespace en = proto::gen::reg::enchantment;
    item::load_defaults();
    Anvil a;
    a.put(0, enchanted(worn(it::kDiamondSword, 100), en::kSharpness, 2));
    a.put(1, enchanted(ItemStack(it::kDiamondSword, 1), en::kSharpness, 2));
    EXPECT_EQ(level_of(a.m.at(2), en::kSharpness), 3u);
    EXPECT_EQ(number(a.m.at(2), comp::kDamage), 0u);
    EXPECT_EQ(a.m.anvil_cost(), 2 + 3);  // mended by another, and three levels of an enchantment that costs one each
    ASSERT_TRUE(a.take());
    EXPECT_EQ(a.paid(), 5);
    EXPECT_TRUE(a.m.at(0).empty() && a.m.at(1).empty());  // both are used up
    // A book costs half (and one at the least); smite does not go with sharpness.
    ItemStack sword = a.m.carried.take();
    a.put(0, sword);
    a.put(1, enchanted(ItemStack(it::kEnchantedBook, 1), en::kSmite, 1, comp::kStoredEnchantments));
    EXPECT_TRUE(a.m.at(2).empty());
    EXPECT_EQ(a.m.anvil_cost(), 0);
    a.m.carried = {};
    a.put(1, {});
    a.m.carried = {};
    a.put(1, enchanted(ItemStack(it::kEnchantedBook, 1), en::kUnbreaking, 3, comp::kStoredEnchantments));
    EXPECT_EQ(level_of(a.m.at(2), en::kUnbreaking), 3u);
    EXPECT_EQ(level_of(a.m.at(2), en::kSharpness), 3u);
    EXPECT_EQ(a.m.anvil_cost(), 1 + 3);  // the sword's repair cost, and three levels at half of two
    EXPECT_EQ(number(a.m.at(2), comp::kRepairCost), 3u);
    // An enchantment that is not for a sword: nothing - but a creative player's anvil takes it.
    a.m.carried = {};
    a.put(1, {});
    a.m.carried = {};
    a.put(1, enchanted(ItemStack(it::kEnchantedBook, 1), en::kEfficiency, 1, comp::kStoredEnchantments));
    EXPECT_TRUE(a.m.at(2).empty());
    a.creative = true;
    a.m.carried = {};
    a.put(1, {});
    a.m.carried = {};
    a.put(1, enchanted(ItemStack(it::kEnchantedBook, 1), en::kEfficiency, 1, comp::kStoredEnchantments));
    EXPECT_EQ(level_of(a.m.at(2), en::kEfficiency), 1u);
}

// AnvilMenu.setItemName: a name alone costs a level, whatever the stack cost before, and uses nothing else up.
TEST(AnvilMenu, NamesAndWhatItCosts) {
    namespace comp = item::component;
    item::load_defaults();
    Anvil a;
    a.put(0, with(ItemStack(it::kStone, 5), comp::kRepairCost, {60}));
    EXPECT_TRUE(a.m.at(2).empty());
    EXPECT_TRUE(a.m.rename("Rock", a.cx()));
    EXPECT_FALSE(a.m.rename("Rock", a.cx()));                                                  // the name it has
    EXPECT_FALSE(a.m.rename("0123456789012345678901234567890123456789012345678901", a.cx()));  // fifty-one characters
    EXPECT_TRUE(
        a.m.rename("Ro\x01"
                   "c\xC2\xA7k!",
                   a.cx()));          // StringUtil.filterText: no control characters, no section sign
    EXPECT_EQ(a.m.anvil_cost(), 39);  // sixty-one, held under forty
    EXPECT_EQ(is(a.m.at(2)), is(it::kStone, 5));
    EXPECT_EQ(number(a.m.at(2), comp::kRepairCost), 60u);  // a name alone does not raise it
    const item::Patches::Found name = item::effective(a.m.at(2), comp::kCustomName);
    ASSERT_EQ(name.state, item::Patches::State::kSet);
    const u8 literal[] = {8, 0, 5, 'R', 'o', 'c', 'k', '!'};  // a string tag: Component.literal
    EXPECT_TRUE(std::equal(name.value.begin(), name.value.end(), std::begin(literal), std::end(literal)));
    // Who has not the levels does not get it; the stack beside it stays when only a name was given.
    a.level = 38;
    EXPECT_FALSE(a.take());
    a.level = 39;
    a.m.anvil_cost();
    a.put(1, {});
    a.m.carried = {};
    ASSERT_TRUE(a.take());
    EXPECT_EQ(a.paid(), 39);
    EXPECT_EQ(is(a.m.carried), is(it::kStone, 5));
    // Its own name again - or a blank one - takes the name away, for a level.
    ItemStack named = a.m.carried.take();
    a.put(0, named);
    EXPECT_TRUE(a.m.at(2).empty());  // (the field still says "Rock!": the name it has)
    EXPECT_TRUE(a.m.rename("  ", a.cx()));
    EXPECT_EQ(a.m.anvil_cost(), 39);
    EXPECT_EQ(item::effective(a.m.at(2), comp::kCustomName).state, item::Patches::State::kInherit);
    EXPECT_TRUE(a.m.rename("Stone", a.cx()));  // what it is called anyway: no name, the same
    EXPECT_EQ(item::effective(a.m.at(2), comp::kCustomName).state, item::Patches::State::kSet);
}

// ItemCombinerMenu.quickMoveStack and removed: onto the anvil from the inventory, off it into the inventory; what
// lies on it comes back when the menu closes, and the result is nobody's.
TEST(AnvilMenu, ShiftClicksAndClosing) {
    item::load_defaults();
    Anvil a;
    a.m.inv.items[9] = worn(it::kIronPickaxe, 100);   // slot 3
    a.m.inv.items[0] = ItemStack(it::kIronIngot, 3);  // slot 30
    EXPECT_TRUE(a.m.click(3, 0, C::kQuickMove, a.cx()));
    EXPECT_TRUE(a.m.click(30, 0, C::kQuickMove, a.cx()));
    EXPECT_EQ(is(a.m.at(0)), is(it::kIronPickaxe, 1));
    EXPECT_EQ(is(a.m.at(1)), is(it::kIronIngot, 3));
    EXPECT_EQ(a.m.anvil_cost(), 2);
    EXPECT_EQ(a.m.slot_count(), 39);
    EXPECT_TRUE(a.m.click(2, 0, C::kQuickMove, a.cx()));  // into the last slot of the hotbar
    EXPECT_EQ(a.paid(), 2);
    EXPECT_EQ(is(a.m.inv.items[8]), is(it::kIronPickaxe, 1));
    EXPECT_TRUE(a.m.at(0).empty());
    EXPECT_EQ(is(a.m.at(1)), is(it::kIronIngot, 1));
    a.m.close(a.cx());
    EXPECT_EQ(a.m.kind(), Menu::Kind::kInventory);
    EXPECT_EQ(is(a.m.inv.items[0]), is(it::kIronIngot, 1));
}

// ---------------------------------------------------------------------------- the menus without a block entity
//
// StonecutterMenu, LoomMenu, GrindstoneMenu, SmithingMenu, worked out by hand from the jar (26.3). The recipes,
// the patterns of #no_item_required and the costs of enchantments are the jar's (mcgen).

namespace {

// A stack with these components, each value written out as its STREAM_CODEC writes it.
ItemStack with(u32 item_id, std::initializer_list<std::pair<u32, std::vector<u8>>> components, u32 count = 1) {
    item::PatchBuilder patch;
    for (const auto& [type, value] : components) patch.set(type, value);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(item_id, count, id);
}
// The bytes of a component the stack's patch sets; none for one it does not.
std::vector<u8> value_of(const ItemStack& s, u32 type) {
    if (!s.has_patch()) return {};
    const auto f = item::patches().find(s.patch(), type);
    return f.state == item::Patches::State::kSet ? std::vector<u8>(f.value.begin(), f.value.end()) : std::vector<u8>{};
}
using Bytes = std::vector<u8>;
namespace comp = item::component;
namespace ench = proto::reg::enchantment;
constexpr u8 kRed = 14;  // DyeColor.RED

}  // namespace

// ServerboundPlaceRecipePacket (26.3): ByteBufCodecs.CONTAINER_ID (a VarInt), RecipeDisplayId (a VarInt), BOOL.
TEST(Stations, PlaceRecipePacketLayout) {
    const u8 bytes[] = {0x02, 0xAC, 0x02, 0x01};
    Reader r(bytes);
    const auto p = sb::PlaceRecipe::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(p.container_id, 2u);
    EXPECT_EQ(p.recipe, 300u);
    EXPECT_TRUE(p.use_max_items);
    const u8 cut[] = {0x02, 0xAC, 0x02};
    Reader r2(cut);
    sb::PlaceRecipe::decode(r2);
    EXPECT_FALSE(r2.ok);
}

// ServerboundContainerButtonClickPacket (26.3): ByteBufCodecs.CONTAINER_ID (a VarInt), VAR_INT.
TEST(Stations, ButtonPacketLayout) {
    const u8 bytes[] = {0x05, 0x83, 0x01};
    Reader r(bytes);
    const auto p = sb::ContainerButtonClick::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(p.container_id, 5u);
    EXPECT_EQ(p.button, 131);
    const u8 negative[] = {0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F};  // -1: a button no menu has
    Reader r2(negative);
    EXPECT_EQ(sb::ContainerButtonClick::decode(r2).button, -1);
    EXPECT_TRUE(r2.done());
    const u8 cut[] = {0x05};
    Reader r3(cut);
    sb::ContainerButtonClick::decode(r3);
    EXPECT_FALSE(r3.ok);
}

TEST(Stations, Stonecutter) {
    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kStone, 3);
    f.m.open(Menu::Kind::kStonecutter, 4);
    EXPECT_EQ(f.m.slot_count(), 38);
    // The recipes of stone, in the jar's order: among them the bricks, one for one, and the slab, two for one.
    const ItemStack stone(it::kStone, 1);
    const u32 n = item::stonecut_count(stone);
    ASSERT_GT(n, 3u);
    i32 bricks = -1, slab = -1;
    for (u32 i = 0; i < n; ++i) {
        const Is made = is(item::stonecut(stone, i));
        if (made == is(it::kStoneBricks, 1)) bricks = static_cast<i32>(i);
        if (made == is(it::kStoneSlab, 2)) slab = static_cast<i32>(i);
    }
    ASSERT_GE(bricks, 0);
    ASSERT_GE(slab, 0);
    EXPECT_TRUE(item::stonecut(stone, n).empty());
    EXPECT_FALSE(item::stonecut_accepts(ItemStack(it::kDirt, 1)));

    EXPECT_TRUE(f.shift(29));  // the hotbar's first slot: what a stonecutter cuts goes to its input
    EXPECT_EQ(f.at(0), is(it::kStone, 3));
    EXPECT_EQ(f.at(1), kNothing);
    EXPECT_FALSE(f.m.button(-1, f.cx()));  // what is chosen already: nothing
    EXPECT_TRUE(f.m.button(slab, f.cx()));
    EXPECT_EQ(f.at(1), is(it::kStoneSlab, 2));
    EXPECT_FALSE(f.m.button(slab, f.cx()));  // the one that is chosen
    EXPECT_TRUE(f.m.button(bricks, f.cx()));
    EXPECT_EQ(f.at(1), is(it::kStoneBricks, 1));
    // One is taken: a stone less, the result again, a sound to make.
    EXPECT_TRUE(f.left(1));
    EXPECT_EQ(is(f.m.carried), is(it::kStoneBricks, 1));
    EXPECT_EQ(f.at(0), is(it::kStone, 2));
    EXPECT_EQ(f.at(1), is(it::kStoneBricks, 1));
    ASSERT_EQ(f.fx.size(), 4u);
    EXPECT_EQ(f.fx[0].kind, Effect::kCrafted);
    EXPECT_EQ(f.fx[1].kind, Effect::kRecipeUsed);  // ...and what it was made of
    EXPECT_EQ(f.fx[2].kind, Effect::kRecipeItem);
    EXPECT_EQ(f.fx[3].kind, Effect::kTakeSound);
    f.fx.clear();
    // The result takes nothing, and a double click does not gather it.
    EXPECT_TRUE(f.left(1));
    EXPECT_EQ(is(f.m.carried), is(it::kStoneBricks, 2));  // (a slot that only gives tops the cursor up)
    EXPECT_EQ(f.at(0), is(it::kStone, 1));
    EXPECT_TRUE(f.left(2));
    // A shift-click cuts what is left; nothing left, nothing chosen.
    EXPECT_TRUE(f.shift(1));
    EXPECT_EQ(f.at(0), kNothing);
    EXPECT_EQ(f.at(1), kNothing);
    u32 made = 0;
    for (u32 i = 0; i < inv::kItems; ++i) made += f.m.inv.items[i].item() == it::kStoneBricks ? f.m.inv.items[i].count() : 0;
    EXPECT_EQ(made, 3u);
    // What is in it when it closes goes back - whatever it is: its input is a slot like any.
    f.m.carried = ItemStack(it::kDirt, 5);
    EXPECT_TRUE(f.left(0));
    EXPECT_EQ(f.at(0), is(it::kDirt, 5));
    f.fx.clear();
    f.m.close(f.cx());
    u32 dirt = 0;
    for (u32 i = 0; i < inv::kItems; ++i) dirt += f.m.inv.items[i].item() == it::kDirt ? f.m.inv.items[i].count() : 0;
    EXPECT_EQ(dirt, 5u);
}

TEST(Stations, LoomAddsALayer) {
    u16 patterns[item::kMaxLoomPatterns];
    ASSERT_EQ(item::loom_patterns({}, patterns), 32u);  // #no_item_required
    u16 flower[item::kMaxLoomPatterns];
    ASSERT_EQ(item::loom_patterns(ItemStack(it::kFlowerBannerPattern, 1), flower), 1u);
    EXPECT_EQ(flower[0], proto::reg::banner_pattern::kFlower);
    EXPECT_EQ(item::loom_patterns(ItemStack(it::kStone, 1), flower), 0u);
    EXPECT_TRUE(item::is_banner(ItemStack(it::kRedBanner, 1)));
    EXPECT_FALSE(item::is_banner(ItemStack(it::kRedDye, 1)));
    EXPECT_TRUE(item::is_loom_dye(ItemStack(it::kRedDye, 1)));
    EXPECT_TRUE(item::is_loom_pattern(ItemStack(it::kFlowerBannerPattern, 1)));
    EXPECT_FALSE(item::is_loom_pattern(ItemStack(it::kPaper, 1)));

    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kWhiteBanner, 2);
    f.m.inv.items[1] = ItemStack(it::kRedDye, 2);
    f.m.open(Menu::Kind::kLoom, 5);
    EXPECT_EQ(f.m.slot_count(), 40);
    EXPECT_TRUE(f.shift(31));
    EXPECT_TRUE(f.shift(32));
    EXPECT_EQ(f.at(0), is(it::kWhiteBanner, 2));
    EXPECT_EQ(f.at(1), is(it::kRedDye, 2));
    EXPECT_EQ(f.at(3), kNothing);  // nothing is chosen
    EXPECT_FALSE(f.m.button(32, f.cx()));
    EXPECT_TRUE(f.m.button(4, f.cx()));
    // BannerPatternLayers: one layer - the pattern as a holder (its id + 1), the colour.
    const Bytes one{1, static_cast<u8>(patterns[4] + 1), kRed};
    EXPECT_EQ(f.at(3), is(it::kWhiteBanner, 1));
    EXPECT_EQ(value_of(f.m.at(3), comp::kBannerPatterns), one);
    EXPECT_EQ(item::banner_layers(f.m.at(3)), 1u);
    EXPECT_TRUE(f.left(3));
    EXPECT_EQ(f.at(0), is(it::kWhiteBanner, 1));
    EXPECT_EQ(f.at(1), is(it::kRedDye, 1));
    EXPECT_EQ(f.at(3), is(it::kWhiteBanner, 1));  // the same of what is left
    // A second layer goes on top of the first.
    const ItemStack two = item::loom_result(f.m.carried, ItemStack(it::kRedDye, 1), patterns[0]);
    EXPECT_EQ(value_of(two, comp::kBannerPatterns),
              (Bytes{2, static_cast<u8>(patterns[4] + 1), kRed, static_cast<u8>(patterns[0] + 1), kRed}));
    EXPECT_TRUE(item::loom_result(f.m.carried, ItemStack(it::kStone, 1), patterns[0]).empty());  // no colour
}

TEST(Stations, GrindstoneKeepsCursesAndRepairs) {
    // Efficiency III and the curse of vanishing on a pickaxe that has taken 100 of its 250.
    const ItemStack first = with(
        it::kIronPickaxe, {{comp::kEnchantments, {2, ench::kEfficiency, 3, ench::kVanishingCurse, 1}}, {comp::kDamage, {100}}});
    const ItemStack second = with(it::kIronPickaxe, {{comp::kDamage, {0xC8, 0x01}}});  // 200
    EXPECT_TRUE(item::grindable(first));
    EXPECT_TRUE(item::grindable(ItemStack(it::kIronPickaxe, 1)));  // what wears
    EXPECT_FALSE(item::grindable(ItemStack(it::kStone, 1)));
    // Alone: the curse stays, and the cost of working on it again is one curse's.
    const ItemStack ground = item::grind(first, {});
    EXPECT_EQ(is(ground), is(it::kIronPickaxe, 1));
    EXPECT_EQ(value_of(ground, comp::kEnchantments), (Bytes{1, ench::kVanishingCurse, 1}));
    EXPECT_EQ(value_of(ground, comp::kDamage), (Bytes{100}));
    EXPECT_EQ(value_of(ground, comp::kRepairCost), (Bytes{1}));
    EXPECT_TRUE(item::grind({}, second).empty());  // nothing to grind off
    // Two: 150 and 50 left, and a twentieth of 250 - 38 short of whole.
    const ItemStack repaired = item::grind(first, second);
    EXPECT_EQ(value_of(repaired, comp::kDamage), (Bytes{38}));
    EXPECT_EQ(value_of(repaired, comp::kEnchantments), (Bytes{1, ench::kVanishingCurse, 1}));
    const ItemStack whole = item::grind(ItemStack(it::kIronPickaxe, 1), ItemStack(it::kIronPickaxe, 1));
    EXPECT_EQ(is(whole), is(it::kIronPickaxe, 1));
    EXPECT_FALSE(whole.has_patch());                                           // nothing its item does not say
    EXPECT_TRUE(item::grind(first, ItemStack(it::kStonePickaxe, 1)).empty());  // two of two items
    EXPECT_TRUE(item::grind(ItemStack(it::kStone, 2), {}).empty());
    // A book that stores nothing more is a book.
    const ItemStack book = with(it::kEnchantedBook, {{comp::kStoredEnchantments, {1, ench::kEfficiency, 2}}});
    const ItemStack plain = item::grind({}, book);
    EXPECT_EQ(is(plain), is(it::kBook, 1));
    EXPECT_FALSE(plain.has_patch());
    // Enchantment.getMinCost: efficiency is 1 and 10 a level above the first; a curse counts for nothing.
    EXPECT_EQ(item::grind_experience(first), 21);
    EXPECT_EQ(item::grind_experience(book), 11);
    EXPECT_EQ(item::grind_experience(second), 0);

    Fixture f;
    f.m.inv.items[0] = first;
    f.m.inv.items[1] = second;
    f.m.open(Menu::Kind::kGrindstone, 6);
    EXPECT_EQ(f.m.slot_count(), 39);
    EXPECT_TRUE(f.shift(30));
    EXPECT_TRUE(f.shift(31));
    EXPECT_EQ(value_of(f.m.at(2), comp::kDamage), (Bytes{38}));
    EXPECT_TRUE(f.left(2));
    EXPECT_EQ(f.at(0), kNothing);
    EXPECT_EQ(f.at(1), kNothing);
    EXPECT_EQ(f.at(2), kNothing);
    ASSERT_EQ(f.fx.size(), 1u);
    EXPECT_EQ(f.fx[0].kind, Effect::kGrindstoneTaken);
    EXPECT_EQ(f.fx[0].value, 21);
}

// A sign has one editor at most (SignBlockEntity.playerWhoMayEdit) and is one of those a tick looks at while it has one:
// once, though its editor is opened again and again.
TEST(Signs, WhoMayWriteOnThemIsKeptOnceForEach) {
    std::vector<server::Sign> signs(5);
    server::SignEditors editors;
    const auto holds = [&] {  // every sign with an editor is among them, at the place it says, and no other is
        usize with = 0;
        for (const server::Sign& s : signs) with += s.editor != 0;
        EXPECT_EQ(editors.open.size(), with);
        for (u32 i = 0; i < editors.open.size(); ++i) {
            EXPECT_NE(signs[editors.open[i]].editor, 0u);
            EXPECT_EQ(signs[editors.open[i]].editor_at, i);
        }
    };
    for (u32 i = 0; i < 1000; ++i) {  // clicked, written on, clicked
        editors.let(signs, 2, 77);
        editors.let(signs, 2, 77);
        editors.end(signs, 2);
    }
    holds();
    EXPECT_TRUE(editors.open.empty());
    for (const u32 sign : {3u, 0u, 4u, 1u}) editors.let(signs, sign, 100 + sign);
    editors.let(signs, 0, 55);  // (its editor went, and another came)
    EXPECT_EQ(signs[0].editor, 55u);
    holds();
    editors.end(signs, 0);
    holds();
    editors.end(signs, 0);  // (it has none)
    editors.end(signs, 2);
    holds();
    editors.end(signs, editors.open.back());
    holds();
    editors.end(signs, editors.open.front());
    holds();
    ASSERT_EQ(editors.open.size(), 1u);
    // One that is broken while somebody writes on it: what is made in its place next has no editor.
    const u32 broken = editors.open[0];
    editors.end(signs, broken);
    signs[broken] = {};
    holds();
    EXPECT_TRUE(editors.open.empty());
}

TEST(Stations, SmithingTransformsAndTrims) {
    namespace reg = proto::reg;
    const ItemStack upgrade(it::kNetheriteUpgradeSmithingTemplate, 1), coast(it::kCoastArmorTrimSmithingTemplate, 1);
    const ItemStack ingot(it::kNetheriteIngot, 1);
    const ItemStack axe = with(it::kDiamondAxe, {{comp::kDamage, {7}}});
    EXPECT_TRUE(item::smithing_slot_takes(0, upgrade));
    EXPECT_FALSE(item::smithing_slot_takes(1, upgrade));
    EXPECT_TRUE(item::smithing_slot_takes(1, axe));
    EXPECT_TRUE(item::smithing_slot_takes(2, ingot));
    EXPECT_FALSE(item::smithing_slot_takes(2, ItemStack(it::kStone, 1)));
    // A transform keeps what the base was.
    const ItemStack made = item::smith(upgrade, axe, ingot);
    EXPECT_EQ(is(made), is(it::kNetheriteAxe, 1));
    EXPECT_EQ(value_of(made, comp::kDamage), (Bytes{7}));
    EXPECT_TRUE(item::smith(upgrade, ItemStack(it::kIronChestplate, 1), ingot).empty());
    EXPECT_TRUE(item::smith({}, axe, ingot).empty());
    // A trim: the material the addition provides, the template's pattern - both as holders (id + 1).
    const ItemStack trimmed = item::smith(coast, ItemStack(it::kIronChestplate, 1), ingot);
    EXPECT_EQ(is(trimmed), is(it::kIronChestplate, 1));
    EXPECT_EQ(value_of(trimmed, comp::kTrim), (Bytes{reg::trim_material::kNetherite + 1, reg::trim_pattern::kCoast + 1}));
    EXPECT_TRUE(item::smith(coast, trimmed, ingot).empty());  // the trim it has
    EXPECT_EQ(value_of(item::smith(coast, trimmed, ItemStack(it::kGoldIngot, 1)), comp::kTrim),
              (Bytes{reg::trim_material::kGold + 1, reg::trim_pattern::kCoast + 1}));

    Fixture f;
    f.m.inv.items[0] = ItemStack(it::kNetheriteUpgradeSmithingTemplate, 2);
    f.m.inv.items[1] = axe;
    f.m.inv.items[2] = ItemStack(it::kNetheriteIngot, 2);
    f.m.inv.items[3] = ItemStack(it::kIronChestplate, 1);
    f.m.open(Menu::Kind::kSmithing, 7);
    EXPECT_EQ(f.m.slot_count(), 40);
    for (i32 slot = 31; slot < 34; ++slot) EXPECT_TRUE(f.shift(slot));
    EXPECT_EQ(f.at(3), is(it::kNetheriteAxe, 1));
    packets(f.scratch);
    f.m.send_all(f.scratch, kNoCompression, f.c);
    auto sent = packets(f.scratch);
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[1].id, cb::ContainerSetData::kId);
    EXPECT_EQ(sent[1].body, (Bytes{7, 0, 0, 0, 0}));  // hasRecipeError: no
    EXPECT_TRUE(f.left(3));
    EXPECT_EQ(is(f.m.carried), is(it::kNetheriteAxe, 1));
    EXPECT_EQ(f.at(0), is(it::kNetheriteUpgradeSmithingTemplate, 1));
    EXPECT_EQ(f.at(1), kNothing);
    EXPECT_EQ(f.at(2), is(it::kNetheriteIngot, 1));
    ASSERT_EQ(f.fx.size(), 6u);
    EXPECT_EQ(f.fx[0].kind, Effect::kCrafted);
    EXPECT_EQ(f.fx[1].kind, Effect::kRecipeUsed);  // ...of three stacks, behind it
    EXPECT_EQ(f.fx[1].slot, 3);
    EXPECT_EQ(f.fx[5].kind, Effect::kLevelEvent);
    EXPECT_EQ(f.fx[5].value, 1044);
    // Three stacks that make nothing: the client is told.
    packets(f.scratch);
    EXPECT_TRUE(f.left(4));
    EXPECT_TRUE(f.shift(34));
    f.m.send_changes(f.scratch, kNoCompression, f.c);
    sent = packets(f.scratch);
    ASSERT_FALSE(sent.empty());
    EXPECT_EQ(sent.back().id, cb::ContainerSetData::kId);
    EXPECT_EQ(sent.back().body, (Bytes{7, 0, 0, 0, 1}));
    EXPECT_EQ(f.at(1), is(it::kIronChestplate, 1));
    EXPECT_EQ(f.at(3), kNothing);
}

namespace {

// What a cartography table asks of the game, answered by a table of nothing: every map is there, a size above the
// smallest, not locked.
struct FakeMaps {
    u32 crafted = 0;
};
bool fake_map_facts(void*, const ItemStack&, u8& scale, bool& locked) {
    scale = 1;
    locked = false;
    return true;
}
void fake_crafted(void* game, ItemStack&) { ++static_cast<FakeMaps*>(game)->crafted; }

}  // namespace

TEST(Stations, CartographyTableMarksWhatItsResultIsToBecome) {
    Fixture f;
    FakeMaps maps;
    const server::MenuWorld world{{&maps, &fake_map_facts}, &fake_crafted};
    const Menu::Ctx cx{false, f.fx, f.c, 0, &world};
    f.m.inv.items[0] = with(it::kFilledMap, {{comp::kMapId, {3}}});
    f.m.inv.items[1] = ItemStack(it::kPaper, 2);
    f.m.inv.items[2] = ItemStack(it::kGlassPane, 1);
    f.m.inv.items[3] = ItemStack(it::kMap, 1);
    f.m.inv.items[4] = ItemStack(it::kFilledMap, 1);  // a map that names none
    f.m.open(Menu::Kind::kCartography, 8);
    EXPECT_EQ(f.m.slot_count(), 39);
    EXPECT_TRUE(f.m.click(34, 0, C::kQuickMove, cx));  // nothing a slot takes: to the other half of the inventory
    EXPECT_EQ(f.at(0), kNothing);
    EXPECT_TRUE(f.m.click(30, 0, C::kQuickMove, cx));
    EXPECT_TRUE(f.m.click(31, 0, C::kQuickMove, cx));
    EXPECT_EQ(f.at(0), is(it::kFilledMap, 1));
    EXPECT_EQ(f.at(1), is(it::kPaper, 2));
    // Paper: one of the map, marked to be made larger (MapPostProcessing.SCALE).
    EXPECT_EQ(f.at(2), is(it::kFilledMap, 1));
    EXPECT_EQ(value_of(f.m.at(2), comp::kMapPostProcessing), (Bytes{1}));
    EXPECT_EQ(value_of(f.m.at(2), comp::kMapId), (Bytes{3}));
    // A pane of glass: marked to be locked. An empty map: two of the map as it is.
    f.m.carried = ItemStack(it::kGlassPane, 1);
    EXPECT_TRUE(f.m.click(1, 0, C::kPickup, cx));  // trade places
    EXPECT_EQ(is(f.m.carried), is(it::kPaper, 2));
    EXPECT_EQ(value_of(f.m.at(2), comp::kMapPostProcessing), (Bytes{0}));
    f.m.carried = ItemStack(it::kMap, 1);
    EXPECT_TRUE(f.m.click(1, 0, C::kPickup, cx));
    EXPECT_EQ(f.at(2), is(it::kFilledMap, 2));
    EXPECT_EQ(value_of(f.m.at(2), comp::kMapPostProcessing), Bytes{});
    // Taken: one of each input, and the game is asked to make of the stack what it was marked to be.
    f.m.carried = {};
    f.fx.clear();
    EXPECT_EQ(maps.crafted, 0u);
    EXPECT_TRUE(f.m.click(2, 0, C::kPickup, cx));
    EXPECT_EQ(maps.crafted, 1u);
    EXPECT_EQ(is(f.m.carried), is(it::kFilledMap, 2));
    EXPECT_EQ(f.at(0), kNothing);
    EXPECT_EQ(f.at(1), kNothing);
    EXPECT_EQ(f.at(2), kNothing);
    ASSERT_EQ(f.fx.size(), 1u);
    EXPECT_EQ(f.fx[0].kind, Effect::kTakeSound);
}

// ---------------------------------------------------------------------------- the recipes that work out what they make
//
// DyeRecipe, ImbueRecipe, BannerDuplicateRecipe, BookCloningRecipe, the three of fireworks, MapExtendingRecipe,
// RepairItemRecipe, ShieldDecorationRecipe, DecoratedPotRecipe (26.4), worked out by hand. The colours are
// CommonColors.TEXTURE_TINT_COLORS and FireworkExplosion.DEFAULT_COLOR_TINTS; values are written out as their STREAM_CODECs write
// them.

namespace {

// A 3 x 3 grid of these stacks by cell (row by row); empty where none is given.
struct Cells {
    ItemStack cell[9];
    Cells(std::initializer_list<std::pair<u32, ItemStack>> at = {}) {
        for (const auto& [k, s] : at) cell[k] = s;
    }
};
ItemStack made(const Cells& g, const item::CraftWorld* world = nullptr) { return item::craft(g.cell, 3, 3, world); }

ItemStack without(const ItemStack& s, u32 type) {
    item::PatchBuilder patch(s.patch());
    patch.remove(type);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(s.item(), s.count(), id);
}

Bytes varint_bytes(u32 v) {
    Bytes out;
    for (; v >= 0x80; v >>= 7) out.push_back(static_cast<u8>(v | 0x80));
    out.push_back(static_cast<u8>(v));
    return out;
}

// A level with one map in it, of this scale - or none at all.
struct OneMap {
    u8 scale = 1;
    bool known = true;
};
bool one_map_facts(void* game, const ItemStack&, u8& scale, bool& locked) {
    const OneMap& m = *static_cast<OneMap*>(game);
    scale = m.scale;
    locked = false;
    return m.known;
}

}  // namespace

TEST(SpecialRecipes, DyedArmour) {
    item::load_defaults();
    const ItemStack helmet(it::kLeatherHelmet, 1), red(it::kRedDye, 1), yellow(it::kYellowDye, 1);
    // One red dye (0xB02E26): its colour as it is - its brightest channel is the mean of the brightest.
    const ItemStack dyed = made({{0, helmet}, {4, red}});
    EXPECT_EQ(is(dyed), is(it::kLeatherHelmet, 1));
    EXPECT_EQ(value_of(dyed, comp::kDyedColor), (Bytes{0x00, 0xB0, 0x2E, 0x26}));
    // Red and yellow (0xFED83D): (176 + 254) / 2, (46 + 216) / 2, (38 + 61) / 2 in integers - in any order.
    EXPECT_EQ(value_of(made({{0, helmet}, {1, red}, {2, yellow}}), comp::kDyedColor), (Bytes{0x00, 0xD7, 0x83, 0x31}));
    EXPECT_EQ(value_of(made({{0, yellow}, {1, helmet}, {8, red}}), comp::kDyedColor), (Bytes{0x00, 0xD7, 0x83, 0x31}));
    // The colour a helmet has is one more to mix.
    EXPECT_EQ(value_of(made({{0, dyed}, {1, yellow}}), comp::kDyedColor), (Bytes{0x00, 0xD7, 0x83, 0x31}));
    // White (0xF9FFFE) and black (0x1D1D21): means 139, 142, 143 - scaled in float by 144 / 143 and cut: 139, 142, 144.
    EXPECT_EQ(value_of(made({{0, helmet}, {1, ItemStack(it::kWhiteDye, 1)}, {2, ItemStack(it::kBlackDye, 1)}}), comp::kDyedColor),
              (Bytes{0x00, 0x8B, 0x8E, 0x90}));
    // A wolf's armour has a recipe of its own; what else a target has comes along.
    EXPECT_EQ(is(made({{0, ItemStack(it::kWolfArmor, 1)}, {1, red}})), is(it::kWolfArmor, 1));
    EXPECT_EQ(value_of(made({{0, with(it::kLeatherBoots, {{comp::kDamage, {5}}})}, {1, red}}), comp::kDamage), (Bytes{5}));
    // Two targets, no dye, a stranger, a dye that has no DYE: nothing.
    EXPECT_EQ(is(made({{0, helmet}, {1, helmet}, {2, red}})), kNothing);
    EXPECT_EQ(is(made({{0, helmet}})), kNothing);
    EXPECT_EQ(is(made({{0, helmet}, {1, red}, {2, ItemStack(it::kStick, 1)}})), kNothing);
    EXPECT_EQ(is(made({{0, helmet}, {1, without(red, comp::kDye)}})), kNothing);
}

TEST(SpecialRecipes, BannerCopies) {
    item::load_defaults();
    // BannerPatternLayers: how many, then each layer's pattern (a holder: id + 1) and colour.
    const ItemStack patterned = with(it::kWhiteBanner, {{comp::kBannerPatterns, {1, 1, 14}}});
    const ItemStack plain(it::kWhiteBanner, 1);
    const ItemStack copy = made({{0, patterned}, {5, plain}});
    EXPECT_EQ(is(copy), is(it::kWhiteBanner, 1));
    EXPECT_TRUE(item::same_item_same_components(copy, patterned));
    EXPECT_EQ(is(made({{0, plain}, {5, patterned}})), is(it::kWhiteBanner, 1));
    EXPECT_EQ(is(made({{0, patterned}, {1, patterned}})), kNothing);
    EXPECT_EQ(is(made({{0, plain}, {1, plain}})), kNothing);
    EXPECT_EQ(is(made({{0, patterned}, {1, ItemStack(it::kBlackBanner, 1)}})), kNothing);  // two colours
    EXPECT_EQ(is(made({{0, patterned}, {1, plain}, {2, plain}})), kNothing);
    // Six layers are copied, seven are not.
    const ItemStack six = with(it::kWhiteBanner, {{comp::kBannerPatterns, {6, 1, 14, 1, 14, 1, 14, 1, 14, 1, 14, 1, 14}}});
    const ItemStack seven =
        with(it::kWhiteBanner, {{comp::kBannerPatterns, {7, 1, 14, 1, 14, 1, 14, 1, 14, 1, 14, 1, 14, 1, 14}}});
    EXPECT_EQ(is(made({{0, six}, {1, plain}})), is(it::kWhiteBanner, 1));
    EXPECT_EQ(is(made({{0, seven}, {1, plain}})), kNothing);
}

TEST(SpecialRecipes, TippedArrows) {
    item::load_defaults();
    // PotionContents: a potion (there, and its id), no colour, no effects of its own, no name.
    const ItemStack potion = with(it::kLingeringPotion, {{comp::kPotionContents, {1, 9, 0, 0, 0}}});
    Cells g;
    for (u32 k = 0; k < 9; ++k) g.cell[k] = k == 4 ? potion : ItemStack(it::kArrow, 1);
    const ItemStack tipped = made(g);
    EXPECT_EQ(is(tipped), is(it::kTippedArrow, 8));
    EXPECT_EQ(value_of(tipped, comp::kPotionContents), (Bytes{1, 9, 0, 0, 0}));
    std::swap(g.cell[0], g.cell[4]);  // the potion in a corner
    EXPECT_EQ(is(made(g)), kNothing);
    std::swap(g.cell[0], g.cell[4]);
    g.cell[8] = {};  // seven arrows
    EXPECT_EQ(is(made(g)), kNothing);
    g.cell[8] = ItemStack(it::kArrow, 1);
    g.cell[4] = with(it::kSplashPotion, {{comp::kPotionContents, {1, 9, 0, 0, 0}}});
    EXPECT_EQ(is(made(g)), kNothing);
}

TEST(SpecialRecipes, ShieldsAndPots) {
    item::load_defaults();
    const ItemStack shield(it::kShield, 1);
    const ItemStack banner = with(it::kBlackBanner, {{comp::kBannerPatterns, {1, 1, 0}}});
    const ItemStack decorated = made({{0, shield}, {4, banner}});
    EXPECT_EQ(is(decorated), is(it::kShield, 1));
    EXPECT_EQ(value_of(decorated, comp::kBannerPatterns), (Bytes{1, 1, 0}));
    EXPECT_EQ(value_of(decorated, comp::kBaseColor), (Bytes{15}));  // DyeColor.BLACK
    // A banner without patterns gives its colour; a shield that has patterns takes no more, one with a colour does.
    const ItemStack red = made({{0, shield}, {1, ItemStack(it::kRedBanner, 1)}});
    EXPECT_EQ(value_of(red, comp::kBaseColor), (Bytes{14}));
    EXPECT_EQ(value_of(red, comp::kBannerPatterns), Bytes{});
    EXPECT_EQ(is(made({{0, decorated}, {1, banner}})), kNothing);
    EXPECT_EQ(value_of(made({{0, red}, {1, banner}}), comp::kBaseColor), (Bytes{15}));
    EXPECT_EQ(is(made({{0, shield}, {1, banner}, {2, banner}})), kNothing);

    // The pot: four in a diamond, each the side it lies towards, as a template of one with its components -
    // back (1, 0), left (0, 1), right (2, 1), front (1, 2).
    const ItemStack brick(it::kBrick, 1), angler(it::kAnglerPotterySherd, 3);
    const ItemStack arms = with(it::kArmsUpPotterySherd, {{comp::kMaxStackSize, {16}}});
    const ItemStack pot = made({{1, brick}, {3, angler}, {5, brick}, {7, arms}});
    EXPECT_EQ(is(pot), is(it::kDecoratedPot, 1));
    Bytes sides;
    for (const auto& [what, patch] :
         {std::pair{it::kBrick, Bytes{0, 0}}, std::pair{it::kAnglerPotterySherd, Bytes{0, 0}}, std::pair{it::kBrick, Bytes{0, 0}},
          std::pair{it::kArmsUpPotterySherd, Bytes{1, 0, static_cast<u8>(comp::kMaxStackSize), 16}}}) {
        sides.push_back(1);
        const Bytes id = varint_bytes(what);
        sides.insert(sides.end(), id.begin(), id.end());
        sides.push_back(1);
        sides.insert(sides.end(), patch.begin(), patch.end());
    }
    EXPECT_EQ(value_of(pot, comp::kPotDecorations), sides);
    // Four bricks make the pot every pot is (PotDecorations.allBrick): nothing on it of its own.
    const ItemStack bricks = made({{1, brick}, {3, brick}, {5, brick}, {7, brick}});
    EXPECT_EQ(is(bricks), is(it::kDecoratedPot, 1));
    EXPECT_FALSE(bricks.has_patch());
    EXPECT_EQ(is(made({{0, angler}, {1, angler}, {3, angler}, {4, angler}})), kNothing);  // not in a diamond
    EXPECT_EQ(is(made({{1, brick}, {3, brick}, {5, brick}})), kNothing);
}

TEST(SpecialRecipes, WrittenBookCopies) {
    item::load_defaults();
    // WrittenBookContent: the title "T" (as no filter left it), the author "A", the generation, no pages, not resolved.
    const auto book = [](u8 generation) {
        return with(it::kWrittenBook, {{comp::kWrittenBookContent, {1, 'T', 0, 1, 'A', generation, 0, 0}}});
    };
    const ItemStack quill(it::kWritableBook, 1);
    const ItemStack two = made({{0, book(0)}, {1, quill}, {2, quill}});
    EXPECT_EQ(is(two), is(it::kWrittenBook, 2));
    EXPECT_EQ(value_of(two, comp::kWrittenBookContent), (Bytes{1, 'T', 0, 1, 'A', 1, 0, 0}));
    EXPECT_EQ(value_of(made({{4, book(1)}, {8, quill}}), comp::kWrittenBookContent), (Bytes{1, 'T', 0, 1, 'A', 2, 0, 0}));
    EXPECT_EQ(is(made({{0, book(2)}, {1, quill}})), kNothing);  // a copy of a copy is copied no further
    EXPECT_EQ(is(made({{0, book(0)}, {1, book(0)}, {2, quill}})), kNothing);
    EXPECT_EQ(is(made({{0, ItemStack(it::kWrittenBook, 1)}, {1, quill}})), kNothing);  // a book of nothing
    EXPECT_EQ(is(made({{0, book(0)}})), kNothing);
}

TEST(SpecialRecipes, Repairs) {
    item::load_defaults();
    const ItemStack first = with(
        it::kIronPickaxe, {{comp::kEnchantments, {2, ench::kEfficiency, 3, ench::kVanishingCurse, 1}}, {comp::kDamage, {100}}});
    const ItemStack second =
        with(it::kIronPickaxe, {{comp::kEnchantments, {1, ench::kBindingCurse, 1}}, {comp::kDamage, {0xC8, 0x01}}});  // 200
    // 150 and 50 left, and a twentieth of 250: 38 short of whole; of the enchantments the curses of both.
    const ItemStack repaired = made({{0, first}, {8, second}});
    EXPECT_EQ(is(repaired), is(it::kIronPickaxe, 1));
    EXPECT_EQ(value_of(repaired, comp::kDamage), (Bytes{38}));
    EXPECT_EQ(value_of(repaired, comp::kEnchantments), (Bytes{2, ench::kBindingCurse, 1, ench::kVanishingCurse, 1}));
    EXPECT_EQ(value_of(repaired, comp::kMaxDamage), Bytes{});  // the pickaxe's own
    // A new stack: nothing else of the two comes along.
    EXPECT_FALSE(
        made({{0, with(it::kIronPickaxe, {{comp::kRepairCost, {3}}})}, {1, ItemStack(it::kIronPickaxe, 1)}}).has_patch());
    // The greater durability of the two.
    const ItemStack tough = with(it::kIronPickaxe, {{comp::kMaxDamage, {0xAC, 0x02}}});  // 300
    EXPECT_EQ(value_of(made({{0, tough}, {1, ItemStack(it::kIronPickaxe, 1)}}), comp::kMaxDamage), (Bytes{0xAC, 0x02}));
    // What wears by a patch of its own: 6 and 6 left of 10, and no twentieth - whole.
    const ItemStack stick = with(it::kStick, {{comp::kMaxDamage, {10}}, {comp::kDamage, {4}}});
    const ItemStack sticks = made({{0, stick}, {8, stick}});
    EXPECT_EQ(is(sticks), is(it::kStick, 1));
    EXPECT_EQ(value_of(sticks, comp::kMaxDamage), (Bytes{10}));
    EXPECT_EQ(value_of(sticks, comp::kDamage), (Bytes{0}));
    // As much durability as an int can say: two whole ones have -2 left together, and the twentieth is a hundredth of a product
    // that wraps too, 2147483643. What is taken off by the 21474834 is worn to 2126008813.
    const ItemStack most = with(it::kStick, {{comp::kMaxDamage, {0xFF, 0xFF, 0xFF, 0xFF, 0x07}}, {comp::kDamage, {0}}});
    EXPECT_EQ(value_of(made({{0, most}, {8, most}}), comp::kDamage), (Bytes{0xED, 0xA3, 0xE1, 0xF5, 0x07}));
    // Two of two items, a stack of two, what does not wear: nothing.
    EXPECT_EQ(is(made({{0, first}, {1, ItemStack(it::kStonePickaxe, 1)}})), kNothing);
    EXPECT_EQ(is(made({{0, ItemStack(it::kIronPickaxe, 2)}, {1, second}})), kNothing);
    EXPECT_EQ(is(made({{0, ItemStack(it::kFlint, 1)}, {8, ItemStack(it::kFlint, 1)}})), kNothing);
}

TEST(SpecialRecipes, Fireworks) {
    item::load_defaults();
    const ItemStack powder(it::kGunpowder, 1), paper(it::kPaper, 1), red(it::kRedDye, 1), blue(it::kBlueDye, 1);
    // A star: gunpowder and a red dye - a small ball of red (defaultFireworkTint 0xB3312C).
    const ItemStack red_star = made({{0, powder}, {1, red}});
    EXPECT_EQ(is(red_star), is(it::kFireworkStar, 1));
    EXPECT_EQ(value_of(red_star, comp::kFireworkExplosion), (Bytes{0, 1, 0x00, 0xB3, 0x31, 0x2C, 0, 0, 0}));
    // A fire charge is a large ball, a diamond a trail, glowstone a twinkle; the dyes' colours in the grid's order
    // (blue 0x253192, white 0xF0F0F0).
    const ItemStack big = made({{0, ItemStack(it::kFireCharge, 1)},
                                {1, blue},
                                {2, powder},
                                {3, ItemStack(it::kDiamond, 1)},
                                {4, ItemStack(it::kGlowstoneDust, 1)},
                                {5, ItemStack(it::kWhiteDye, 1)}});
    EXPECT_EQ(value_of(big, comp::kFireworkExplosion), (Bytes{1, 2, 0x00, 0x25, 0x31, 0x92, 0x00, 0xF0, 0xF0, 0xF0, 0, 1, 1}));
    EXPECT_EQ(is(made({{0, powder}, {1, powder}, {2, red}})), kNothing);
    EXPECT_EQ(is(made({{0, powder}, {1, ItemStack(it::kFireCharge, 1)}, {2, ItemStack(it::kFeather, 1)}, {3, red}})), kNothing);
    EXPECT_EQ(is(made({{0, powder}, {1, ItemStack(it::kFireCharge, 1)}})), kNothing);

    // A rocket of paper and gunpowder flies for one - what a rocket does anyway (and what firework_rocket_simple,
    // after it by id, would make).
    const ItemStack plain = made({{0, paper}, {1, powder}});
    EXPECT_EQ(is(plain), is(it::kFireworkRocket, 3));
    EXPECT_FALSE(plain.has_patch());
    // Three gunpowder, a star and a star of nothing: a flight of three, one explosion.
    const ItemStack rocket =
        made({{0, paper}, {1, powder}, {2, powder}, {3, powder}, {4, red_star}, {5, ItemStack(it::kFireworkStar, 1)}});
    EXPECT_EQ(value_of(rocket, comp::kFireworks), (Bytes{3, 1, 0, 1, 0x00, 0xB3, 0x31, 0x2C, 0, 0, 0}));
    EXPECT_EQ(is(made({{0, paper}, {1, powder}, {2, powder}, {3, powder}, {4, powder}})), kNothing);
    EXPECT_EQ(is(made({{0, paper}, {1, paper}, {2, powder}})), kNothing);
    EXPECT_EQ(is(made({{0, paper}, {1, red_star}})), kNothing);

    // A star and a dye: the explosion fades to the dye; a star of nothing is a small ball that fades.
    EXPECT_EQ(value_of(made({{0, red_star}, {1, blue}}), comp::kFireworkExplosion),
              (Bytes{0, 1, 0x00, 0xB3, 0x31, 0x2C, 1, 0x00, 0x25, 0x31, 0x92, 0, 0}));
    EXPECT_EQ(value_of(made({{0, ItemStack(it::kFireworkStar, 1)}, {1, blue}}), comp::kFireworkExplosion),
              (Bytes{0, 0, 1, 0x00, 0x25, 0x31, 0x92, 0, 0}));
    EXPECT_EQ(is(made({{0, red_star}, {1, red_star}, {2, blue}})), kNothing);
}

TEST(SpecialRecipes, MapsAreExtendedWhereTheLevelHasThem) {
    item::load_defaults();
    Cells g;
    for (u32 k = 0; k < 9; ++k) g.cell[k] = k == 4 ? with(it::kFilledMap, {{comp::kMapId, {3}}}) : ItemStack(it::kPaper, 1);
    OneMap level;
    const item::CraftWorld world{&level, &one_map_facts};
    const ItemStack larger = made(g, &world);
    EXPECT_EQ(is(larger), is(it::kFilledMap, 1));
    EXPECT_EQ(value_of(larger, comp::kMapId), (Bytes{3}));
    EXPECT_EQ(value_of(larger, comp::kMapPostProcessing), (Bytes{1}));  // MapPostProcessing.SCALE: made larger when taken
    EXPECT_EQ(is(made(g)), kNothing);                                   // no level to ask
    level.scale = 4;
    EXPECT_EQ(is(made(g, &world)), kNothing);  // as large as a map gets
    level = {0, false};
    EXPECT_EQ(is(made(g, &world)), kNothing);  // a map the level has no data of
    level = {0, true};
    g.cell[4] = ItemStack(it::kFilledMap, 1);  // no MAP_ID
    EXPECT_EQ(is(made(g, &world)), kNothing);
}

// Recipe.getRemainingItems: the item's remainder by default; a banner copied and a book copied stay.
TEST(SpecialRecipes, WhatIsLeftInTheGrid) {
    item::load_defaults();
    const auto left_of = [](const Cells& g) {
        u32 recipe = item::kNoRecipe;
        item::craft(g.cell, 3, 3, nullptr, &recipe);
        EXPECT_NE(recipe, item::kNoRecipe);
        std::vector<ItemStack> out(9);
        item::remaining(g.cell, 3, 3, recipe, out.data());
        return out;
    };
    const ItemStack milk(it::kMilkBucket, 1), sugar(it::kSugar, 1), wheat(it::kWheat, 1);
    const std::vector<ItemStack> cake = left_of({{0, milk},
                                                 {1, milk},
                                                 {2, milk},
                                                 {3, sugar},
                                                 {4, ItemStack(it::kEgg, 1)},
                                                 {5, sugar},
                                                 {6, wheat},
                                                 {7, wheat},
                                                 {8, wheat}});
    for (u32 k = 0; k < 9; ++k) EXPECT_EQ(is(cake[k]), k < 3 ? is(it::kBucket, 1) : kNothing) << k;

    const ItemStack patterned = with(it::kWhiteBanner, {{comp::kBannerPatterns, {1, 1, 14}}}, 4);
    const std::vector<ItemStack> banners = left_of({{2, ItemStack(it::kWhiteBanner, 1)}, {7, patterned}});
    EXPECT_EQ(is(banners[2]), kNothing);
    EXPECT_EQ(is(banners[7]), is(it::kWhiteBanner, 1));  // copyWithCount(1)
    EXPECT_TRUE(item::same_item_same_components(banners[7], patterned));

    const ItemStack book = with(it::kWrittenBook, {{comp::kWrittenBookContent, {1, 'T', 0, 1, 'A', 0, 0, 0}}});
    const std::vector<ItemStack> books =
        left_of({{0, ItemStack(it::kWritableBook, 1)}, {4, book}, {8, ItemStack(it::kWritableBook, 1)}});
    EXPECT_EQ(is(books[0]), kNothing);
    EXPECT_TRUE(item::same_item_same_components(books[4], book));
    EXPECT_EQ(is(books[8]), kNothing);

    // Where nothing is made: a copy of every cell (ResultSlot.copyAllInputItems).
    const Cells stray{{0, ItemStack(it::kStone, 5)}};
    ItemStack out[9];
    item::remaining(stray.cell, 3, 3, item::kNoRecipe, out);
    EXPECT_EQ(is(out[0]), is(it::kStone, 5));

    // At a crafting table: the copy is taken, the banner with patterns stays in its cell, the plain one is used up.
    Fixture f;
    f.m.inv.items[0] = patterned;
    f.m.inv.items[1] = ItemStack(it::kWhiteBanner, 1);
    f.open_table();
    EXPECT_TRUE(f.left(37));
    EXPECT_TRUE(f.right(1));
    EXPECT_TRUE(f.left(37));
    EXPECT_TRUE(f.left(38));
    EXPECT_TRUE(f.left(5));
    EXPECT_EQ(f.at(0), is(it::kWhiteBanner, 1));
    EXPECT_TRUE(f.left(0));
    EXPECT_EQ(is(f.m.carried), is(it::kWhiteBanner, 1));
    EXPECT_TRUE(item::same_item_same_components(f.m.carried, patterned));
    EXPECT_EQ(f.at(1), is(it::kWhiteBanner, 1));
    EXPECT_TRUE(item::same_item_same_components(f.m.at(1), patterned));
    EXPECT_EQ(f.at(5), kNothing);
    EXPECT_EQ(f.at(0), kNothing);
}

// A map made larger at a crafting table becomes that map when it is taken (ResultSlot.checkTakeAchievements) or
// shift-clicked out (CraftingMenu.quickMoveStack: before it moves).
TEST(SpecialRecipes, AnExtendedMapIsMadeWhenTaken) {
    item::load_defaults();
    Fixture f;
    FakeMaps maps;
    const server::MenuWorld world{{&maps, &fake_map_facts}, &fake_crafted};
    const Menu::Ctx cx{false, f.fx, f.c, 0, &world};
    f.m.inv.items[0] = with(it::kFilledMap, {{comp::kMapId, {3}}}, 2);
    f.m.inv.items[1] = ItemStack(it::kPaper, 16);
    f.open_table();
    EXPECT_TRUE(f.m.click(37, 1, C::kPickup, cx));  // one of the two maps onto the cursor
    EXPECT_TRUE(f.m.click(5, 1, C::kPickup, cx));
    EXPECT_TRUE(f.m.click(38, 0, C::kPickup, cx));
    for (const i32 cell : {1, 2, 3, 4, 6, 7, 8, 9}) EXPECT_TRUE(f.m.click(cell, 1, C::kPickup, cx));
    EXPECT_EQ(f.at(0), is(it::kFilledMap, 1));
    EXPECT_EQ(value_of(f.m.at(0), comp::kMapPostProcessing), (Bytes{1}));
    EXPECT_TRUE(f.m.click(0, 0, C::kQuickMove, cx));
    EXPECT_EQ(maps.crafted, 2u);  // the stack that moves, and the copy onQuickCraft is handed (a map vanilla makes too)
    EXPECT_EQ(f.at(5), kNothing);
    EXPECT_EQ(f.at(0), kNothing);
}
