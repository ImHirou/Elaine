// SPDX-License-Identifier: GPL-3.0-or-later
// What a menu says of what is taken out of it: the statistic ITEM_CRAFTED (ItemStack.onCraftedBy) and the potion of
// BREWED_POTION, by every way there is of taking something.
//
// Expected numbers are worked out by hand from vanilla (26.3): Slot (tryRemove, safeTake, onQuickCraft), ResultSlot,
// FurnaceResultSlot, MerchantResultSlot (remove, onSwapCraft, checkTakeAchievements), StonecutterMenu$2 and SmithingMenu.onTake,
// BrewingStandMenu$PotionSlot, and the quickMoveStack of each menu.
#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include "item/food.hpp"
#include "item/stations.hpp"
#include "item/trading.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/items/inventory.hpp"

#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
using server::Effect;
using server::Menu;
namespace it = proto::gen::item;
using C = proto::sb::ContainerClick;

namespace {

// (item, how many more)
using Crafted = std::vector<std::pair<u32, u32>>;

struct Table {
    Menu m;
    server::Effects fx;
    server::Containers c;
    server::Chest chest;
    server::Furnace furnace;
    item::Offers offers;
    i32 numbers[4] = {};

    Menu::Ctx cx() { return {false, fx, c}; }
    void click(i32 slot, u32 how = C::kPickup, i32 button = 0) { EXPECT_TRUE(m.click(slot, button, how, cx())); }
    // What was counted since the last call.
    Crafted crafted() {
        Crafted out;
        for (const Effect& e : fx)
            if (e.kind == Effect::kCrafted) out.emplace_back(e.value, e.slot);
        fx.clear();
        return out;
    }
    std::vector<i32> potions() {
        std::vector<i32> out;
        for (const Effect& e : fx)
            if (e.kind == Effect::kPotionTaken) out.push_back(static_cast<i32>(e.value) - 1);
        fx.clear();
        return out;
    }
    std::pair<u32, u32> cursor() const { return {m.carried.item(), m.carried.count()}; }
};

// A crafting table with `logs` logs in its first cell: 0 is the result, 1 .. 9 the grid, 10 .. 36 the inventory, 37 .. 45 the
// hotbar.
void logs_in(Table& t, u32 logs) {
    t.m.open(Menu::Kind::kCrafting, 3);
    t.m.inv.items[0] = ItemStack(it::kOakLog, logs);
    t.click(37), t.click(1);
    t.fx.clear();
}

}  // namespace

TEST(CraftedCount, ACraftingResultIsCountedByWhatWasAskedFor) {
    Table t;
    logs_in(t, 12);
    t.click(0);
    EXPECT_EQ(t.cursor(), std::pair(u32{it::kOakPlanks}, 4u));
    EXPECT_EQ(t.crafted(), (Crafted{{it::kOakPlanks, 4}}));
    t.click(0);  // onto the four on the cursor
    EXPECT_EQ(t.crafted(), (Crafted{{it::kOakPlanks, 4}}));
    t.click(10);
    EXPECT_EQ(t.crafted(), Crafted{});  // what is laid down is nobody's craft
    // Half of it: ResultContainer.removeItem gives all four, and removeCount is the two that were asked for.
    t.click(0, C::kPickup, 1);
    EXPECT_EQ(t.cursor(), std::pair(u32{it::kOakPlanks}, 4u));
    EXPECT_EQ(t.crafted(), (Crafted{{it::kOakPlanks, 2}}));
    t.click(11);
    // Dropped, one or all: all four fall, and one of them is counted - or four, as often as there is something to make.
    t.click(0, C::kThrow, 0);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kOakPlanks, 1}}));
    t.click(0, C::kSwap, 5);
    EXPECT_EQ(t.m.inv.items[5].count(), 4u);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kOakPlanks, 4}}));
    // Seven logs are left: a shift-click makes planks of all of them, each once counted and never as air.
    t.click(0, C::kQuickMove);
    EXPECT_EQ(t.crafted(), (Crafted(7, {it::kOakPlanks, 4})));
}

TEST(CraftedCount, WhatDoesNotFitIsNotCraftedByAShiftClick) {
    Table t;
    logs_in(t, 2);
    for (ItemStack& s : t.m.inv.items) s = ItemStack(it::kStone, 64);
    t.m.inv.items[20] = ItemStack(it::kOakPlanks, 61);
    t.click(0, C::kQuickMove);  // three of the four fit: the fourth is thrown out, and is none of what was crafted
    EXPECT_EQ(t.crafted(), (Crafted{{it::kOakPlanks, 3}}));
    t.click(0, C::kQuickMove);
    EXPECT_EQ(t.crafted(), Crafted{});
}

