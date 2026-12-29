// SPDX-License-Identifier: GPL-3.0-or-later
// How a line is carried out (docs/conventions/command-execution.md): the floor, by which one game has the others stand still for
// what it does (server/floor.hpp), on threads that want one another at once.
#include <gtest/gtest.h>

#include <atomic>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#include "base/clock.hpp"
#include "server/commands/command.hpp"
#include "server/mail.hpp"

using namespace server;

namespace {

constexpr u32 kGames = 3;

// What is one game's: plain numbers, which its own thread alone may touch.
struct Land {
    std::thread::id owner;
    u64 touched = 0;
    FloorEnd* end = nullptr;
};

// What one game has another do: to touch what it has - and to have a third, or the first, do so in turn.
struct Touch {
    std::vector<u32> path;  // whose land, the next at the end
    u32 done = 0, foreign = 0, missed = 0;
};
void touch(void* there, void* what) {
    Land& land = *static_cast<Land*>(there);
    Touch& t = *static_cast<Touch*>(what);
    t.foreign += land.owner != std::this_thread::get_id();
    ++land.touched;
    ++t.done;
    if (t.path.empty()) return;
    const u32 next = t.path.back();
    t.path.pop_back();
    if (land.end->reach(next))
        land.end->call(next, touch, &t);
    else
        ++t.missed;
}

void sleep_for_us(u64 us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }

}  // namespace

