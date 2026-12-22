// SPDX-License-Identifier: GPL-3.0-or-later
// What a horse is made with and born with (server/mobs/horses.hpp), and the screen of what it wears and carries
// (HorseInventoryMenu, server/items/inventory.hpp). The numbers are worked out by hand from AbstractHorse and
// AbstractMountInventoryMenu (26.3).
#include <gtest/gtest.h>

#include <vector>

#include "proto/packets.hpp"
#include "server/items/inventory.hpp"
#include "server/mobs/horses.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
using server::Effect;
using server::Effects;
using server::Menu;
namespace horses = server::horses;
namespace it = proto::gen::item;
namespace et = proto::gen::entity_type;
namespace eq = item::equip;
using C = proto::sb::ContainerClick;

namespace {

// A generator that says what it is told to, in turn, and what it was asked.
struct Said {
    std::vector<double> draws;
    std::vector<i32> asked;
    usize at = 0;
    double next() { return draws[at++]; }
};
double drawn(double a, double b, horses::Range range, std::vector<double> draws) {
    Said said{std::move(draws), {}, 0};
    const double v = horses::offspring_attribute(a, b, range, [&] { return said.next(); });
    EXPECT_EQ(said.at, 3u);  // three, whatever comes of them
    return v;
}

}  // namespace

TEST(Horse, HealthIsTwoDiceSpeedAndJumpThreeDraws) {
    std::vector<i32> asked;
    i32 next = 3;
    const float health = horses::generate_max_health([&](i32 bound) {
        asked.push_back(bound);
        return next++;
    });
    EXPECT_EQ(health, 22.0f);  // 15 + 3 + 4
    EXPECT_EQ(asked, (std::vector<i32>{8, 9}));

    Said said{{0.5, 0.25, 0.0}, {}, 0};
    EXPECT_DOUBLE_EQ(horses::generate_speed([&] { return said.next(); }), (0.44999998807907104 + 0.15 + 0.075) * 0.25);
    EXPECT_EQ(said.at, 3u);
    said.at = 0;
    EXPECT_DOUBLE_EQ(horses::generate_jump_strength([&] { return said.next(); }), 0.4000000059604645 + 0.1 + 0.05);
    EXPECT_EQ(said.at, 3u);
}

TEST(Horse, ADeadOneIsFastAndJumpsAsItsClassHasIt) {
    // ZombieHorse: 0.5 and three draws of a fifteenth; nine blocks a second and up to three more, over 42.16 (as a double of a
    // float).
    Said said{{1.0, 0.5, 0.0}, {}, 0};
    EXPECT_DOUBLE_EQ(horses::generate_zombie_jump_strength([&] { return said.next(); }), 0.6);
    EXPECT_EQ(said.at, 3u);
    said.at = 0;
    EXPECT_DOUBLE_EQ(horses::generate_zombie_speed([&] { return said.next(); }), 10.5 / 42.15999984741211);
    EXPECT_EQ(said.at, 3u);
}

TEST(Horse, ALlamaIsAsStrongAsItIsDrawn) {
    std::vector<i32> asked;
    const auto strength = [&](float draw, i32 die) {
        return horses::random_strength(
            [&](i32 bound) {
                asked.push_back(bound);
                return die;
            },
            [&] { return draw; });
    };
    EXPECT_EQ(strength(0.5f, 2), 3);
    EXPECT_EQ(strength(0.04f, 0), 1);  // "random.nextFloat() < 0.04f ? 5 : 3"
    EXPECT_EQ(strength(0.03f, 4), 5);
    EXPECT_EQ(asked, (std::vector<i32>{3, 3, 5}));

    asked.clear();
    const auto born = [&](i32 a, i32 b, i32 die, float draw) {
        return horses::offspring_strength(
            a, b,
            [&](i32 bound) {
                asked.push_back(bound);
                return die;
            },
            [&] { return draw; });
    };
    EXPECT_EQ(born(2, 4, 3, 0.5f), 4);
    EXPECT_EQ(born(4, 2, 0, 0.03f), 1);
    EXPECT_EQ(born(4, 2, 0, 0.02f), 2);
    EXPECT_EQ(born(5, 5, 4, 0.0f), 5);  // (setStrength: five at the most)
    EXPECT_EQ(asked, (std::vector<i32>{4, 4, 4, 5}));

    EXPECT_EQ(horses::strength_of(0), 1);
    EXPECT_EQ(horses::strength_of(-7), 1);
    EXPECT_EQ(horses::strength_of(9), 5);
    EXPECT_EQ(horses::llama_variant_of(-1), 0);  // (Llama.Variant.byId: CLAMP)
    EXPECT_EQ(horses::llama_variant_of(3), 3);
    EXPECT_EQ(horses::llama_variant_of(9), 3);
}

