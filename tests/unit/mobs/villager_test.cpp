// SPDX-License-Identifier: GPL-3.0-or-later
// What a villager has heard of whom (server/mobs/gossips.hpp), what its trades ask and mind, and the eight stacks it carries
// (item/container.hpp). The numbers are GossipType's, GossipContainer's and VillagerProfession's, read from the 26.3 jar: a
// kind's weight, the most there is of it, what it loses in a day and in the telling -
//   major_negative -5 100 10 10, minor_negative -1 200 20 20, minor_positive 1 25 1 5, major_positive 5 20 0 20, trading 1 25
//   2 20.
#include <gtest/gtest.h>

#include <climits>

#include "item/codec.hpp"
#include "item/container.hpp"
#include "proto/wire.hpp"
#include "server/mobs/gossips.hpp"
#include "server/mobs/villager.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using server::Gossips;
namespace v = proto::gen::mobs::villager;
namespace it = proto::gen::item;
namespace job = proto::gen::villager_profession;

constexpr Uuid kAlex{1, 2}, kSteve{3, 4}, kEfe{5, 6};

// The value it has of one kind, nought for none.
i32 of(const Gossips& g, const Uuid& who, u32 kind) {
    for (const Gossips::Entry& e : g.entries())
        if (e.of == who) return e.value[kind];
    return 0;
}

TEST(Gossips, WhatSomebodyDidWeighs) {
    Gossips g;
    EXPECT_EQ(g.reputation(kAlex), 0);
    g.add(kAlex, v::kGossipMajorPositive, 20);  // cured: 20 of the one and 25 of the other
    g.add(kAlex, v::kGossipMinorPositive, 25);
    EXPECT_EQ(g.reputation(kAlex), 20 * 5 + 25);
    g.add(kSteve, v::kGossipMinorNegative, 25);  // hit once
    EXPECT_EQ(g.reputation(kSteve), -25);
    g.add(kSteve, v::kGossipMajorNegative, 25);  // and killed one before its eyes
    EXPECT_EQ(g.reputation(kSteve), -25 - 125);
    EXPECT_EQ(g.reputation(kAlex), 125) << "of the one it is nothing to the other";
    EXPECT_EQ(g.reputation(kEfe), 0);
}

TEST(Gossips, ThereIsAMostOfEachKind) {
    Gossips g;
    for (int i = 0; i < 2; ++i) g.add(kAlex, v::kGossipMajorPositive, 20), g.add(kAlex, v::kGossipMinorPositive, 25);
    EXPECT_EQ(g.reputation(kAlex), 125) << "cured twice is thanked once";
    for (int i = 0; i < 12; ++i) g.add(kAlex, v::kGossipTrading, 2);
    EXPECT_EQ(of(g, kAlex, v::kGossipTrading), 24);
    g.add(kAlex, v::kGossipTrading, 2);
    EXPECT_EQ(of(g, kAlex, v::kGossipTrading), 25);
    for (int i = 0; i < 9; ++i) g.add(kSteve, v::kGossipMinorNegative, 25);
    EXPECT_EQ(of(g, kSteve, v::kGossipMinorNegative), 200);
    for (int i = 0; i < 5; ++i) g.add(kSteve, v::kGossipMajorNegative, 25);
    EXPECT_EQ(g.reputation(kSteve), -200 - 500);
}

TEST(Gossips, WhatIsWorthLessThanTwoIsForgotten) {
    Gossips g;
    g.add(kAlex, v::kGossipTrading, 1);
    EXPECT_TRUE(g.empty()) << "one of anything is nothing, and nobody is kept of whom nothing is known";
    g.add(kAlex, v::kGossipTrading, 2);
    EXPECT_FALSE(g.empty());
    g.add(kAlex, v::kGossipTrading, -1);
    EXPECT_TRUE(g.empty());
}

