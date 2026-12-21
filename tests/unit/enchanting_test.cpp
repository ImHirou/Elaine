// SPDX-License-Identifier: GPL-3.0-or-later
// An enchanting table's offers against those a vanilla server made: server/blocks/enchanting.hpp.
//
// tests/unit/data/enchanting.bin is what tools/vanilla/container_probe.py recorded on a vanilla 26.3 server
// (`compare.py container_probe -k enchanting --keep <dir>`, then `container_probe.py emit-enchanting`): a bot whose
// seed had been drawn by that server - /data told it - laid an item on a table with so many bookshelves around it
// (the step names how many were set: more than fifteen count as fifteen), was shown the menu's numbers, and took an
// offer. A seed of nought - a player that is new - is held by the probe itself, whose two servers draw nothing for it.
//
// The file (little-endian; see `emit_enchanting` in the probe):
//   "ENCHVEC1"
//   u32 cases, then per case
//     i32 the seed, u16 the item, u8 the bookshelves set, u8 the offer taken
//     i32 x10 the menu's numbers as the item lay there (the three costs, the seed's slot - not read -, the three
//             enchantments shown and their levels)
//     u8 n, n x (u16 enchantment, u8 level)   what the offer gave, by enchantment
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

#include "item/stack.hpp"
#include "server/blocks/enchanting.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace {

namespace it = proto::gen::item;
namespace en = server::enchanting;

constexpr unsigned char kVectors[] = {
#embed "data/enchanting.bin"
};

struct Case {
    i32 seed;
    u16 item;
    u8 shelves, option;
    i32 numbers[10];
    std::vector<std::pair<u16, u8>> made;
};

std::vector<Case> cases() {
    const unsigned char* p = kVectors;
    const unsigned char* const end = kVectors + sizeof(kVectors);
    const auto get = [&](void* to, usize n) {
        if (p + n > end) std::abort();
        std::memcpy(to, p, n);
        p += n;
    };
    char magic[8];
    get(magic, 8);
    if (std::memcmp(magic, "ENCHVEC1", 8) != 0) std::abort();
    u32 n = 0;
    get(&n, 4);
    std::vector<Case> out(n);
    for (Case& c : out) {
        get(&c.seed, 4);
        get(&c.item, 2);
        get(&c.shelves, 1);
        get(&c.option, 1);
        get(c.numbers, sizeof(c.numbers));
        u8 k = 0;
        get(&k, 1);
        for (u32 i = 0; i < k; ++i) {
            u16 e = 0;
            u8 lv = 0;
            get(&e, 2);
            get(&lv, 1);
            c.made.emplace_back(e, lv);
        }
    }
    if (p != end) std::abort();
    return out;
}

}  // namespace

// What it was offered, item by item and shelf by shelf - the costs, and the enchantment each offer shows - and what
// the offer that was taken gave.
TEST(Enchanting, AsAVanillaServerOffered) {
    const std::vector<Case> all = cases();
    ASSERT_GE(all.size(), 16u);
    for (const Case& c : all) {
        const item::ItemStack stack(c.item, 1);
        i32 numbers[en::kNumbers] = {};
        en::offers(stack, c.seed, c.shelves, numbers);
        for (u32 i = 0; i < 3; ++i) {
            EXPECT_EQ(numbers[en::kCost + i], c.numbers[en::kCost + i])
                << "item " << c.item << " seed " << c.seed << " cost " << i;
            EXPECT_EQ(numbers[en::kClue + i], c.numbers[en::kClue + i])
                << "item " << c.item << " seed " << c.seed << " clue " << i;
            EXPECT_EQ(numbers[en::kClueLevel + i], c.numbers[en::kClueLevel + i])
                << "item " << c.item << " seed " << c.seed << " level " << i;
        }
        server::loot::Chosen chosen[server::loot::kMostChosen];
        const u32 n = en::enchantments_for(stack, c.seed, c.option, c.numbers[en::kCost + c.option], chosen);
        std::vector<std::pair<u16, u8>> made;
        for (u32 k = 0; k < n; ++k) made.emplace_back(chosen[k].enchantment, chosen[k].level);
        std::sort(made.begin(), made.end());
        EXPECT_EQ(made, c.made) << "item " << c.item << " seed " << c.seed << " offer " << static_cast<u32>(c.option);
    }
}

// A stack that may not be enchanted - nothing ENCHANTABLE, or enchanted already - is offered nothing, and draws
// nothing for it.
TEST(Enchanting, WhatMayNotBeEnchantedIsOfferedNothing) {
    i32 numbers[en::kNumbers];
    std::fill(std::begin(numbers), std::end(numbers), 7);
    en::offers(item::ItemStack(it::kStick, 1), 0, 15, numbers);
    for (u32 i = 0; i < 3; ++i) {
        EXPECT_EQ(numbers[en::kCost + i], 0);
        EXPECT_EQ(numbers[en::kClue + i], -1);
        EXPECT_EQ(numbers[en::kClueLevel + i], -1);
    }
    EXPECT_EQ(numbers[en::kSeed], 7) << "the seed's slot is the menu's";
    EXPECT_FALSE(en::is_enchantable(item::ItemStack(it::kEnchantedBook, 1)));
    EXPECT_TRUE(en::is_enchantable(item::ItemStack(it::kDiamondSword, 1)));
    EXPECT_TRUE(en::is_enchantable(item::ItemStack(it::kBook, 1)));
    EXPECT_EQ(en::enchantable_value(item::ItemStack(it::kGoldenHelmet, 1)), 25u);
    EXPECT_EQ(en::enchantable_value(item::ItemStack(it::kStick, 1)), 0u);
}

// EnchantingTableBlock.BOOKSHELF_OFFSETS: the 32 places two blocks out, on the table's level and the one above.
TEST(Enchanting, TheShelvesStandTwoBlocksOut) {
    const en::Offset* places = en::shelf_places();
    for (u32 i = 0; i < en::kShelfPlaces; ++i) {
        const en::Offset o = places[i];
        EXPECT_TRUE(o.x == 2 || o.x == -2 || o.z == 2 || o.z == -2) << i;
        EXPECT_TRUE(o.y == 0 || o.y == 1) << i;
        EXPECT_TRUE(o.x >= -2 && o.x <= 2 && o.z >= -2 && o.z <= 2) << i;
    }
    EXPECT_EQ(places[0].x, -2);
    EXPECT_EQ(places[0].y, 0);
    EXPECT_EQ(places[0].z, -2);
}
