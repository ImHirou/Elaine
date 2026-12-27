// SPDX-License-Identifier: GPL-3.0-or-later
// What the call sites of mobs go by that is a table: the items that count as a fish that was caught (FishingHook.retrieve:
// "itemStack.is(ItemTags.FISHES)"), which is the table of what a dolphin is fed. Read from data/minecraft/tags/item/fishes.json
// of the 26.3 jar.
#include <gtest/gtest.h>

#include "../members.hpp"
#include "base/among.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP

namespace item = proto::gen::item;

TEST(SitesMobs, WhatCountsAsAFish) {
    for (const u32 fish :
         {item::kCod, item::kCookedCod, item::kSalmon, item::kCookedSalmon, item::kPufferfish, item::kTropicalFish})
        EXPECT_TRUE(base::among(proto::gen::mobs::dolphin::kFishes, fish)) << fish;
    EXPECT_EQ(members_of(proto::gen::mobs::dolphin::kFishes).size(), 6u);
    // What else the table gameplay/fishing gives, and what only sounds like one.
    for (const u32 none : {item::kInkSac, item::kLilyPad, item::kNautilusShell, item::kCodBucket, item::kFishingRod, item::kAir})
        EXPECT_FALSE(base::among(proto::gen::mobs::dolphin::kFishes, none)) << none;
}