TEST(Gossips, ADayFadesThem) {
    Gossips g;
    g.add(kAlex, v::kGossipMajorPositive, 20), g.add(kAlex, v::kGossipMinorPositive, 25);
    g.add(kSteve, v::kGossipMinorNegative, 25), g.add(kSteve, v::kGossipMajorNegative, 25);
    g.add(kEfe, v::kGossipTrading, 2);
    g.decay();
    EXPECT_EQ(of(g, kAlex, v::kGossipMajorPositive), 20) << "that one is remembered for ever";
    EXPECT_EQ(of(g, kAlex, v::kGossipMinorPositive), 24);
    EXPECT_EQ(of(g, kSteve, v::kGossipMinorNegative), 5);
    EXPECT_EQ(of(g, kSteve, v::kGossipMajorNegative), 15);
    EXPECT_EQ(g.entries().size(), 2u) << "a trade of yesterday is none";
    g.decay();
    EXPECT_EQ(of(g, kSteve, v::kGossipMinorNegative), 0);
    EXPECT_EQ(of(g, kSteve, v::kGossipMajorNegative), 5);
    for (int day = 2; day < 30; ++day) g.decay();
    ASSERT_EQ(g.entries().size(), 1u);
    EXPECT_EQ(g.reputation(kAlex), 100);
}

TEST(Gossips, WhatIsToldOnIsWorthLess) {
    Gossips from, to;
    from.add(kAlex, v::kGossipMajorPositive, 20);  // 20 less 20: told, and worth nothing to who hears it
    from.add(kAlex, v::kGossipMinorPositive, 25);
    from.add(kSteve, v::kGossipMinorNegative, 25);
    from.add(kSteve, v::kGossipMajorNegative, 25);
    to.add(kSteve, v::kGossipMajorNegative, 25);  // it knows of that more than it is told
    // Their weights in this order: Alex 25 and 100, Steve 125 and 25 (the kinds of each by GossipType's order) - 275 in all.
    u32 draws = 0;
    static constexpr u32 kChoice[Gossips::kMostTold] = {0, 24, 25, 124, 125, 249, 250, 274, 0, 0};
    const u32 told = to.transfer_from(from, Gossips::kMostTold, [&](u32 bound) {
        EXPECT_EQ(bound, 275u);
        return kChoice[draws++];
    });
    EXPECT_EQ(draws, Gossips::kMostTold);
    EXPECT_EQ(told, 4u) << "one that is drawn twice is one";
    EXPECT_EQ(of(to, kAlex, v::kGossipMajorPositive), 0);
    EXPECT_EQ(of(to, kAlex, v::kGossipMinorPositive), 20);
    EXPECT_EQ(of(to, kSteve, v::kGossipMinorNegative), 5);
    EXPECT_EQ(of(to, kSteve, v::kGossipMajorNegative), 25);
    EXPECT_EQ(from.reputation(kAlex), 125) << "who tells it knows it still";
}

TEST(Gossips, OnlyWhatIsDrawnIsTold) {
    Gossips from, to;
    from.add(kAlex, v::kGossipMinorPositive, 25);
    from.add(kSteve, v::kGossipMinorNegative, 200);
    EXPECT_EQ(to.transfer_from(from, Gossips::kMostTold, [](u32) { return 25u; }), 1u);
    EXPECT_EQ(to.reputation(kAlex), 0);
    EXPECT_EQ(to.reputation(kSteve), -180);
    Gossips nothing;
    EXPECT_EQ(to.transfer_from(nothing, Gossips::kMostTold, [](u32) { return ADD_FAILURE() << "nothing to draw from", 0u; }), 0u);
}

