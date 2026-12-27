// SPDX-License-Identifier: GPL-3.0-or-later
// What everybody reads and nobody locks is changed while everybody stands (server/packs/standstill.hpp): the games and the
// workers of a server, each on a thread of its own, and one of the games that changes a table again and again. ThreadSanitizer
// says whether anybody read it meanwhile; without it a reader that sees two values at once does.
#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "base/live.hpp"
#include "server/dimensions.hpp"
#include "server/mail.hpp"
#include "server/packs/standstill.hpp"

namespace {

using namespace server;

LIVE_TABLE constinit u32 g_table[1024] = {};
constexpr u16 kOwn[] = {0, 0, 0};
LIVE_TABLE constinit base::Rows<u16> g_rows{kOwn};

// Everything there is of both, as one value: they are changed together. ~0: they are not.
u32 read_all() {
    const u32 first = g_table[0];
    for (const u32 v : g_table)
        if (v != first) return ~0u;
    for (const u16 v : g_rows)
        if (v != static_cast<u16>(first)) return ~0u;
    return g_rows.size() == 3 + first % 5 ? first : first == 0 ? 0 : ~0u;
}

struct Server {
    Mail mail{kOwners};
    base::WorkerPool pool{3, kOwners};
    std::atomic<bool> stop{false};
    std::atomic<u32> torn{0};
    std::atomic<u64> read{0};
};

// A game: a loop that reads the table, has its workers read it, and stands where it is asked to. `turn`: what the game does once
// a loop beside that.
template <class Turn>
void game(Server& all, u32 owner, Turn&& turn) {
    base::Workers workers(all.pool, owner, &all.mail.bell(owner));
    FloorEnd floor(all.mail, owner, &workers,
                   [](void* w, u64 until) { return static_cast<base::Workers*>(w)->poll(until) != 0; });
    const auto look = [](base::Task& t) {
        Server& s = *static_cast<Server*>(t.data);
        if (read_all() == ~0u) s.torn.fetch_add(1, std::memory_order_relaxed);
        s.read.fetch_add(1, std::memory_order_relaxed);
    };
    while (!all.stop.load()) {
        all.mail.box(owner).looped();
        for (u32 i = 0; i < 4; ++i) workers.submit({look, nullptr, nullptr, &all});
        workers.kick();
        for (u32 i = 0; i < 20; ++i) {
            base::Task mine;
            mine.data = &all;
            look(mine);
        }
        turn(floor, workers);
        const u32 seen = all.mail.bell(owner).seen();
        floor.wait(seen, base::now_ns() + 100'000, true);
    }
    floor.leave();
    workers.drain();
}

}  // namespace

TEST(Standstill, NobodyReadsWhatIsChanged) {
    Server all;
    constexpr u32 kRounds = 200;
    u32 done = 0;
    std::vector<std::unique_ptr<base::LiveRows>>
        kept;  // (what is in force, and what was: nobody holds it longer than a loop here)
    base::LiveTables tables;
    const u32 runner = owner_of_dimension(kOverworldDimension);
    u32 others = 0;
    std::vector<std::thread> threads;
    for (u32 d = 0; d < kDimensionCount; ++d) {
        const u32 owner = owner_of_dimension(d);
        if (owner == runner) continue;
        others |= 1u << owner;
        threads.emplace_back([&all, owner] { game(all, owner, [](FloorEnd&, base::Workers&) {}); });
    }
    threads.emplace_back([&] {
        game(all, runner, [&](FloorEnd& floor, base::Workers& workers) {
            if (done == kRounds) return all.stop.store(true);
            const u32 value = done + 1;
            auto rows = std::make_unique<base::LiveRows>();
            rows->set(g_table, std::vector<u32>(std::size(g_table), value));
            rows->take(g_rows, std::vector<u16>(3 + value % 5, static_cast<u16>(value)));
            struct Change {
                base::LiveTables& tables;
                std::span<const base::LivePatch> patches;
            } change{tables, rows->patches()};
            const Standstill came = while_all_stand(
                floor, others, 0, &workers, false,
                [](void* c) {
                    Change& to = *static_cast<Change*>(c);
                    to.tables.undo();
                    to.tables.apply(to.patches);
                },
                &change);
            floor.let_go();
            ASSERT_EQ(came, Standstill::kDone);
            ASSERT_EQ(read_all(), value);
            kept.push_back(std::move(rows));
            ++done;
        });
    });
    for (std::thread& t : threads) t.join();
    EXPECT_EQ(done, kRounds);
    EXPECT_EQ(all.torn.load(), 0u);
    EXPECT_GT(all.read.load(), kRounds * 20u);
    tables.undo();
    EXPECT_EQ(read_all(), 0u);
}

// One of the games has left its loop: it may be writing its world still, which it reads the tables for. Nothing is changed any
// more.
TEST(Standstill, NothingIsChangedWhenTheServerStops) {
    Server all;
    const u32 runner = owner_of_dimension(kOverworldDimension), other = owner_of_dimension(kNetherDimension);
    base::Workers workers(all.pool, runner, &all.mail.bell(runner));
    FloorEnd mine(all.mail, runner, nullptr, nullptr);
    std::thread([&] { FloorEnd(all.mail, other, nullptr, nullptr).leave(); }).join();
    bool changed = false;
    EXPECT_EQ(while_all_stand(
                  mine, 1u << other, 0, &workers, false, [](void* c) { *static_cast<bool*>(c) = true; }, &changed),
              Standstill::kStops);
    EXPECT_FALSE(changed);
}

// ...and one that hangs is not waited for for long, where that is known of it: it is tried again in another loop.
TEST(Standstill, OneThatHangsPutsItOff) {
    Server all;
    const u32 runner = owner_of_dimension(kOverworldDimension), other = owner_of_dimension(kNetherDimension);
    base::Workers workers(all.pool, runner, &all.mail.bell(runner));
    FloorEnd mine(all.mail, runner, nullptr, nullptr);
    bool changed = false;
    EXPECT_EQ(while_all_stand(
                  mine, 1u << other, 1u << other, &workers, false, [](void* c) { *static_cast<bool*>(c) = true; }, &changed),
              Standstill::kNotNow);
    mine.let_go();
    EXPECT_FALSE(changed);
}

// Where nothing changes that a worker reads, none of them is waited for: one is in the middle of something here.
TEST(Standstill, TheWorkersGoOnWhereNothingOfTheirsChanges) {
    Server all;
    const u32 runner = owner_of_dimension(kOverworldDimension);
    base::Workers workers(all.pool, runner, &all.mail.bell(runner));
    FloorEnd mine(all.mail, runner, nullptr, nullptr);
    std::atomic<bool> go_on{false};
    workers.submit({[](base::Task& t) {
                        while (!static_cast<std::atomic<bool>*>(t.data)->load()) std::this_thread::yield();
                    },
                    nullptr, nullptr, &go_on});
    workers.kick();
    bool changed = false;
    EXPECT_EQ(
        while_all_stand(mine, 0, 0, nullptr, false, [](void* c) { *static_cast<bool*>(c) = true; }, &changed), Standstill::kDone);
    EXPECT_TRUE(changed);
    go_on = true;
    workers.drain();
}

// One that stands in the middle of a line of its own, which waits for the floor, is let through with it first. (Unless whoever
// asks has waited for that long enough.)
TEST(Standstill, WhoeverIsInTheMiddleOfALineIsLetThroughFirst) {
    Server all;
    const u32 runner = owner_of_dimension(kOverworldDimension), other = owner_of_dimension(kNetherDimension),
              third = owner_of_dimension(kEndDimension);
    std::atomic<u32> step{0};
    const auto listens = [&](FloorEnd& its, u32 owner, u32 until) {
        while (step.load() < until) its.wait(all.mail.bell(owner).seen(), base::now_ns() + 200'000, true);
    };
    std::thread end([&] {
        FloorEnd its(all.mail, third, nullptr, nullptr);
        listens(its, third, 9);
        its.leave();
    });
    std::thread nether([&] {
        FloorEnd its(all.mail, other, nullptr, nullptr);
        for (const u32 turn : {1u, 3u}) {
            listens(its, other, turn);
            step = turn + 1;
            EXPECT_TRUE(its.reach(third));  // (the runner has the floor: this waits for it, and stands meanwhile)
            its.let_go();
        }
        step = 9;
        its.leave();
    });
    base::Workers workers(all.pool, runner, &all.mail.bell(runner));
    FloorEnd mine(all.mail, runner, nullptr, nullptr);
    const u32 others = 1u << other | 1u << third;
    u32 changed = 0;
    const auto change = [](void* c) { ++*static_cast<u32*>(c); };
    const auto in_a_line = [&](u32 turn) {
        ASSERT_TRUE(mine.reach(third));
        step = turn;
        while (step.load() == turn) std::this_thread::yield();
        while (!mine.stands_in_a_run(other)) std::this_thread::yield();
    };
    in_a_line(1);
    EXPECT_EQ(while_all_stand(mine, others, 0, &workers, false, change, &changed), Standstill::kInALine);
    EXPECT_EQ(changed, 0u);
    mine.let_go();  // (and it has its turn)
    for (;;) {
        const Standstill came = while_all_stand(mine, others, 0, &workers, false, change, &changed);
        mine.let_go();
        if (came == Standstill::kDone) break;
        ASSERT_EQ(came, Standstill::kInALine);
    }
    EXPECT_EQ(changed, 1u);
    in_a_line(3);
    EXPECT_EQ(while_all_stand(mine, others, 0, &workers, true, change, &changed), Standstill::kDone);
    EXPECT_EQ(changed, 2u);
    mine.let_go();
    nether.join();
    end.join();
}