TEST(Horse, WhatAFoalIsHeldToIsTheLeastAndTheMostOfTheDraws) {
    // MIN_HEALTH .. MAX_MOVEMENT_SPEED: 15 and 30 points, 0.4 and 1.0 of a jump, 0.1125 and 0.3375 of speed - as floats.
    EXPECT_EQ(horses::health_range().min, 15.0);
    EXPECT_EQ(horses::health_range().max, 30.0);
    EXPECT_EQ(horses::jump_range().min, static_cast<double>(0.4f));
    EXPECT_NEAR(horses::jump_range().max, 1.0, 1e-6);
    EXPECT_NEAR(horses::speed_range().min, 0.1125, 1e-6);
    EXPECT_NEAR(horses::speed_range().max, 0.3375, 1e-6);
}

TEST(Horse, AFoalIsAboutTheMiddleOfTheTwo) {
    const horses::Range health{15.0, 30.0};
    // The middle of 20 and 26; six apart and two margins of 0.15 * 15: it is drawn over ten and a half.
    EXPECT_DOUBLE_EQ(drawn(20, 26, health, {0.5, 0.5, 0.5}), 23.0);
    EXPECT_DOUBLE_EQ(drawn(20, 26, health, {1.0, 1.0, 1.0}), 28.25);
    EXPECT_DOUBLE_EQ(drawn(20, 26, health, {0.0, 0.0, 0.0}), 17.75);
    EXPECT_DOUBLE_EQ(drawn(26, 20, health, {0.75, 0.5, 0.25}), 23.0);
}

TEST(Horse, AFoalOutsideOfTheRangeIsAsFarInside) {
    const horses::Range health{15.0, 30.0};
    EXPECT_DOUBLE_EQ(drawn(30, 30, health, {1.0, 1.0, 1.0}), 27.75);  // 32.25, back from 30
    EXPECT_DOUBLE_EQ(drawn(15, 15, health, {0.0, 0.0, 0.0}), 17.25);  // 12.75, back from 15
    // Parents that a command made more or less than any horse is count as the most and the least there is.
    EXPECT_DOUBLE_EQ(drawn(500, 30, health, {0.5, 0.5, 0.5}), 30.0);
    EXPECT_DOUBLE_EQ(drawn(-3, 1, health, {0.5, 0.5, 0.5}), 15.0);
}

TEST(Horse, ItIsUpInFiveTicksAndDownAgain) {
    float up = 0.0f;
    const float expected[] = {0.45f, 0.72f, 0.882f, 0.9792f, 1.0f, 1.0f};
    for (const float e : expected) EXPECT_NEAR(up = horses::next_stand_anim(up, true), e, 1e-5f);
    // "+= (0.8 s^3 - s) * 0.6 - 0.05": from 1, 0.83 - and never under nought.
    EXPECT_NEAR(up = horses::next_stand_anim(up, false), 0.83f, 1e-5f);
    for (int i = 0; i < 40; ++i) up = horses::next_stand_anim(up, false);
    EXPECT_EQ(up, 0.0f);
}

