// SPDX-License-Identifier: GPL-3.0-or-later
// What `/schedule` puts off (server/packs/timers.hpp), after TimerQueue.
#include "server/packs/timers.hpp"

#include <gtest/gtest.h>

using server::ScheduledFunction;
using server::TimerQueue;

namespace {
ScheduledFunction one(const char* name, i64 due) { return {due, name, name, false}; }
std::vector<std::string> taken(TimerQueue& q, i64 now) {
    std::vector<std::string> out;
    for (ScheduledFunction f; q.take(now, f);) out.push_back(f.name + "@" + std::to_string(f.due));
    return out;
}
using Names = std::vector<std::string>;
}  // namespace

TEST(TimerQueue, WhatIsDueComesInItsOrder) {
    TimerQueue q;
    EXPECT_FALSE(q.due(1'000'000));
    q.schedule(one("late", 20), true);
    q.schedule(one("second", 10), true);
    q.schedule(one("first", 9), true);
    q.schedule(one("third", 10), true);  // at one time: the one that was put off first
    EXPECT_FALSE(q.due(8));
    EXPECT_EQ(q.now(), 8);
    EXPECT_TRUE(q.due(10));
    EXPECT_EQ(taken(q, 10), (Names{"first@9", "second@10", "third@10"}));
    EXPECT_FALSE(q.due(19));
    EXPECT_TRUE(q.due(20));
}

TEST(TimerQueue, ReplaceTakesTheOthersOfThatNameAway) {
    TimerQueue q;
    q.schedule(one("a", 5), false);
    q.schedule(one("a", 6), false);
    q.schedule(one("a", 6), false);  // there already
    q.schedule(one("b", 7), true);
    EXPECT_EQ(q.all().size(), 3u);
    q.schedule(one("a", 9), true);
    EXPECT_EQ(taken(q, 100), (Names{"b@7", "a@9"}));
}

TEST(TimerQueue, ClearingSaysHowManyThereWere) {
    TimerQueue q;
    for (const i64 at : {5, 6, 7}) q.schedule(one("a", at), false);
    q.schedule(one("b", 4), false);
    EXPECT_EQ(q.names(), (Names{"a", "b"}));
    EXPECT_EQ(q.remove("a"), 3u);
    EXPECT_EQ(q.remove("a"), 0u);
    EXPECT_TRUE(q.due(4));
    EXPECT_EQ(q.remove("b"), 1u);
    EXPECT_FALSE(q.due(1'000'000));
}

TEST(TimerQueue, ItIsKeptAndComesBackInItsOrder) {
    TimerQueue q;
    q.schedule(one("b", 10), false);
    q.schedule({10, "#x:tag", "x:tag", true}, false);
    q.schedule(one("a", 5), false);
    const std::vector<ScheduledFunction> kept = q.all();
    TimerQueue again;
    again.load(kept, 7);
    EXPECT_EQ(again.now(), 7);
    EXPECT_EQ(again.all(), kept);
    EXPECT_TRUE(again.due(7));  // what was due while nobody ran it is due now
    EXPECT_EQ(taken(again, 10), (Names{"a@5", "b@10", "#x:tag@10"}));
}

// As many as are kept, each found by its name and its time and not by a walk past all of them; one more is refused.
TEST(TimerQueue, ThereIsAnEndToHowManyThereAre) {
    std::vector<ScheduledFunction> kept;
    for (usize i = 0; i < TimerQueue::kMost + 1; ++i)
        kept.push_back({static_cast<i64>(i / 4), "x:f" + std::to_string(i % 4), "x:f", false});
    TimerQueue q;
    q.load(kept, 0);
    EXPECT_EQ(q.all().size(), TimerQueue::kMost);
    EXPECT_FALSE(q.schedule(one("more", 5), false));
    EXPECT_TRUE(q.schedule(one("x:f1", 5), false));  // (there already)
    EXPECT_EQ(q.names().size(), 4u);
    EXPECT_EQ(q.remove("x:f1"), TimerQueue::kMost / 4);
    EXPECT_TRUE(q.schedule(one("more", 5), false));
    // ...and to how much their names are.
    TimerQueue wide;
    const std::string long_name(1 << 20, 'x');
    u32 count = 0;
    while (count < 1000 && wide.schedule({count, long_name, long_name, false}, false)) ++count;
    EXPECT_LE(count, TimerQueue::kMostBytes >> 21);
    EXPECT_TRUE(wide.schedule({5000, long_name, long_name, false}, true));  // (in the place of all of them)
    EXPECT_EQ(wide.all().size(), 1u);
}
