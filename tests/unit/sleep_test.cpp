// SPDX-License-Identifier: GPL-3.0-or-later
// SleepStatus (26.3): how many must sleep for a night to pass, and when everyone is told. The
// numbers are what the methods' bytecode says of them (sleepersNeeded, areEnoughSleeping,
// areEnoughDeepSleeping, update; ServerLevel.canSleepThroughNights), worked out by hand.
#include <gtest/gtest.h>

#include "server/blocks/sleep.hpp"

namespace {

using namespace server::sleep;

TEST(Sleep, AsManyAsTheRuleSaysOfThoseWhoAreThereRoundedUpAndOneAtLeast) {
    EXPECT_EQ(sleepers_needed({0, 0}, 100), 1);
    EXPECT_EQ(sleepers_needed({1, 0}, 100), 1);
    EXPECT_EQ(sleepers_needed({2, 0}, 100), 2);
    EXPECT_EQ(sleepers_needed({2, 0}, 50), 1);
    EXPECT_EQ(sleepers_needed({3, 0}, 50), 2);  // ceil(1.5)
    EXPECT_EQ(sleepers_needed({3, 0}, 34), 2);  // ceil(1.02)
    EXPECT_EQ(sleepers_needed({3, 0}, 33), 1);  // ceil(0.99)
    EXPECT_EQ(sleepers_needed({7, 0}, 0), 1);
    EXPECT_EQ(sleepers_needed({500, 0}, 1), 5);
    EXPECT_EQ(sleepers_needed({2, 0}, 101), 3);  // ceil(2.02): more than there are
    // "activePlayers * percentage" is an int's product, and wraps as one: 3 * 2^31-1 is 2^31-3.
    EXPECT_EQ(sleepers_needed({3, 0}, 2147483647), 21474836);  // (float) 2147483645 / 100.0f
    // ...and one that wraps to less than nothing asks for one.
    EXPECT_EQ(sleepers_needed({2, 0}, 2147483647), 1);  // -2
}

TEST(Sleep, EnoughSleepAndEnoughOfThemDeeply) {
    const Status two_of_four{4, 2};
    EXPECT_TRUE(enough_sleeping(two_of_four, 50));
    EXPECT_FALSE(enough_sleeping(two_of_four, 51));
    EXPECT_TRUE(enough_deep_sleeping(two_of_four, 50, 2));
    EXPECT_FALSE(enough_deep_sleeping(two_of_four, 50, 1));
    EXPECT_FALSE(enough_sleeping({0, 0}, 0)) << "nobody sleeps: one is needed at least";
    EXPECT_TRUE(enough_sleeping({1, 1}, 0));
}

TEST(Sleep, EveryoneIsToldWhenACountChangesWhileSomebodySleepsOrSlept) {
    Status s;
    EXPECT_FALSE(update(s, 1, 0)) << "somebody came, nobody sleeps";
    EXPECT_FALSE(update(s, 2, 0));
    EXPECT_TRUE(update(s, 2, 1)) << "one lies down";
    EXPECT_FALSE(update(s, 2, 1)) << "nothing changed";
    EXPECT_TRUE(update(s, 3, 1)) << "another came while one sleeps";
    EXPECT_TRUE(update(s, 3, 0)) << "the sleeper rose: somebody slept";
    EXPECT_FALSE(update(s, 2, 0)) << "nobody sleeps, nobody slept";
    EXPECT_EQ(s.active, 2);
    EXPECT_EQ(s.sleeping, 0);
}

TEST(Sleep, ARuleOfMoreThanEveryoneLetsNoNightPass) {
    EXPECT_TRUE(can_sleep_through_nights(0));
    EXPECT_TRUE(can_sleep_through_nights(100));
    EXPECT_FALSE(can_sleep_through_nights(101));
}

}  // namespace