TEST(Horse, ACoatIsAVariantAndMarkingsInTwoBytes) {
    EXPECT_EQ(horses::coat_of(6, 4), 6 | 4 << 8);
    EXPECT_EQ(horses::variant_of(6 | 4 << 8), 6);
    EXPECT_EQ(horses::markings_of(6 | 4 << 8), 4);
    EXPECT_EQ(horses::variant_of(9), 2);          // (ByIdMap: WRAP, of seven)
    EXPECT_EQ(horses::markings_of(7 << 8), 2);    // (...of five)
    EXPECT_EQ(horses::markings_of(-1), 255 % 5);  // a tag's Variant is any int
}

// ---------------------------------------------------------------------------- its screen

namespace {

// The screen of a mount of this type: what it wears, what is in its chest, and the player's inventory behind them.
struct Mount {
    Menu m;
    Effects fx;
    ItemStack worn[eq::kCount];
    ItemStack chest[15];
    u32 columns, type;
    u8 slots = 1 << eq::kBody | 1 << eq::kSaddle;
    bool creative = false;
    Mount(u32 of, u32 wide) : columns(wide), type(of) { m.open(Menu::Kind::kMount, 1, wide); }
    Menu::Ctx ctx() {
        Menu::Ctx cx{creative, fx};
        cx.c.worn = worn;
        cx.c.mount_type = type;
        cx.c.mount_slots = slots;
        if (columns) cx.c.chest[0] = chest;
        return cx;
    }
    void click(i32 slot, i32 button, u32 input) { EXPECT_TRUE(m.click(slot, button, input, ctx())); }
    void left(i32 slot) { click(slot, 0, C::kPickup); }
    void shift(i32 slot) { click(slot, 0, C::kQuickMove); }
    ItemStack& hotbar(u32 i) { return m.inv.items[i]; }
    // Whether the one thing said is that this slot holds another stack - which was put on, or only taken off.
    bool said(u32 slot, bool put_on) {
        bool only = !fx.empty();
        for (const Effect& e : fx) only &= e.kind == Effect::kMountGear && e.slot == slot;
        only = only && (fx.back().value != 0) == put_on;
        fx.clear();
        return only;
    }
};

}  // namespace

TEST(MountMenu, HasTwoSlotsThenItsChestThenTheInventory) {
    Mount horse(et::kHorse, 0);
    EXPECT_EQ(horse.m.slot_count(), 2 + 36);
    Mount mule(et::kMule, 5);
    EXPECT_EQ(mule.m.slot_count(), 2 + 15 + 36);
    mule.chest[14] = ItemStack(it::kStone, 7);
    mule.m.inv.items[9] = ItemStack(it::kDirt, 3);
    mule.m.inv.items[8] = ItemStack(it::kDirt, 4);
    EXPECT_TRUE(mule.m.click(-1, 0, C::kPickup, mule.ctx()));  // (what it looks through is what the last operation was given)
    EXPECT_EQ(mule.m.at(16).count(), 7u);
    EXPECT_EQ(mule.m.at(17).count(), 3u);
    EXPECT_EQ(mule.m.at(17 + 35).count(), 4u);
}

TEST(MountMenu, EachSlotTakesItsOwnAndOneOfIt) {
    Mount horse(et::kHorse, 0);
    horse.m.carried = ItemStack(it::kIronHorseArmor, 1);
    horse.left(0);  // an armour is no saddle
    EXPECT_TRUE(horse.worn[eq::kSaddle].empty());
    EXPECT_TRUE(horse.fx.empty());
    horse.left(1);
    EXPECT_EQ(horse.worn[eq::kBody].item(), it::kIronHorseArmor);
    EXPECT_TRUE(horse.m.carried.empty());
    EXPECT_TRUE(horse.said(eq::kBody, true));
    horse.m.carried = ItemStack(it::kSaddle, 1);
    horse.left(0);
    EXPECT_EQ(horse.worn[eq::kSaddle].item(), it::kSaddle);
    EXPECT_TRUE(horse.said(eq::kSaddle, true));
    horse.left(0);  // ...and off again
    EXPECT_TRUE(horse.worn[eq::kSaddle].empty());
    EXPECT_EQ(horse.m.carried.item(), it::kSaddle);
    EXPECT_TRUE(horse.said(eq::kSaddle, false));
    horse.left(1);  // the two do not trade places
    EXPECT_EQ(horse.worn[eq::kBody].item(), it::kIronHorseArmor);
    EXPECT_EQ(horse.m.carried.item(), it::kSaddle);
}