// A tag may say any number above nought (GossipEntry.CODEC: POSITIVE_INT).
TEST(Gossips, ATagsNumbersAreAnyNumber) {
    Gossips g;
    g.read({{kAlex, v::kGossipMinorNegative, 1000}});
    EXPECT_EQ(g.reputation(kAlex), -1000) << "nothing holds it to the most there is";
    g.add(kAlex, v::kGossipMinorNegative, 25);
    EXPECT_EQ(g.reputation(kAlex), -200) << "...before the next is added";
    g.read({{kSteve, v::kGossipMinorNegative, 0}, {kSteve, v::kGossipMinorNegative, -7}, {kSteve, Gossips::kKinds, 9}});
    EXPECT_TRUE(g.empty()) << "none of the three is a gossip, and what it had heard before is over";
    g.read({{kAlex, v::kGossipMajorNegative, INT_MAX}, {kSteve, v::kGossipMajorPositive, INT_MAX}});
    EXPECT_EQ(g.reputation(kSteve), INT_MAX - 4) << "2147483647 * 5, as an int of Java's goes round";
    Gossips to;
    EXPECT_EQ(to.transfer_from(g, Gossips::kMostTold, [](u32) { return 0u; }), 0u) << "a vanilla server stops at that draw";
    g.add(kSteve, v::kGossipMajorPositive, 20);
    EXPECT_EQ(of(g, kSteve, v::kGossipMajorPositive), 0) << "the sum went round, below two";
}

TEST(Gossips, ATagMayNameAHundredThousand) {
    // Backwards, and all of them once more: what is said last holds. (Each is looked for below: searched one by one, all
    // this would take many seconds.)
    constexpr u32 kMany = 100'000;
    const auto who = [](u32 i) { return Uuid{i / 7, i % 7}; };
    std::vector<Gossips::Said> said;
    for (i32 round = 1; round <= 2; ++round)
        for (u32 i = kMany; i-- > 0;) said.push_back({who(i), v::kGossipTrading, round * 10 + static_cast<i32>(i % 5)});
    said.push_back({who(38), v::kGossipMajorPositive, 4});
    Gossips g;
    g.read(said);
    ASSERT_EQ(g.entries().size(), kMany);
    u32 wrong = 0;
    for (u32 i = 0; i < kMany; ++i) wrong += g.reputation(who(i)) != 20 + static_cast<i32>(i % 5) + (i == 38 ? 5 * 4 : 0);
    EXPECT_EQ(wrong, 0u);
    EXPECT_EQ(g.reputation(who(kMany)), 0);
    // One more that it hears of has its place among them, and leaves it.
    const Uuid new_one{3, 9};
    g.add(new_one, v::kGossipTrading, 2);
    EXPECT_EQ(g.entries().size(), kMany + 1);
    EXPECT_EQ(g.reputation(new_one), 2);
    EXPECT_EQ(g.reputation(who(3 * 7 + 6)), 22) << "...and its neighbours theirs";
    EXPECT_EQ(g.reputation(who(4 * 7)), 23);
    g.add(new_one, v::kGossipTrading, -1);
    EXPECT_EQ(g.entries().size(), kMany);
}

// VillagerProfession.bootstrap
TEST(Villager, WhatATradeAsksAndMinds) {
    ASSERT_EQ(std::size(v::kProfessions), std::size_t{job::kCount});
    for (u32 p = 0; p < job::kCount; ++p) {
        const v::Profession& of = v::kProfessions[p];
        EXPECT_EQ(of.ask_count, p == job::kFarmer ? 4 : 0) << job::kNames[p];
        EXPECT_EQ(of.mind_count, p == job::kFarmer ? 1 : 0) << job::kNames[p];
        EXPECT_EQ(of.work_sound == proto::gen::mobs::kNoSound, p == job::kNone || p == job::kNitwit) << job::kNames[p];
    }
    const v::Profession& farmer = v::kProfessions[job::kFarmer];
    const std::vector<u32> asks(v::kAsks + farmer.asks, v::kAsks + farmer.asks + farmer.ask_count);
    EXPECT_EQ(asks, (std::vector<u32>{it::kWheat, it::kWheatSeeds, it::kBeetrootSeeds, it::kBoneMeal}));
    EXPECT_EQ(v::kProfessions[job::kLibrarian].work_sound, proto::gen::sound::kEntityVillagerWorkLibrarian);
}