// A furnace's result and a merchant's are said even where nothing was counted: of a stack that is swapped away, and, behind a
// shift-click, of what is left of it - which is air.
TEST(CraftedCount, AFurnaceCountsWhatIsTakenAndSaysSoOfNothing) {
    Table t;
    t.c.furnace = &t.furnace;
    t.furnace.items[2] = ItemStack(it::kIronIngot, 11);
    t.m.open(Menu::Kind::kFurnace, 2);
    t.click(2, C::kPickup, 1);
    EXPECT_EQ(t.cursor(), std::pair(u32{it::kIronIngot}, 6u));
    EXPECT_EQ(t.crafted(), (Crafted{{it::kIronIngot, 6}}));
    t.click(3);
    t.click(2, C::kThrow, 0);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kIronIngot, 1}}));
    t.click(2, C::kSwap, 4);
    EXPECT_EQ(t.m.inv.items[4].count(), 4u);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kIronIngot, 0}}));
    t.furnace.items[2] = ItemStack(it::kGoldIngot, 9);
    t.click(2, C::kQuickMove);
    ASSERT_EQ(t.fx.back().kind, Effect::kFurnaceTaken);  // (counted ahead of the experience)
    EXPECT_EQ(t.crafted(), (Crafted{{it::kGoldIngot, 9}, {0, 0}}));
}

TEST(CraftedCount, AMerchantCountsWhatIsBought) {
    Table t;
    item::Offer sells;
    sells.a = item::Cost(it::kEmerald, 1);
    sells.result = ItemStack(it::kBread, 6);
    sells.max_uses = 16;
    t.offers.push_back(sells);
    t.c.offers = &t.offers;
    t.m.open(Menu::Kind::kMerchant, 5);
    t.m.inv.items[9] = ItemStack(it::kEmerald, 4);
    t.click(3), t.click(0);
    t.fx.clear();
    t.click(2);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kBread, 6}}));
    t.click(4);
    t.click(2, C::kPickup, 1);  // half of the six: all of them come, three are counted
    EXPECT_EQ(t.cursor(), std::pair(u32{it::kBread}, 6u));
    EXPECT_EQ(t.crafted(), (Crafted{{it::kBread, 3}}));
    t.click(5);
    t.click(2, C::kQuickMove);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kBread, 6}, {0, 0}, {it::kBread, 6}, {0, 0}}));
}

// A stonecutter's and a smithing table's count the stack they hand over, which a shift-click has emptied by then.
TEST(CraftedCount, AStonecutterCountsNothingOfAShiftClick) {
    Table t;
    t.m.open(Menu::Kind::kStonecutter, 4);
    t.m.inv.items[0] = ItemStack(it::kStone, 3);
    t.click(29, C::kQuickMove);
    i32 slab = -1;
    for (u32 i = 0; i < item::stonecut_count(ItemStack(it::kStone, 1)); ++i)
        if (item::stonecut(ItemStack(it::kStone, 1), i).item() == it::kStoneSlab) slab = static_cast<i32>(i);
    ASSERT_TRUE(t.m.button(slab, t.cx()));
    t.click(1);
    EXPECT_EQ(t.crafted(), (Crafted{{it::kStoneSlab, 2}}));
    t.click(2);
    t.click(1, C::kQuickMove);
    EXPECT_EQ(t.crafted(), (Crafted{{0, 0}, {0, 0}}));
}

TEST(CraftedCount, AnAnvilCountsNothing) {
    Table t;
    t.m.open(Menu::Kind::kAnvil, 6);
    t.m.inv.items[0] = ItemStack(it::kIronSword, 1);
    t.click(30, C::kQuickMove);
    ASSERT_TRUE(t.m.rename("Blade", t.cx()));
    Menu::Ctx rich = t.cx();
    rich.level = 30;
    ASSERT_TRUE(t.m.click(2, 0, C::kPickup, rich));
    EXPECT_EQ(t.cursor(), std::pair(u32{it::kIronSword}, 1u));
    EXPECT_EQ(t.crafted(), Crafted{});
}

// PotionSlot.onTake: of whatever leaves one of the three places by its own way out - not of the bottle that has no contents, nor
// of the fuel -, and of a shift-click the stack that was clicked, though it has moved away.
TEST(BrewedPotion, IsSaidOfEveryPotionTakenOut) {
    Table t;
    constexpr u32 kPotion = 5;
    t.c.chest[0] = t.chest.items, t.c.numbers = t.numbers;
    t.m.open(Menu::Kind::kBrewing, 8);
    for (u32 i = 0; i < 3; ++i) t.chest.items[i] = item::potion_stack(i == 1 ? it::kSplashPotion : it::kPotion, kPotion + i);
    t.click(0);
    EXPECT_EQ(t.potions(), std::vector<i32>{static_cast<i32>(kPotion)});
    t.click(5);
    t.click(1, C::kQuickMove);
    EXPECT_EQ(t.potions(), std::vector<i32>{static_cast<i32>(kPotion + 1)});
    t.click(2, C::kSwap, 3);
    EXPECT_EQ(t.potions(), std::vector<i32>{static_cast<i32>(kPotion + 2)});
    t.chest.items[0] = ItemStack(it::kPotion, 1);  // PotionContents.EMPTY: contents, and no potion
    t.click(0, C::kThrow, 0);
    EXPECT_EQ(t.potions(), std::vector<i32>{-1});
    t.chest.items[0] = ItemStack(it::kGlassBottle, 1);
    t.chest.items[4] = ItemStack(it::kBlazePowder, 2);
    t.click(0, C::kQuickMove), t.click(4, C::kQuickMove);
    EXPECT_EQ(t.potions(), std::vector<i32>{});
}
