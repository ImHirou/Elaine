// SPDX-License-Identifier: GPL-3.0-or-later
// Who waits when more is to be copied than a tick can carry (entity/purses.hpp).
#include "entity/purses.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <string>

#include "gtest/gtest.h"

namespace {

using entity::Purses;
constexpr u32 kSeats = 40;

// Purses, and somebody who tells everyone at once of whatever is owed: what was told, in order, and what it came to.
struct Till {
    Purses purses{kSeats};
    u32 viewers;
    std::vector<u64> told;
    i64 spent = 0;

    explicit Till(u32 n) : viewers(n) {}

    void owe(u32 purse, u64 what, u32 bytes) {
        known[what] = purses.owe(known.count(what) ? known[what] : Purses::kNobody,
                                 {what, Purses::kName, bytes, purse, purses.ground(0, 0, true)});
    }
    i64 cost(u32 bytes) const { return static_cast<i64>(Purses::framing(bytes) + static_cast<u64>(bytes) * viewers); }
    // What a loop of the game does, once: what was told, in order.
    std::vector<u64> tick() {
        settle();
        purses.next_tick();
        return told;
    }
    void settle() {
        told.clear();
        spent = 0;
        purses.settle([&](Purses::Debt& d, i64) {
            told.push_back(d.what);
            spent += cost(d.bytes);
            d.done = true;
            return cost(d.bytes);
        });
    }
    std::map<u64, u32> known;
};

using Told = std::vector<u64>;

TEST(Purses, OneThatIsEmptyHoldsUpItsOwnThingsAndNobodyElses) {
    Till t(10);
    // Player 1 changes half as much again as a purse holds, and then one small thing more.
    constexpr u32 kBytes = 60000;
    const i64 cost = t.cost(kBytes);
    const u32 kThings = static_cast<u32>(3 * Purses::kMost / (2 * cost)) + 1;
    for (u32 n = 0; n < kThings; ++n) t.owe(1, 100 + n, kBytes);
    t.owe(1, 1, 2000);
    usize told = 0;
    constexpr int kTicks = 24;
    for (int i = 0; i < kTicks; ++i) {
        for (const u64 what : t.tick()) EXPECT_EQ(what, 100 + told++);
        EXPECT_LE(t.spent, Purses::kOwed + cost);
    }
    EXPECT_GE(told, static_cast<usize>(Purses::kMost / cost));
    EXPECT_LE(told, static_cast<usize>((Purses::kMost + kTicks * Purses::kPerTick) / cost) + 1);
    ASSERT_LT(told, kThings);
    t.settle();
    EXPECT_FALSE(t.purses.pay(1, 1));  // nothing of it goes at once either
    t.purses.next_tick();

    // Whatever anybody else shows goes meanwhile, heavy or not - another player's, and what the ground answers for.
    const u32 ground = t.purses.ground(100, 7, false);
    ASSERT_GE(ground, kSeats);
    ASSERT_NE(ground, t.purses.ground(100, 7, true));
    t.owe(2, 2, kBytes);
    t.owe(ground, 3, kBytes);
    EXPECT_TRUE(t.purses.pay(2, 100000));
    const Told now = t.tick();
    EXPECT_EQ(std::count(now.begin(), now.end(), 2u), 1);
    EXPECT_EQ(std::count(now.begin(), now.end(), 3u), 1);
    // ...and what has waited goes, all of it, as the ticks make up for what was spent.
    int ticks = 0;
    for (; ticks < 1000 && t.purses.waiting(); ++ticks) t.tick();
    EXPECT_EQ(t.told.back(), 1u);
    EXPECT_LE(ticks, kThings * cost / Purses::kPerTick);
}

TEST(Purses, AThingIsOwedOnceAndKeepsItsPlace) {
    Till t(1);
    for (u64 what = 1; what <= 5; ++what) t.owe(3, what, 5000);
    t.owe(3, 2, 6000);  // it changed again
    EXPECT_EQ(t.tick(), (Told{1, 2, 3, 4, 5}));
    EXPECT_EQ(t.spent, 4 * t.cost(5000) + t.cost(6000));
    EXPECT_TRUE(t.tick().empty());
    // Somebody else changed it, who pays for it from then on: it goes behind what that one owes.
    t.owe(3, 1, 5000), t.owe(3, 2, 5000), t.owe(4, 3, 5000);
    t.owe(4, 1, 5000);
    EXPECT_EQ(t.tick(), (Told{2, 3, 1}));
    // What is gone is owed nobody.
    t.owe(3, 1, 5000), t.owe(3, 2, 5000), t.owe(3, 3, 5000);
    t.purses.forgive(t.known[2]);
    EXPECT_EQ(t.purses.find(t.known[2], 2, Purses::kName), nullptr);
    // What was one part of a thing is another now: it keeps its place, and is found as that. (A block entity's tag is another
    // thing, though it had the same number.)
    t.purses.becomes(t.known[1], Purses::kStack);
    EXPECT_NE(t.purses.find(t.known[1], 1, Purses::kStack), nullptr);
    EXPECT_EQ(t.purses.find(t.known[1], 1, Purses::kName), nullptr);
    EXPECT_EQ(t.purses.find(t.known[1], 1, Purses::kTag), nullptr);
    EXPECT_EQ(t.tick(), (Told{1, 3}));
}

// However many have something to show, a tick tells so much and no more; and they take turns.
TEST(Purses, ATickHasRoomForSoMuchOfAllOfThem) {
    Till t(100);
    constexpr u32 kEach = 40;
    for (u32 k = 0; k < kEach; ++k)
        for (u32 seat = 0; seat < kSeats; ++seat) t.owe(seat, seat * 1000 + k, 2000);
    const i64 each = t.cost(2000);
    std::map<u64, u32> of;  // how many of its things each has had told
    i64 sum = 0;
    int ticks = 0;
    for (; ticks < 1000 && t.purses.waiting(); ++ticks) {
        const Told told = t.tick();
        EXPECT_LE(t.spent, Purses::kOwed + each);
        sum += t.spent;
        for (const u64 what : told) EXPECT_EQ(what % 1000, of[what / 1000]++);  // each in its order
        u32 least = kEach, most = 0;
        for (u32 seat = 0; seat < kSeats; ++seat) least = std::min(least, of[seat]), most = std::max(most, of[seat]);
        EXPECT_LE(most - least, 2 * (Purses::kTurn / each + 1));  // nobody is far ahead of anybody
    }
    EXPECT_EQ(sum, each * kEach * kSeats);
    EXPECT_LE(ticks, sum / Purses::kOwed + 1);  // (and no less than that)

    // What is small and goes at once has a bound of its own.
    i64 at_once = 0;
    for (u32 k = 0; k < 10000; ++k)
        if (t.purses.pay(k % kSeats, 1000)) at_once += 1000;
    EXPECT_LE(at_once, Purses::kAtOnce);
    EXPECT_GT(at_once, Purses::kAtOnce - 1000);
    EXPECT_FALSE(t.purses.pay(0, Purses::kAtOnce + 1));  // (never, however much the purse holds)
    t.purses.next_tick();
    EXPECT_TRUE(t.purses.pay(0, 1000));
}

// A telling that is several ticks' worth by itself: such things wait for each other, and each has a tick of its own. What is not
// waits for that one tick at the most - of the same purse too, which has something to show every tick, behind two of them.
TEST(Purses, WhatIsBigIsWaitedForByWhatIsBig) {
    Till t(1);
    const u32 big = 1u << 20;
    t.owe(1, 1, big), t.owe(1, 2, big), t.owe(2, 3, big);
    constexpr u64 kSmall = 100;
    constexpr int kTicks = 12;
    std::map<u64, int> when;
    for (int tick = 0; tick < kTicks; ++tick) {
        t.owe(1, kSmall + static_cast<u64>(tick), 3000);
        const Told told = t.tick();
        for (const u64 what : told) when[what] = tick;
        if (told.front() < kSmall) {
            EXPECT_EQ(told.size(), 1u) << tick;
        }
        EXPECT_LE(t.spent, std::max(Purses::kOwed + t.cost(3000), t.cost(big)));
    }
    // (Of two purses in turn: the second one of the first is the last.)
    const int apart = static_cast<int>(t.cost(big) / Purses::kBig);
    EXPECT_EQ(when.at(1), 0);
    EXPECT_EQ(when.at(3), apart);
    EXPECT_EQ(when.at(2), 2 * apart);
    for (int tick = 0; tick < kTicks; ++tick) {
        EXPECT_EQ(when.at(kSmall + static_cast<u64>(tick)) - tick, tick % apart == 0 ? 1 : 0) << tick;
    }
    EXPECT_FALSE(t.purses.waiting());
}

// To find that nobody looks at a thing any more costs next to nothing, but not nothing: a tick goes through so many of those.
TEST(Purses, WhatNobodySeesAnyMoreIsSoonDoneWith) {
    Purses purses(kSeats);
    constexpr u32 kThings = 40000;
    for (u32 what = 0; what < kThings; ++what)
        purses.owe(Purses::kNobody, {what, Purses::kTag, 200, 1, purses.ground(0, 0, true)});
    u32 visits = 0, ticks = 0;
    for (; purses.waiting() && ticks < 100; ++ticks) {
        const u32 before = visits;
        purses.settle([&](Purses::Debt& d, i64) {
            ++visits;
            d.done = true;
            return i64{0};
        });
        purses.next_tick();
        EXPECT_LE(visits - before, Purses::kOwed / Purses::kVisit);
    }
    EXPECT_EQ(visits, kThings);
    EXPECT_EQ(ticks, kThings / (Purses::kOwed / Purses::kVisit) + 1);
}

// Who leaves is not waited for: what its purse could not pay the ground does, out of the purse for what is heavy - so what
// happens there by itself waits for none of it -, and whoever has the seat next begins afresh.
TEST(Purses, WhoLeavesOwesNothing) {
    Till t(10);
    const u64 kThings = static_cast<u64>(2 * Purses::kMost / t.cost(60000)) + 10, kNew = 1000;
    for (u64 what = 1; what <= kThings; ++what) t.owe(1, what, 60000);
    usize before = 0;
    for (int i = 0; i < 100 && !t.tick().empty(); ++i) before += t.told.size();
    EXPECT_TRUE(t.told.empty());  // (the purse is)
    t.purses.close(1);
    t.purses.open(1);
    t.owe(1, kNew, 60000);
    const Told now = t.tick();
    EXPECT_EQ(std::count(now.begin(), now.end(), kNew), 1);
    EXPECT_GT(now.size(), 1u);
    usize after = now.size();
    int ticks = 0;
    for (; ticks < 1000 && t.purses.waiting(); ++ticks) {
        EXPECT_TRUE(t.purses.pay(t.purses.ground(0, 0, false), 1000)) << ticks;
        after += t.tick().size();
    }
    EXPECT_EQ(before + after, kThings + 1);  // each once, whoever paid
    EXPECT_GT(ticks, 6);                     // (which was more than that purse held)
}

// Where there is not enough for everyone who looks, they are told one after the other, each once; and again, all of them, of what
// has changed meanwhile.
TEST(Purses, EveryoneIsToldOnce) {
    constexpr u32 kViewers = 30;
    Purses purses(kSeats);
    std::vector<std::unique_ptr<base::ByteBuf>> bufs;
    std::vector<base::ByteBuf*> outs;
    std::vector<u32> rows, seat_of;
    for (u32 w = 0; w < kViewers; ++w) {
        bufs.push_back(std::make_unique<base::ByteBuf>(64));
        outs.push_back(bufs.back().get());
        rows.push_back(w);
        seat_of.push_back((w * 7 + 3) % kSeats);  // (a row is no seat)
    }
    std::vector<u8> packet(100000, u8{1});
    const auto tick = [&] {
        purses.settle([&](Purses::Debt& d, i64 most) {
            const std::span<const u8> packets = d.framed.empty() ? std::span<const u8>(packet) : std::span<const u8>(d.framed);
            return purses.hand_out(d, rows, seat_of.data(), packets, most, outs.data());
        });
        purses.next_tick();
    };
    const auto copies = [&](u32 w) { return outs[w]->len / packet.size(); };
    const auto sum = [&] {
        usize n = 0;
        for (u32 w = 0; w < kViewers; ++w) n += copies(w);
        return n;
    };
    const Purses::Owed thing{42, Purses::kName, 100000, 5, purses.ground(0, 0, true)};
    u32 id = purses.owe(Purses::kNobody, thing);
    tick();
    EXPECT_GE(sum(), 1u);
    EXPECT_LE(sum(), static_cast<usize>(Purses::kBig) / packet.size() + 4);
    for (int i = 0; i < 100 && purses.waiting(); ++i) tick();
    for (u32 w = 0; w < kViewers; ++w) EXPECT_EQ(copies(w), 1u) << w;

    // One who comes to see it is told alone.
    id = purses.owe(id, thing, seat_of[4]);
    for (int i = 0; i < 100 && purses.waiting(); ++i) tick();
    for (u32 w = 0; w < kViewers; ++w) EXPECT_EQ(copies(w), w == 4 ? 2u : 1u) << w;

    // It changes when half of them have been told: all are told what it is now, and nobody is left with what it was.
    id = purses.owe(id, thing);
    tick();
    EXPECT_GT(sum(), kViewers + 1u);
    EXPECT_LT(sum(), 2 * kViewers + 1u);
    std::fill(packet.begin(), packet.end(), u8{2});
    EXPECT_EQ(purses.owe(id, thing), id);
    for (int i = 0; i < 100 && purses.waiting(); ++i) tick();
    for (u32 w = 0; w < kViewers; ++w) EXPECT_EQ(outs[w]->data[outs[w]->len - 1], 2) << w;

    // Of one that changes with every tick everyone is told now and then, though never all of them at once.
    std::vector<usize> times(kViewers);
    for (int i = 0; i < 200; ++i) {
        id = purses.owe(id, thing);
        for (u32 w = 0; w < kViewers; ++w) outs[w]->clear();
        tick();
        for (u32 w = 0; w < kViewers; ++w) times[w] += copies(w);
    }
    for (u32 w = 0; w < kViewers; ++w) EXPECT_GE(times[w], 5u) << w;
}

}  // namespace