TEST(MountMenu, WhatItsClassDoesNotWearOrMayNotYetIsNotTaken) {
    Mount mule(et::kMule, 0);  // no armor is made for a mule
    mule.m.carried = ItemStack(it::kIronHorseArmor, 1);
    mule.left(1);
    EXPECT_TRUE(mule.worn[eq::kBody].empty());
    mule.slots = 1 << eq::kBody;  // canUseSlot(SADDLE): not while it is wild
    mule.m.carried = ItemStack(it::kSaddle, 1);
    mule.left(0);
    EXPECT_TRUE(mule.worn[eq::kSaddle].empty());
    mule.slots |= 1 << eq::kSaddle;
    mule.left(0);
    EXPECT_FALSE(mule.worn[eq::kSaddle].empty());
}

TEST(MountMenu, AShiftClickPutsOnWhatItMayWearAndStowsTheRest) {
    Mount horse(et::kHorse, 0);
    horse.hotbar(0) = ItemStack(it::kSaddle, 1);
    horse.hotbar(1) = ItemStack(it::kSaddle, 1);
    horse.hotbar(2) = ItemStack(it::kStone, 5);
    const i32 bar = 2 + 27;
    horse.shift(bar);
    EXPECT_FALSE(horse.worn[eq::kSaddle].empty());
    EXPECT_TRUE(horse.hotbar(0).empty());
    EXPECT_TRUE(horse.said(eq::kSaddle, true));
    // A second saddle, with no place on it: from the hotbar into the rest of the inventory, as whatever it does not wear.
    horse.shift(bar + 1);
    EXPECT_EQ(horse.m.inv.items[9].item(), it::kSaddle);
    horse.shift(bar + 2);
    EXPECT_EQ(horse.m.inv.items[10].item(), it::kStone);
    EXPECT_TRUE(horse.fx.empty());
    // Off again it goes to the far end: the last of the hotbar.
    horse.shift(0);
    EXPECT_TRUE(horse.worn[eq::kSaddle].empty());
    EXPECT_EQ(horse.hotbar(8).item(), it::kSaddle);
    EXPECT_TRUE(horse.said(eq::kSaddle, false));
}

TEST(MountMenu, AShiftClickFillsItsChestBeforeAnythingElse) {
    Mount mule(et::kMule, 5);
    mule.hotbar(0) = ItemStack(it::kStone, 40);
    mule.chest[3] = ItemStack(it::kStone, 50);
    mule.shift(2 + 15 + 27);  // fourteen onto the stack there is, the rest into the first empty place
    EXPECT_EQ(mule.chest[3].count(), 64u);
    EXPECT_EQ(mule.chest[0].count(), 26u);
    EXPECT_TRUE(mule.hotbar(0).empty());
    for (ItemStack& s : mule.chest) s = ItemStack(it::kDirt, 64);
    mule.hotbar(0) = ItemStack(it::kStone, 40);
    mule.shift(2 + 15 + 27);  // no room: to the other half of the inventory
    EXPECT_EQ(mule.m.inv.items[9].count(), 40u);
    mule.shift(2);  // out of the chest, from the far end
    EXPECT_TRUE(mule.chest[0].empty());
    EXPECT_EQ(mule.hotbar(8).item(), it::kDirt);
}
