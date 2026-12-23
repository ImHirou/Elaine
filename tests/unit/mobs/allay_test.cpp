// SPDX-License-Identifier: GPL-3.0-or-later
// What of an allay needs no game (server/mobs/allay.hpp): what is the same item to it (Allay.allayConsidersItemEqual), and how
// what a mob throws flies (BehaviorUtils.throwItem: server/mobs/pickup.hpp). The numbers are read off the 26.3 jar.
#include "server/mobs/allay.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <vector>

#include "item/codec.hpp"
#include "item/container.hpp"
#include "item/stack.hpp"
#include "proto/varint.hpp"
#include "server/mobs/pickup.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP

using item::ItemStack;
using server::allay::considers_equal;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace mobs = proto::gen::mobs;

namespace {

ItemStack with(u32 item, u32 type, std::initializer_list<u8> value, u32 count = 1) {
    const std::vector<u8> bytes(value);
    item::PatchBuilder b;
    b.set(type, {bytes.data(), bytes.size()});
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(item, count, id);
}
// PotionContents: a potion of that id (Optional, a holder), no colour, no effects, no name.
ItemStack potion(u32 item, u8 id) { return with(item, comp::kPotionContents, {1, id, 0, 0, 0}); }

}  // namespace

TEST(Allay, ConsidersAnItemTheSameWhateverElseIsOnIt) {
    EXPECT_TRUE(considers_equal(ItemStack(it::kDiamond, 1), ItemStack(it::kDiamond, 64)));
    EXPECT_FALSE(considers_equal(ItemStack(it::kDiamond, 1), ItemStack(it::kEmerald, 1)));
    // Worn, named: it is the item it is.
    const ItemStack fresh(it::kIronSword, 1), worn = with(it::kIronSword, comp::kDamage, {100}),
                                              named = with(it::kIronSword, comp::kCustomName, {8, 0, 1, 'A'});
    EXPECT_TRUE(considers_equal(fresh, worn));
    EXPECT_TRUE(considers_equal(worn, named));
    // Nothing is like nothing, and like nothing else (equipmentHasChanged asks of an empty hand too).
    EXPECT_TRUE(considers_equal(ItemStack(), ItemStack()));
    EXPECT_FALSE(considers_equal(ItemStack(), fresh));
    EXPECT_FALSE(considers_equal(fresh, ItemStack()));
}

TEST(Allay, TellsOnePotionFromAnother) {
    EXPECT_TRUE(considers_equal(potion(it::kPotion, 9), potion(it::kPotion, 9)));
    EXPECT_FALSE(considers_equal(potion(it::kPotion, 9), potion(it::kPotion, 10)));
    EXPECT_FALSE(considers_equal(potion(it::kPotion, 9), potion(it::kSplashPotion, 9)));
    // One that no potion is said of has the empty one of its item, which is not any other.
    EXPECT_TRUE(considers_equal(ItemStack(it::kPotion, 1), ItemStack(it::kPotion, 1)));
    EXPECT_FALSE(considers_equal(ItemStack(it::kPotion, 1), potion(it::kPotion, 9)));
    EXPECT_FALSE(considers_equal(potion(it::kTippedArrow, 9), ItemStack(it::kTippedArrow, 1)));
    // What is said of an item that is no potion counts as well: "item.get(DataComponents.POTION_CONTENTS)".
    EXPECT_FALSE(considers_equal(potion(it::kStick, 9), ItemStack(it::kStick, 1)));
    EXPECT_TRUE(considers_equal(potion(it::kStick, 9), potion(it::kStick, 9)));
}

// Allay.THROW_SOUND_PITCHES: sixteen, two of them 1.0f; one is drawn.
TEST(Allay, ThrowsInTheseNotes) {
    ASSERT_EQ(std::size(server::allay::kThrowPitches), 16u);
    EXPECT_EQ(server::allay::kThrowPitches[0], 0.5625f);
    EXPECT_EQ(server::allay::kThrowPitches[15], 4.0f);
    EXPECT_EQ(std::ranges::count(server::allay::kThrowPitches, 1.0f), 2);
    EXPECT_TRUE(std::ranges::is_sorted(server::allay::kThrowPitches));
}

// #duplicates_allays
TEST(Allay, IsDoubledByAnAmethystShard) {
    ASSERT_EQ(std::size(mobs::allay::kDuplicatesAllays), 1u);
    EXPECT_EQ(mobs::allay::kDuplicatesAllays[0], u32{it::kAmethystShard});
}

TEST(MobThrow, FliesTheWayOfThePlace) {
    double v[3];
    // Three, four and twelve off: thirteen.
    server::pickup::throw_velocity({1.0, 64.0, -2.0}, {4.0, 68.0, 10.0}, {0.2, 0.3, 0.2}, v);
    EXPECT_NEAR(v[0], 3.0 / 13.0 * 0.2, 1e-15);
    EXPECT_NEAR(v[1], 4.0 / 13.0 * 0.3, 1e-15);
    EXPECT_NEAR(v[2], 12.0 / 13.0 * 0.2, 1e-15);
    // Where it stands itself, or as good as there: nowhere (Vec3.normalize: nearer than 1.0E-5F is Vec3.ZERO).
    server::pickup::throw_velocity({1.0, 64.0, -2.0}, {1.0, 64.0, -2.0}, {0.3, 0.3, 0.3}, v);
    EXPECT_TRUE(v[0] == 0.0 && v[1] == 0.0 && v[2] == 0.0);
    server::pickup::throw_velocity({0.0, 0.0, 0.0}, {0.0, 9e-6, 0.0}, {0.3, 0.3, 0.3}, v);
    EXPECT_EQ(v[1], 0.0);
    server::pickup::throw_velocity({0.0, 0.0, 0.0}, {0.0, 2e-5, 0.0}, {0.3, 0.3, 0.3}, v);
    EXPECT_NEAR(v[1], 0.3, 1e-15);
}