// Three games whose loops do nothing but want one another, and one of them stops in the middle of it: every run has the others
// for itself, what is called is done over there and by nobody else, and all of them come to their ends.
TEST(Floor, ThreeThatWantEachOtherComeToTheirEnd) {
    Mail mail(kGames + 1);
    int runs_at_once = 0;  // (written under the floor alone: a sanitizer sees one that is not)
    u64 runs[kGames + 1] = {}, calls[kGames + 1] = {}, wrong[kGames + 1] = {}, touches[kGames + 1] = {};
    Land lands[kGames + 1];
    std::vector<std::thread> games;
    for (u32 me = 1; me <= kGames; ++me) {
        games.emplace_back([&, me] {
            Land& land = lands[me];
            land.owner = std::this_thread::get_id();
            FloorEnd end(mail, me, &land, nullptr);
            land.end = &end;
            std::mt19937 draw(me);
            base::Bell& bell = mail.bell(me);
            const u32 loops = me == kGames ? 1500 : 4000;
            for (u32 loop = 0; loop < loops; ++loop) {
                mail.box(me).looped();
                if (end.asked()) end.listen();
                if (draw() % 3 == 0) {
                    bool alone = false;
                    for (u32 line = draw() % 4; line-- > 0;) {
                        const u32 other = (me + draw() % (kGames - 1)) % kGames + 1;
                        if (!end.reach(other)) continue;
                        if (!alone) wrong[me] += runs_at_once++ != 0, alone = true;
                        Touch t;
                        for (u32 deep = draw() % 4; deep-- > 0;) t.path.push_back(draw() % kGames + 1);
                        end.call(other, touch, &t);
                        wrong[me] += t.foreign + !t.path.empty() * !t.missed;
                        touches[me] += t.done;
                        ++calls[me];
                    }
                    if (alone) --runs_at_once;
                    runs[me] += alone;
                    end.let_go();
                    wrong[me] += end.has();
                }
                const u32 seen = bell.seen();
                if (loop % 16 == 0) end.wait(seen, base::now_ns() + 50'000, true);
            }
            end.leave();
        });
    }
    for (std::thread& t : games) t.join();
    u64 asked = 0, touched = 0;
    for (u32 me = 1; me <= kGames; ++me) {
        EXPECT_EQ(wrong[me], 0u) << "game " << me;
        EXPECT_GT(runs[me], 100u) << "game " << me;
        EXPECT_GT(calls[me], runs[me]);
        EXPECT_EQ(mail.floor().state(me), Floor::kGone);
        asked += touches[me], touched += lands[me].touched;
    }
    EXPECT_EQ(asked, touched);
    EXPECT_EQ(mail.floor().holder(), 0u);
}

// One that waits for the floor is asked by the one that has it, and does what it is told where it waits.
TEST(Floor, WhoeverWaitsForItListens) {
    Mail mail(kGames + 1);
    std::atomic<u32> step{0};
    Land lands[kGames + 1];
    std::thread third([&] {  // one that is only ever asked
        FloorEnd end(mail, 3, &lands[3], nullptr);
        lands[3].owner = std::this_thread::get_id(), lands[3].end = &end;
        while (step.load() < 9) end.wait(mail.bell(3).seen(), base::now_ns() + 200'000, true);
        end.leave();
    });
    std::thread second([&] {
        FloorEnd end(mail, 2, &lands[2], nullptr);
        lands[2].owner = std::this_thread::get_id(), lands[2].end = &end;
        while (step.load() == 0) std::this_thread::yield();
        step = 2;
        EXPECT_TRUE(end.reach(3));  // (the first has it: this waits, and is asked meanwhile)
        EXPECT_EQ(step.load(), 3u);
        EXPECT_EQ(lands[2].touched, 1u);
        Touch t;
        end.call(3, touch, &t);
        EXPECT_EQ(t.done, 1u);
        end.let_go();
        end.leave();
    });
    FloorEnd end(mail, 1, &lands[1], nullptr);
    lands[1].owner = std::this_thread::get_id(), lands[1].end = &end;
    ASSERT_TRUE(end.reach(3));
    step = 1;
    while (step.load() == 1) std::this_thread::yield();
    sleep_for_us(2000);  // (as a rule it has come as far as to wait by now; it comes to the same where it has not)
    ASSERT_TRUE(end.reach(2));
    Touch t;
    end.call(2, touch, &t);
    EXPECT_EQ(t.done, 1u);
    EXPECT_EQ(t.foreign, 0u);
    step = 3;
    end.let_go();
    second.join();
    step = 9;
    third.join();
}

// One that hangs is given up, and asked again only when it has moved; one that left is not waited for at all.
TEST(Floor, OneThatHangsIsGivenUpAndOneThatLeftIsNotAsked) {
    Mail mail(kGames + 1);
    Land here;
    FloorEnd end(mail, 1, &here, nullptr);
    constexpr u64 kPatience = 30'000'000;
    const u64 began = base::now_ns();
    EXPECT_FALSE(end.reach(2, kPatience));
    const u64 gave_up = base::now_ns();
    EXPECT_GE(gave_up - began, kPatience);
    EXPECT_EQ(mail.floor().state(2), Floor::kBusy);  // (nothing is asked of it any more: it may come to a safe place now)
    EXPECT_TRUE(end.has());                          // ...and the run goes on, with whom it reaches
    for (u32 i = 0; i < 1000; ++i) EXPECT_FALSE(end.reach(2, kPatience));
    end.let_go();
    EXPECT_TRUE(end.had());  // (what it asked of the others may need a loop of theirs)
    EXPECT_FALSE(end.had());
    // It ticks again: it is asked again.
    mail.box(2).looped();
    std::thread second([&] {
        Land there;
        there.owner = std::this_thread::get_id();
        FloorEnd its(mail, 2, &there, nullptr);
        there.end = &its;
        while (there.touched == 0) its.wait(mail.bell(2).seen(), base::now_ns() + 200'000, true);
        its.leave();
    });
    ASSERT_TRUE(end.reach(2));
    Touch t;
    end.call(2, touch, &t);
    EXPECT_EQ(t.done, 1u);
    end.let_go();
    second.join();
    EXPECT_FALSE(end.reach(2));
    EXPECT_FALSE(end.has());  // (for one that is gone nobody takes the floor)
    EXPECT_TRUE(end.had());   // (from before)
    EXPECT_FALSE(end.reach(0));
    EXPECT_FALSE(end.reach(kGames + 1));
}

// Two are asked at once, and waited for together: one that hangs costs no more than its patience, and nobody else stands for it
// longer than that. And what a game stood still for is known, so that it takes nobody for hanging who could not have looped.
TEST(Floor, SeveralAreAskedAtOnce) {
    Mail mail(kGames + 1);
    Land here;
    FloorEnd end(mail, 1, &here, nullptr);
    std::atomic<bool> over{false};
    u64 stood = 0;
    std::thread second([&] {
        Land there;
        there.owner = std::this_thread::get_id();
        FloorEnd its(mail, 2, &there, nullptr);
        there.end = &its;
        while (!over.load()) its.wait(mail.bell(2).seen(), base::now_ns() + 200'000, true);
        stood = its.stood();
        its.leave();
    });
    constexpr u32 kSecond = 1u << 2, kThird = 1u << 3;
    EXPECT_EQ(end.stood(), 0u);
    const u64 began = base::now_ns();
    EXPECT_EQ(end.reach_all(kSecond | kThird, kThird), kSecond);  // (the third hangs, and is known to)
    const u64 took = base::now_ns() - began;
    EXPECT_GE(took, FloorEnd::kMomentNs);
    Touch t;
    end.call(2, touch, &t);
    EXPECT_EQ(t.done, 1u);
    EXPECT_EQ(end.reach_all(kSecond | kThird), kSecond);  // (given up: nobody waits for it again)
    end.let_go();
    EXPECT_GE(end.stood(), took);
    EXPECT_EQ(end.stood(), 0u);
    over = true;
    second.join();
    EXPECT_GE(stood, FloorEnd::kMomentNs / 2);  // (it stood for as long, but for how late it came)
}

// All stand by for one of them (FloorEnd::have_all_stand_by): a line that is under way ends as ever, and is answered by whoever
// stands by already and by the one that waits for them. What is left to one of them meanwhile it sees to first as it goes on:
// before it answers whoever asks for it next.
TEST(Floor, AllStandByInTheMiddleOfNothing) {
    struct There {
        u32 left = 0, seen_to = 0;
    };
    const auto see_to = [](void* g) {
        There& there = *static_cast<There*>(g);
        there.seen_to += std::exchange(there.left, 0u);
    };
    const auto leave = [](void* g, void*) { ++static_cast<There*>(g)->left; };
    const auto look = [](void* g, void* what) { *static_cast<There*>(what) = *static_cast<const There*>(g); };
    Mail mail(kGames + 1);
    std::atomic<u32> step{0};
    std::thread second([&] {
        There there;
        FloorEnd its(mail, 2, &there, nullptr, see_to);
        while (step.load() < 9) its.wait(mail.bell(2).seen(), base::now_ns() + 200'000, true);
        its.leave();
    });
    std::thread third([&] {
        FloorEnd its(mail, 3, nullptr, nullptr);
        There there;
        EXPECT_TRUE(its.reach(2));  // a line of its own is under way
        step = 1;
        while (mail.floor().all() == 0) std::this_thread::yield();
        sleep_for_us(2000);
        EXPECT_FALSE(mail.floor().stands_by(3));  // (it is waited for)
        EXPECT_FALSE(its.asked());                // (nothing asks it to stand in the middle of a line)
        EXPECT_TRUE(its.reach(1));
        its.call(1, leave, nullptr);
        its.call(2, look, &there);
        EXPECT_EQ(there.left + there.seen_to, 0u);
        its.let_go();
        EXPECT_TRUE(its.asked());
        while (step.load() < 2) its.wait(mail.bell(3).seen(), base::now_ns() + 200'000, true);
        EXPECT_TRUE(its.reach(2));
        its.call(2, look, &there);
        EXPECT_EQ(there.left, 0u);
        EXPECT_EQ(there.seen_to, 1u);
        its.let_go();
        step = 9;
        its.leave();
    });
    There mine;
    FloorEnd end(mail, 1, &mine, nullptr);
    while (step.load() < 1) std::this_thread::yield();
    constexpr u32 kBoth = 1u << 2 | 1u << 3;
    ASSERT_EQ(end.have_all_stand_by(kBoth, base::now_ns() + 20 * base::kNsPerSec), 0u);
    EXPECT_EQ(mine.left, 1u);  // (asked by that line, as it waited)
    EXPECT_FALSE(end.has());
    EXPECT_TRUE(mail.floor().stands_by(2));
    EXPECT_TRUE(mail.floor().stands_by(3));
    ASSERT_TRUE(end.reach(2));
    end.call(2, leave, nullptr);
    end.let_go();
    step = 2;
    end.let_all_go_on();
    EXPECT_GT(end.stood(), 2'000'000u);  // (nobody it could have seen loop did)
    while (step.load() < 9) end.wait(mail.bell(1).seen(), base::now_ns() + 200'000, true);
    second.join();
    third.join();
    // Whoever does not come in time is named, and all go on.
    EXPECT_EQ(end.have_all_stand_by(1u << 2, base::now_ns() + 1'000'000), 1u << 2);
    EXPECT_EQ(mail.floor().all(), 0u);
}

// The words by themselves: the floor goes round, and of two that change one word at once the first is.
TEST(Floor, GoesRoundAndEachWordHasOneThatIsFirst) {
    Mail mail(kGames + 1);
    Floor& floor = mail.floor();
    EXPECT_EQ(floor.holder(), 0u);
    floor.want(2), floor.want(3), floor.want(1);
    EXPECT_TRUE(floor.is_mine(3));
    EXPECT_FALSE(floor.is_mine(1));
    const u32 rung = mail.bell(1).seen();
    floor.pass_on(3);
    EXPECT_EQ(floor.holder(), 1u);  // behind the third comes the first, though the second waits as long
    EXPECT_NE(mail.bell(1).seen(), rung);
    EXPECT_TRUE(floor.is_mine(1));
    floor.want(3);
    floor.pass_on(1);
    EXPECT_EQ(floor.holder(), 2u);
    EXPECT_FALSE(floor.is_mine(3));
    EXPECT_TRUE(floor.is_mine(2));
    floor.pass_on(2);
    EXPECT_TRUE(floor.is_mine(3));
    floor.pass_on(3);
    EXPECT_EQ(floor.holder(), 0u);

    EXPECT_FALSE(floor.answer(2));  // nobody asks
    EXPECT_TRUE(floor.ask(1, 2));
    EXPECT_FALSE(floor.take_back(3, 2));  // (it was not the third that asked)
    EXPECT_TRUE(floor.answer(2));
    EXPECT_EQ(floor.state(2), Floor::kListens);
    EXPECT_FALSE(floor.take_back(1, 2));  // it has come
    floor.release(2);
    EXPECT_TRUE(floor.ask(1, 2));
    EXPECT_TRUE(floor.take_back(1, 2));
    EXPECT_FALSE(floor.answer(2));
    const u32 before = mail.bell(1).seen();
    EXPECT_TRUE(floor.ask(1, 2));
    floor.leave(2);
    EXPECT_NE(mail.bell(1).seen(), before);  // who asked is told that nobody comes
    EXPECT_FALSE(floor.ask(1, 2));
    EXPECT_EQ(floor.state(2), Floor::kGone);
}

// A server without the nether: that one is as one that has left, and the floor goes past it.
TEST(Floor, OneThatWasNeverMadeIsPassedBy) {
    base::Bell bells[4];
    Floor floor(4, bells, 0b1011);
    EXPECT_TRUE(floor.has(1) && floor.has(3));
    EXPECT_FALSE(floor.has(0) || floor.has(2) || floor.has(4));
    EXPECT_EQ(floor.state(2), Floor::kGone);
    ASSERT_TRUE(floor.is_mine(1));
    EXPECT_FALSE(floor.ask(1, 2));
    ASSERT_TRUE(floor.ask(1, 3));
    ASSERT_TRUE(floor.answer(3));
    floor.release(3);
    floor.want(3);
    floor.pass_on(1);
    EXPECT_EQ(floor.holder(), 3u);
}

// A game sleeps to its next tick on its bell: no shorter than it is to, whatever rings meanwhile.
TEST(Floor, ARestLastsUntilItsMoment) {
    Mail mail(2);
    base::Bell& bell = mail.bell(1);
    FloorEnd end(mail, 1, nullptr, nullptr);
    std::atomic<bool> over{false};
    std::thread ringer([&] {
        while (!over.load()) bell.ring(), sleep_for_us(300);
    });
    const u64 began = base::now_ns();
    u64 next = began;
    u32 early = 0;
    for (u32 tick = 0; tick < 50; ++tick) {
        next += 1'000'000;
        for (;;) {
            const u32 seen = bell.seen();
            if (base::now_ns() >= next) break;
            end.wait(seen, next, true);
        }
        early += base::now_ns() < next;
    }
    over = true;
    ringer.join();
    EXPECT_EQ(early, 0u);
    EXPECT_GE(base::now_ns() - began, 50'000'000u);
}

// ---------------------------------------------------------------------------- where a source is

// LocalCoordinates.apply, to the bit: worked out over Mth's table of sines by a few lines of Python from the method in the jar.
TEST(LocalCoordinates, GoAlongWhereOneLooksByVanillasSines) {
    struct Case {
        double from[3];
        float yaw, pitch;
        double left, up, ahead;
        double at[3];
    };
    static constexpr Case kCases[] = {
        {{8.5, 70.0, 8.5}, 0, 0, 0, 0, 5, {8.5, 70.0, 13.5}},
        {{8.5, 70.0, 8.5}, 37.5f, -12.25f, 1, 2, 3, {0x1.f114c630cfca6p+2, 0x1.225d2b10de00ap+6, 0x1.63226be7e34a8p+3}},
        {{0, 0, 0}, -123.456f, 89.9f, -4.5, 0.25, 100, {0x1.6aa73a8af5e70p+1, -0x1.8fff67d718647p+6, 0x1.c2c2788508d2ep+1}},
        {{-1000.25, 64, 3e6}, 180, 45, 0, 0, 1, {-1000.25, 0x1.fa57d86800000p+5, 0x1.6e35fa57d8680p+21}},
    };
    for (const Case& c : kCases) {
        cmd::Coordinates coords;
        coords.local = true;
        coords.c[0].value = c.left, coords.c[1].value = c.up, coords.c[2].value = c.ahead;
        double at[3];
        cmd::local_position(c.from, c.yaw, c.pitch, coords, at);
        for (u32 a = 0; a < 3; ++a) EXPECT_EQ(at[a], c.at[a]) << "yaw " << c.yaw << ", axis " << a;
    }
}

// LocalCoordinates.XZ.apply, the same way (and by 26.4's table of sines, whose nearest step it takes): two of them go over the
// ground, however high or low one looks.
TEST(LocalCoordinates, OfTwoGoOverTheGround) {
    struct Case {
        double from[3];
        float yaw;
        double left, ahead;
        double at[3];
    };
    static constexpr Case kCases[] = {
        {{8.5, 70.0, 8.5}, 0, 2, 5, {10.5, 70.0, 13.5}},
        {{8.5, 70.0, 8.5}, 37.5f, 1, 3, {0x1.dde2e54p+2, 70.0, 0x1.6fa427ap+3}},
        {{0, 0, 0}, -123.456f, -4.5, 100, {0x1.57a812f2p+6, 0, -0x1.9af87088p+5}},
    };
    for (const Case& c : kCases)
        for (const float pitch : {0.0f, -90.0f, 41.5f}) {
            cmd::Coordinates coords;
            coords.local = coords.flat = true;
            coords.c[0].value = c.left, coords.c[2].value = c.ahead;
            double at[3];
            cmd::local_position(c.from, c.yaw, pitch, coords, at);
            for (u32 a = 0; a < 3; ++a) EXPECT_EQ(at[a], c.at[a]) << "yaw " << c.yaw << ", axis " << a;
        }
}
