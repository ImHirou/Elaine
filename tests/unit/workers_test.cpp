// SPDX-License-Identifier: GPL-3.0-or-later
// base::WorkerPool and its ports (base/workers.hpp): one pool of threads, an owner each port.
#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "base/workers.hpp"

namespace {

struct Count {
    std::atomic<u32> worked{0};
    u32 done = 0;  // the owner's: only its thread writes it
};

void work(base::Task& t) { static_cast<Count*>(t.ctx)->worked.fetch_add(1, std::memory_order_relaxed); }
void done(base::Task& t) { ++static_cast<Count*>(t.ctx)->done; }

// No threads: the work at once, the `done`s from poll() - and one that submits is run in the same poll.
TEST(Workers, InlineWithoutThreads) {
    base::Workers w(0);
    Count c;
    w.submit({&work, &done, &c});
    EXPECT_EQ(c.worked.load(), 1u);
    EXPECT_EQ(c.done, 0u);
    EXPECT_EQ(w.in_flight(), 1u);
    EXPECT_TRUE(w.ready());
    EXPECT_EQ(w.poll(), 1u);
    EXPECT_EQ(c.done, 1u);
    EXPECT_EQ(w.in_flight(), 0u);
}

// A port of its own pool: everything submitted comes back to the thread that polls.
TEST(Workers, OwnPool) {
    base::Workers w(3);
    Count c;
    for (u32 i = 0; i < 1000; ++i) w.submit({&work, &done, &c}, 1 + i % 3);
    w.drain();
    EXPECT_EQ(c.worked.load(), 1000u);
    EXPECT_EQ(c.done, 1000u);
}

// More tasks than a ring holds: submit() makes room and keeps what it took for poll().
TEST(Workers, MoreThanARing) {
    base::Workers w(1);
    Count c;
    for (u32 i = 0; i < 20000; ++i) w.submit({&work, &done, &c});
    EXPECT_EQ(c.done, 0u);  // (no `done` in the middle of whoever submits)
    w.drain();
    EXPECT_EQ(c.done, 20000u);
}

// Two owners of one pool, each on a thread of its own: a task's `done` runs on its owner's
// thread, and nothing of one owner's is seen by the other.
TEST(Workers, TwoOwnersOfOnePool) {
    base::WorkerPool pool(2, 2);
    base::Workers a(pool, 0), b(pool, 1);
    Count ca, cb;
    std::thread other([&] {
        for (u32 i = 0; i < 5000; ++i) b.submit({&work, &done, &cb});
        b.drain();
    });
    for (u32 i = 0; i < 3000; ++i) a.submit({&work, &done, &ca});
    a.drain();
    other.join();
    EXPECT_EQ(ca.done, 3000u);
    EXPECT_EQ(cb.done, 5000u);
    EXPECT_EQ(ca.worked.load(), 3000u);
    EXPECT_EQ(cb.worked.load(), 5000u);
}

// A worker takes a task of each owner in turn: one owner's long queue does not hold up the
// other's one task.
struct Gate {
    std::atomic<bool> open{false};
    std::atomic<u32> ran{0};
};
void held(base::Task& t) {
    Gate& g = *static_cast<Gate*>(t.ctx);
    while (!g.open.load(std::memory_order_acquire)) std::this_thread::yield();
    g.ran.fetch_add(1, std::memory_order_relaxed);
}
struct Seen {
    Gate* gate;
    u32 ran_before = 0;
};
void look(base::Task& t) {
    Seen& s = *static_cast<Seen*>(t.ctx);
    s.ran_before = s.gate->ran.load(std::memory_order_relaxed);
}

TEST(Workers, AnOwnersQueueDoesNotHoldUpAnother) {
    base::WorkerPool pool(1, 2);
    base::Workers a(pool, 0), b(pool, 1);
    Gate gate;
    for (u32 i = 0; i < 100; ++i) a.submit({&held, nullptr, &gate});
    a.kick();
    // The worker stands in the first of a's tasks. b's one task is taken after one more of a's at
    // the most, not after all hundred.
    Seen seen{&gate};
    b.submit({&look, nullptr, &seen});
    b.kick();
    gate.open.store(true, std::memory_order_release);
    b.drain();
    EXPECT_LE(seen.ran_before, 2u);
    a.drain();
    EXPECT_EQ(gate.ran.load(), 100u);
}

// An owner picks the worker with the least in hand, counting what the other owner has out: its
// task is done while the one worker stands in the other's.
TEST(Workers, PicksByWhatTheOthersHaveOut) {
    base::WorkerPool pool(2, 2);
    base::Workers a(pool, 0), b(pool, 1);
    Gate gate;
    a.submit({&held, nullptr, &gate}, 100);
    a.kick();
    Count c;
    b.submit({&work, &done, &c}, 1);
    b.kick();
    EXPECT_TRUE(b.wait(base::now_ns() + 5 * base::kNsPerSec));
    gate.open.store(true, std::memory_order_release);
    a.drain();
    b.drain();
    EXPECT_EQ(c.done, 1u);
}

// What is long goes to every worker but the last: what is short is done while they all stand in it.
TEST(Workers, TheLastWorkerIsKeptForWhatIsShort) {
    base::WorkerPool pool(3, 1);
    base::Workers w(pool, 0);
    ASSERT_EQ(w.long_threads(), 2u);
    Gate gate;
    for (u32 i = 0; i < 6; ++i) w.submit_long({&held, nullptr, &gate}, 1);
    w.kick();
    Count c;
    // (By their weights these go to the first two as well, but for what they have in hand.)
    for (u32 i = 0; i < 3; ++i) w.submit({&work, &done, &c}, 1);
    w.kick();
    const u64 until = base::now_ns() + 5 * base::kNsPerSec;
    while (c.done < 3 && w.wait(until)) w.poll();
    EXPECT_EQ(c.done, 3u);
    EXPECT_EQ(gate.ran.load(), 0u);
    gate.open.store(true, std::memory_order_release);
    w.drain();
    EXPECT_EQ(gate.ran.load(), 6u);
    // (One worker by itself does everything.)
    EXPECT_EQ(base::WorkerPool::long_threads_of(1), 1u);
}

// A bell that is the owner's is rung for every task that is finished: wait() comes back.
TEST(Workers, RingsTheOwnersBell) {
    base::Bell bell;
    base::WorkerPool pool(1, 2);
    base::Workers a(pool, 1, &bell);
    Count c;
    a.submit({&work, &done, &c});
    a.kick();
    EXPECT_TRUE(a.wait(base::now_ns() + 5 * base::kNsPerSec));
    EXPECT_EQ(a.poll(), 1u);
    EXPECT_EQ(c.done, 1u);
}

// Somebody changes what every task reads, without a lock: while he does no task is in the middle of it, whoever's it is. (Under
// ThreadSanitizer this is the proof; without it a task that sees two values at once is.)
struct Table {
    u32 is[256] = {};
    std::atomic<u32> torn{0};
    std::atomic<u64> read{0};
};
void read_all(base::Task& t) {
    Table& table = *static_cast<Table*>(t.data);
    for (const u32 v : table.is)
        if (v != table.is[0]) table.torn.fetch_add(1, std::memory_order_relaxed);
    table.read.fetch_add(1, std::memory_order_relaxed);
}
TEST(Workers, StandWhileWhatTheyReadIsChanged) {
    base::WorkerPool pool(3, 2);
    base::Workers mine(pool, 0);
    Table table;
    std::atomic<bool> stop{false};
    std::thread other([&] {  // (another owner, whose tasks never end)
        base::Workers its(pool, 1);
        while (!stop.load()) {
            for (u32 i = 0; i < 50; ++i) its.submit({&read_all, nullptr, nullptr, &table});
            its.kick();
            its.poll();
        }
        its.drain();
    });
    for (u32 round = 1; round <= 300; ++round) {
        for (u32 i = 0; i < 20; ++i) mine.submit({&read_all, nullptr, nullptr, &table});
        mine.kick();
        ASSERT_TRUE(mine.stand(20 * base::kNsPerSec));
        const u64 read = table.read.load();
        for (u32& v : table.is) v = round;
        EXPECT_EQ(table.read.load(), read);
        mine.go_on();
        if (round % 3 == 0) mine.poll();
    }
    stop.store(true);
    other.join();
    mine.drain();
    EXPECT_EQ(table.torn.load(), 0u);
    EXPECT_GT(table.read.load(), 300u * 20);
}

// One that does not come to the end of its task is waited for no longer than one says, and all go on. One that sleeps stands.
TEST(Workers, AreNotWaitedForForEver) {
    base::WorkerPool pool(2, 1);
    base::Workers w(pool, 0);
    EXPECT_TRUE(w.stand(20 * base::kNsPerSec));
    w.go_on();
    Gate gate;
    w.submit({&held, nullptr, &gate});
    w.kick();
    EXPECT_FALSE(w.stand(20 * base::kNsPerMs));
    Count c;
    w.submit({&work, &done, &c});
    w.kick();
    gate.open.store(true, std::memory_order_release);
    w.drain();
    EXPECT_EQ(c.done, 1u);
    EXPECT_TRUE(w.stand(20 * base::kNsPerSec));
    w.go_on();
}

// A worker that has finished more than anybody has taken back stands at a full ring: whoever has all of them stand takes it off
// its hands, and the `done`s come with the next poll().
TEST(Workers, StandThoughNobodyTakesBackWhatIsDone) {
    base::WorkerPool pool(1, 1);
    base::Workers w(pool, 0);
    Count c;
    for (u32 i = 0; i < 9000; ++i) w.submit({&work, &done, &c});
    w.kick();
    ASSERT_TRUE(w.stand(20 * base::kNsPerSec));
    EXPECT_EQ(c.done, 0u);
    w.go_on();
    w.drain();
    EXPECT_EQ(c.done, 9000u);
}

}  // namespace
