// SPDX-License-Identifier: GPL-3.0-or-later
// What the blocks of a blast drop, gathered (server/entities/gathered.hpp), beside vanilla's own loop written out: every stack
// there is asked about every drop (ServerExplosion.addOrAppendStack, StackCollector.tryMerge, ItemEntity.areMergable and merge,
// the 26.3 jar).
#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <vector>

#include "server/entities/gathered.hpp"

#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
using server::Gathered;
namespace it = proto::gen::item;

namespace {

struct Plain {
    std::vector<Gathered::Stack> all;
    void add(proto::BlockPos pos, ItemStack stack) {
        for (Gathered::Stack& c : all) {
            if (stack.count() + c.stack.count() > stack.max_stack() || !item::same_item_same_components(c.stack, stack)) continue;
            const i32 have = static_cast<i32>(c.stack.count()), more = static_cast<i32>(stack.count());
            const i32 moved = std::min(std::min(static_cast<i32>(c.stack.max_stack()), 16) - have, more);
            c.stack.set_count(static_cast<u32>(have + moved));
            stack.set_count(static_cast<u32>(more - moved));  // (moved may be below nought: then the drop grows)
            if (stack.empty()) return;
        }
        all.push_back({pos, stack});
    }
};

std::vector<u32> counts(Gathered& g) {
    std::vector<u32> out;
    for (const Gathered::Stack& s : g.all()) out.push_back(s.stack.count());
    return out;
}

}  // namespace

TEST(Gathered, StacksOfSixteenWhereTheFirstLay) {
    Gathered g;
    for (i32 i = 0; i < 20; ++i) g.add({i, 0, 0}, ItemStack(it::kDirt, 1));
    ASSERT_EQ(counts(g), (std::vector<u32>{16, 4}));
    EXPECT_EQ(g.all()[0].pos.x, 0);
    EXPECT_EQ(g.all()[1].pos.x, 16);
    g.clear();
    g.add({9, 0, 0}, ItemStack(it::kDirt, 2));
    ASSERT_EQ(counts(g), (std::vector<u32>{2}));
    EXPECT_EQ(g.all()[0].pos.x, 9);
}

TEST(Gathered, OfMoreThanSixteenNothingIsLost) {
    Gathered g;
    g.add({0, 0, 0}, ItemStack(it::kStick, 20));
    EXPECT_EQ(counts(g), (std::vector<u32>{20}));
    g.add({1, 0, 0}, ItemStack(it::kStick, 20));  // the first comes down to 16, and the second has 24
    EXPECT_EQ(counts(g), (std::vector<u32>{16, 24}));
    g.add({2, 0, 0}, ItemStack(it::kStick, 1));
    EXPECT_EQ(counts(g), (std::vector<u32>{16, 16, 9}));
    g.clear();  // (four blocks that drop twenty sticks each, blown up on a vanilla server: 2026-12-27)
    for (i32 i = 0; i < 4; ++i) g.add({i, 0, 0}, ItemStack(it::kStick, 20));
    EXPECT_EQ(counts(g), (std::vector<u32>{16, 16, 16, 32}));
}

TEST(Gathered, WhatDoesNotStackIsNotAskedAgain) {
    Gathered g;
    for (i32 i = 0; i < 100; ++i) g.add({i, 0, 0}, ItemStack(it::kWoodenSword, 1));
    EXPECT_EQ(g.all().size(), 100u);
    EXPECT_EQ(g.asked, 0u);
    for (i32 i = 0; i < 20000; ++i) g.add({i, 0, 0}, ItemStack(it::kDirt, 1));
    EXPECT_EQ(g.all().size(), 100u + 1250u);
    EXPECT_LE(g.asked, 20000u);
}

TEST(Gathered, AsVanillasLoop) {
    std::mt19937 random(26);
    const u32 kinds[] = {it::kDirt, it::kStick, it::kEgg, it::kWoodenSword, it::kCobblestone};
    for (u32 run = 0; run < 200; ++run) {
        Gathered ours;
        Plain plain;
        const u32 most = run % 2 ? 4 : 64;
        for (i32 i = 0; i < 150; ++i) {
            ItemStack stack(kinds[random() % std::size(kinds)], 1);
            stack.set_count(1 + random() % std::min(most, stack.max_stack()));
            plain.add({i, 0, 0}, stack);
            ours.add({i, 0, 0}, std::move(stack));
        }
        ASSERT_EQ(ours.all().size(), plain.all.size()) << run;
        for (usize i = 0; i < plain.all.size(); ++i) {
            ASSERT_EQ(ours.all()[i].pos.x, plain.all[i].pos.x) << run << " " << i;
            ASSERT_TRUE(item::matches(ours.all()[i].stack, plain.all[i].stack)) << run << " " << i;
        }
    }
}