TEST(Villager, WhatALevelTakes) {
    // NEXT_LEVEL_XP_THRESHOLDS: getMaxXpPerLevel(level) is the one behind it.
    static constexpr int kSteps[] = {0, 10, 70, 150, 250};
    EXPECT_TRUE(std::ranges::equal(v::kNextLevelXp, kSteps));
}

// VILLAGER_FOOD, as an item has it (reports/item_components), and as a stack says otherwise.
TEST(Villager, WhatFeedsOne) {
    item::load_defaults();
    const auto nutrition = [](const item::ItemStack& s) {
        const item::Patches::Found f = item::effective(s, proto::gen::component::kVillagerFood);
        if (f.state != item::Patches::State::kSet) return 0u;
        proto::Reader r(f.value.data(), f.value.size());
        return r.varint();
    };
    EXPECT_EQ(nutrition(item::ItemStack(it::kBread, 1)), 4u);
    for (const u32 crop : {it::kPotato, it::kCarrot, it::kBeetroot}) EXPECT_EQ(nutrition(item::ItemStack(crop, 1)), 1u) << crop;
    for (const u32 other : {it::kWheat, it::kWheatSeeds, it::kBoneMeal, it::kApple})
        EXPECT_EQ(nutrition(item::ItemStack(other, 1)), 0u) << other;
}

TEST(Villager, EightStacks) {
    item::ItemStack has[8];
    has[1] = item::ItemStack(it::kWheat, 5), has[3] = item::ItemStack(it::kBread, 2), has[6] = item::ItemStack(it::kWheat, 4);
    EXPECT_EQ(item::count_of(has, it::kWheat), 9);
    EXPECT_EQ(item::count_of(has, it::kBoneMeal), 0);
    static constexpr unsigned short kWants[] = {it::kBoneMeal, it::kBread}, kOther[] = {it::kBoneMeal};
    EXPECT_TRUE(item::has_any_of(has, kWants));
    EXPECT_FALSE(item::has_any_of(has, kOther));
    // removeItemType goes from the last slot to the first.
    EXPECT_EQ(item::remove_type(has, it::kWheat, 6), 6u);
    EXPECT_TRUE(has[6].empty());
    EXPECT_EQ(has[1].count(), 3u);
    EXPECT_EQ(item::remove_type(has, it::kWheat, 6), 3u);
    EXPECT_EQ(item::count_of(has, it::kWheat), 0);
    EXPECT_EQ(has[3].count(), 2u);
}

// Villager.catchUpDemand is done in one step here; this is the method as the jar has it: "if (missedUpdates > 0) for (offer)
// offer.resetUses(); for (int i = 0; i < missedUpdates; i++) for (offer) offer.updateDemand()".
TEST(Villager, WhatItDidNotRestockIsAskedForLess) {
    for (const i32 missed : {INT32_MIN, -1, 0, 1, 2, 7}) {
        item::Offers offers(2);
        offers[0].max_uses = 16, offers[0].uses = 5, offers[0].demand = 3;
        offers[1].max_uses = 12, offers[1].uses = 12, offers[1].demand = INT32_MIN + 10;  // (it wraps, as Java's ints do)
        item::Offers as_vanilla = offers;
        for (item::Offer& o : as_vanilla) o.uses = missed > 0 ? 0 : o.uses;
        for (i32 i = 0; i < missed; ++i)
            for (item::Offer& o : as_vanilla) o.update_demand();
        server::Villagers::catch_up_demand(offers, missed);
        for (u32 i = 0; i < 2; ++i)
            EXPECT_TRUE(offers[i].uses == as_vanilla[i].uses && offers[i].demand == as_vanilla[i].demand)
                << missed << ": " << offers[i].uses << ", " << offers[i].demand << " / " << as_vanilla[i].demand;
    }
    // (A tag's `RestocksToday` may be any number: this one is two thousand million days' worth.)
    item::Offers one(1);
    one[0].max_uses = 3;
    server::Villagers::catch_up_demand(one, INT32_MAX);
    EXPECT_EQ(one[0].demand, java_sub(0, java_mul(INT32_MAX, 3)));
}

}  // namespace
