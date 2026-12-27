// SPDX-License-Identifier: GPL-3.0-or-later
// What everybody reads and nobody locks is changed while everybody stands (server/packs/standstill.hpp): the games and the
// workers of a server, each on a thread of its own, and one of the games that changes a table again and again. ThreadSanitizer
// says whether anybody read it meanwhile; without it a reader that sees two values at once does.
#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "base/live.hpp"
#include "proto/live.hpp"
#include "server/dimensions.hpp"
#include "server/mail.hpp"
#include "server/packs/standstill.hpp"

namespace {

using namespace server;

constexpr u32 kRunner = owner_of_dimension(kOverworldDimension), kNether = owner_of_dimension(kNetherDimension),
              kEnd = owner_of_dimension(kEndDimension);
constexpr u32 kOthers = 1u << kNether | 1u << kEnd;
constexpr u64 kLong = 20 * base::kNsPerSec;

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
std::shared_ptr<const base::LiveRows> rows_of(u32 value) {
    auto rows = std::make_shared<base::LiveRows>();
    rows->set(g_table, std::vector<u32>(std::size(g_table), value));
    rows->take(g_rows, std::vector<u16>(3 + value % 5, static_cast<u16>(value)));
    return rows;
}

void busy(u64 ns) {
    for (const u64 until = base::now_ns() + ns; base::now_ns() < until;) __builtin_ia32_pause();
}

// What a game has of the packs, and what of a server's there is one of.
struct Library {
    u32 version = 0;
    std::shared_ptr<const base::LiveRows> rows;
};
struct Server {
    const u32 games;
    Mail mail;
    base::WorkerPool pool;
    packs::InForce tables;
    std::atomic<bool> stop{false};
    std::atomic<u32> torn{0}, two{0}, late{0}, lines{0}, tried{0}, done{0};
    std::atomic<u64> tasks{0};
    explicit Server(u32 workers = 3, u32 how_many = 3) : games(how_many), mail(games + 1), pool(workers, games + 1) {}
    u32 others() const { return (2u << games) - 2 - (1u << kRunner); }  // (a bit each)
};

// A game as Game is one here: its library, lines that reach into the others, and - of one of them - a new library again and
// again.
struct Land {
    Server& all;
    const u32 owner;
    base::Workers workers;
    FloorEnd floor;
    std::shared_ptr<const Library> library, next;
    std::mt19937 draw;

    Land(Server& of, u32 who, std::shared_ptr<const Library> first)
        : all(of),
          owner(who),
          workers(of.pool, who, &of.mail.bell(who)),
          floor(
              of.mail, who, this,
              [](void* here, u64 until) {
                  Land& me = *static_cast<Land*>(here);
                  return me.workers.in_flight() != 0 && me.workers.ready() && me.workers.poll(until) != 0;
              },
              [](void* here) { static_cast<Land*>(here)->take_over(); }),
          library(std::move(first)),
          draw(who * 7919) {}

    void take_over() {
        if (next) library = std::exchange(next, nullptr);
        if (read_all() != library->version) ++all.late;
    }
    // What a line finds in every dimension it reaches is one library, and the tables are that library's.
    void line(u32 reaches) {
        const u32 mine = library->version;
        bool one = read_all() == mine;
        for (u32 i = 0; i < reaches; ++i) {
            struct Ask {
                u32 version, tables, further;  // another that is asked from there; nought: none
            } ask{0, 0, draw() % 6 == 0 ? 1 + static_cast<u32>(draw() % all.games) : 0};
            const u32 to = 1 + static_cast<u32>(draw() % all.games);
            if (to != owner && !floor.reach(to)) continue;
            floor.call(
                to,
                [](void* there, void* what) {
                    Land& land = *static_cast<Land*>(there);
                    Ask& a = *static_cast<Ask*>(what);
                    a.version = land.library->version, a.tables = read_all();
                    if (a.further == 0 || !land.floor.reach(a.further)) return;
                    u32 deep = 0;
                    land.floor.call(
                        a.further, [](void* t, void* v) { *static_cast<u32*>(v) = static_cast<Land*>(t)->library->version; },
                        &deep);
                    if (deep != a.version) a.version = ~0u;
                },
                &ask);
            one &= ask.version == mine && ask.tables == mine && library->version == mine;
        }
        floor.let_go();
        ++all.lines;
        if (!one) ++all.two;
    }
    // What put_in_force does (server/packs/packs.cpp). False: not all have come to stand in time.
    bool put_in_force(const std::shared_ptr<const Library>& anew, u64 span_ns = kLong) {
        ++all.tried;
        {
            const Standstill stand(floor, all.others(), &workers, span_ns);
            if (stand.came != Standstill::kAll) return false;
            all.tables.put(anew->rows);
            for (u32 other = kRunner + 1; other <= all.games; ++other) {
                EXPECT_TRUE(floor.reach(other));
                std::shared_ptr<const Library> its = anew;
                floor.call(
                    other,
                    [](void* there, void* what) {
                        static_cast<Land*>(there)->next = *static_cast<std::shared_ptr<const Library>*>(what);
                    },
                    &its);
            }
            floor.let_go();
        }
        next = anew;
        take_over();
        ++all.done;
        return true;
    }
    void have_read(u32 tasks) {
        while (tasks-- > 0)
            workers.submit({[](base::Task& t) {
                                Server& s = *static_cast<Server*>(t.data);
                                if (read_all() == ~0u) ++s.torn;
                                ++s.tasks;
                            },
                            nullptr, nullptr, &all});
        workers.kick();
    }
};

}  // namespace

// Games whose lines want one another at any time - three, as vanilla has them, and more: a data pack's -, workers that read the
// tables all the while, and a new library as soon as the last one is in force. No line of any finds two of them, wherever it
// reaches, nor a table that is another library's; and all of them come to their end.
TEST(Standstill, NoLineFindsTwoLibraries) {
    for (const auto& [games, reloads] : {std::pair{3u, 150u}, std::pair{5u, 60u}, std::pair{16u, 12u}}) {
        SCOPED_TRACE(games);
        Server all(3, games);
        const u32 last = reloads;
        const auto first = std::make_shared<const Library>();
        std::vector<std::thread> threads;
        for (u32 owner = kRunner; owner <= games; ++owner)
            threads.emplace_back([&all, owner, first, last] {
                Land land(all, owner, first);
                while (!all.stop.load()) {
                    all.mail.box(owner).looped();
                    if (owner == kRunner) {
                        const u32 version = land.library->version + 1;
                        EXPECT_TRUE(land.put_in_force(std::make_shared<const Library>(Library{version, rows_of(version)})));
                        if (version == last) all.stop = true;
                    }
                    land.have_read(land.draw() % 8);
                    for (u32 i = land.draw() % 4; i-- > 0;) land.line(land.draw() % 4);
                    if (land.floor.asked()) land.floor.listen();
                    for (u32 i = land.draw() % 3; i-- > 0;) land.line(land.draw() % 4);
                    const u64 due = base::now_ns() + land.draw() % 200'000;
                    while (base::now_ns() < due) land.floor.wait(all.mail.bell(owner).seen(), due, true);
                }
                land.floor.leave();
                land.workers.drain();
            });
        for (std::thread& t : threads) t.join();
        EXPECT_EQ(all.done.load(), last);
        EXPECT_EQ(all.tried.load(), last);  // (each at once: nobody is waited for in vain, whatever lines there are)
        EXPECT_EQ(all.two.load(), 0u);
        EXPECT_EQ(all.late.load(), 0u);
        EXPECT_EQ(all.torn.load(), 0u);
        EXPECT_GT(all.lines.load(), 2 * last);
        EXPECT_GT(all.tasks.load(), 2 * last);
        all.tables.put(nullptr);
        EXPECT_EQ(read_all(), 0u);
    }
}

// A dimension that has several lines a tick that want the overworld - a repeating command block each, in the phase of the block
// ticks, a run of its own each - is let through with all of them and stands where its tick has ended, or behind its packets: a
// library is in force the first time that it is tried, whichever way the games are paced. (Review B of the ground, `phases`: a
// game that was asked where it waited for the floor stood in the middle of such a line every time.)
TEST(Standstill, LinesInEveryTickKeepNobodyFromStanding) {
    enum How { kLed, kPaced, kInStep };  // led: every loop begins together, and the one safe place is between two of them
    for (const How how : {kLed, kPaced, kInStep}) {
        for (const u32 lines : {1u, 2u, 4u, 20u}) {
            constexpr u64 kTick = 4'000'000;
            constexpr u32 kReloads = 5;
            Server all(1);
            const auto first = std::make_shared<const Library>();
            std::atomic<u32> ended{0};
            const u64 start = base::now_ns() + 2'000'000;
            std::vector<std::thread> threads;
            for (const u32 owner : {kRunner, kNether, kEnd})
                threads.emplace_back([&, owner] {
                    Land land(all, owner, first);
                    const auto safe_place = [&] {
                        if (land.floor.asked() && how != kLed) land.floor.listen();
                    };
                    u64 next = start;
                    for (u32 loop = 0, last = ~0u; loop <= last; ++loop) {
                        if (how != kPaced) {  // (nobody begins a loop before all have ended the last)
                            ++ended;
                            while (ended.load() < 3 * (loop + 1))
                                land.floor.wait(all.mail.bell(owner).seen(), base::now_ns() + 50'000, true);
                        }
                        all.mail.box(owner).looped();
                        next += kTick;
                        if (all.stop.load()) last = loop;
                        busy(owner == kRunner ? 100'000 : 20'000);
                        if (owner == kRunner && loop % 3 == 2 && !all.stop.load()) {
                            const u32 version = land.library->version + 1;
                            EXPECT_TRUE(land.put_in_force(std::make_shared<const Library>(Library{version, rows_of(version)})));
                            if (version == kReloads) all.stop = true;
                        }
                        busy(20'000);
                        safe_place();
                        for (u32 i = 0; i < lines && owner == kNether; ++i) {
                            const u32 mine = land.library->version;
                            u32 there = ~0u;
                            if (land.floor.reach(kRunner))
                                land.floor.call(
                                    kRunner,
                                    [](void* t, void* v) { *static_cast<u32*>(v) = static_cast<Land*>(t)->library->version; },
                                    &there);
                            else
                                there = mine;  // (it has left)
                            if (there != mine || land.library->version != mine) ++all.two;
                            land.floor.let_go();
                            busy(5'000);
                        }
                        busy(200'000);
                        safe_place();
                        if (how == kPaced)
                            while (base::now_ns() < next) land.floor.wait(all.mail.bell(owner).seen(), next, true);
                    }
                    land.floor.leave();
                    ended += 3 * 1'000'000;  // (nobody waits for one that has left)
                    land.workers.drain();
                });
            for (std::thread& t : threads) t.join();
            EXPECT_EQ(all.done.load(), kReloads) << how << " " << lines;
            EXPECT_EQ(all.tried.load(), kReloads) << how << " " << lines;
            EXPECT_EQ(all.two.load(), 0u) << how << " " << lines;
        }
    }
}

// Who does not come in time is named, and nobody stands for them any longer; the next time they may come.
TEST(Standstill, WhoeverIsInTheMiddleOfSomethingLongIsNamed) {
    Server all;
    base::Workers workers(all.pool, kRunner, &all.mail.bell(kRunner));
    FloorEnd mine(all.mail, kRunner, nullptr, nullptr);
    std::atomic<bool> wakes{false}, over{false};
    std::atomic<u32> stood{0};
    std::thread end([&] {
        FloorEnd its(all.mail, kEnd, nullptr, nullptr);
        while (!over.load()) its.wait(all.mail.bell(kEnd).seen(), base::now_ns() + 200'000, true);
        its.leave();
    });
    std::thread nether([&] {
        FloorEnd its(all.mail, kNether, &stood, nullptr, [](void* n) { ++*static_cast<std::atomic<u32>*>(n); });
        while (!wakes.load()) std::this_thread::yield();  // (a tick of seconds)
        while (!over.load()) its.wait(all.mail.bell(kNether).seen(), base::now_ns() + 200'000, true);
        its.leave();
    });
    {
        const u64 began = base::now_ns();
        const Standstill stand(mine, kOthers, &workers, 20 * base::kNsPerMs);
        EXPECT_EQ(stand.came, Standstill::kLate);
        EXPECT_EQ(stand.missing, 1u << kNether);
        EXPECT_GE(base::now_ns() - began, 20 * base::kNsPerMs);
        EXPECT_FALSE(all.mail.floor().stands_by(kEnd));  // (at once, and not as this goes)
    }
    wakes = true;
    {
        const Standstill stand(mine, kOthers, &workers, kLong);
        ASSERT_EQ(stand.came, Standstill::kAll);
        EXPECT_EQ(stand.missing, 0u);
        EXPECT_TRUE(all.mail.floor().stands_by(kNether));
        EXPECT_TRUE(mine.reach(kNether) && mine.reach(kEnd));  // (they do what they are told all the same)
        mine.let_go();
        EXPECT_TRUE(all.mail.floor().stands_by(kNether));
    }
    // A worker that is at something, and the games have come: nobody stands then either.
    std::atomic<bool> go_on{false};
    workers.submit({[](base::Task& t) {
                        while (!static_cast<std::atomic<bool>*>(t.data)->load()) std::this_thread::yield();
                    },
                    nullptr, nullptr, &go_on});
    workers.kick();
    {
        const Standstill stand(mine, kOthers, &workers, 20 * base::kNsPerMs);
        EXPECT_EQ(stand.came, Standstill::kAtIt);
        EXPECT_EQ(stand.missing, 0u);
        EXPECT_FALSE(all.mail.floor().stands_by(kEnd));
    }
    // ...but where nothing changes that a worker reads, none of them is waited for.
    EXPECT_EQ(Standstill(mine, kOthers, nullptr, kLong).came, Standstill::kAll);
    go_on = true;
    workers.drain();
    over = true;
    end.join(), nether.join();
    EXPECT_GE(stood.load(), 2u);  // (each time that it stood by it had something to do first)
}

// One of the games has left its loop: it may be writing its world still, which it reads the tables for. Nothing is changed any
// more.
TEST(Standstill, NobodyIsHadToStandWhenTheServerStops) {
    Server all;
    base::Workers workers(all.pool, kRunner, &all.mail.bell(kRunner));
    FloorEnd mine(all.mail, kRunner, nullptr, nullptr);
    std::atomic<bool> over{false};
    std::thread end([&] {
        FloorEnd its(all.mail, kEnd, nullptr, nullptr);
        while (!over.load()) its.wait(all.mail.bell(kEnd).seen(), base::now_ns() + 200'000, true);
        its.leave();
    });
    std::thread nether([&] {
        FloorEnd its(all.mail, kNether, nullptr, nullptr);
        while (all.mail.floor().all() == 0) std::this_thread::yield();
        its.leave();
    });
    EXPECT_EQ(Standstill(mine, kOthers, &workers, kLong).came, Standstill::kStops);  // (as it is asked to: whoever waits is told)
    nether.join();
    EXPECT_FALSE(all.mail.floor().stands_by(kEnd));
    EXPECT_EQ(Standstill(mine, kOthers, &workers, kLong).came, Standstill::kStops);  // ...and from then on
    over = true;
    end.join();
}

// Ten seconds in all since the first time, and the others stand for half of them at the most: a quarter of a second, and all go
// on for as long; then twice that.
TEST(Standstill, IsTriedForTenSecondsAndNobodyStandsForLong) {
    constexpr u64 kMs = base::kNsPerMs;
    Tries tries;
    u64 now = 5 * base::kNsPerSec, stood = 0, last = 0;
    EXPECT_FALSE(tries.over(now + 100 * base::kNsPerSec));  // (nobody has tried)
    std::vector<u64> spans;
    while (!tries.over(now)) {
        if (const u64 span = tries.span(now); span != 0) {
            spans.push_back(span / kMs);
            now += span, stood += span;
            tries.failed(now);
            last = now;
        } else {
            now += 10 * kMs;
        }
    }
    EXPECT_EQ(spans, (std::vector<u64>{250, 500, 1000, 2000, 2500}));
    EXPECT_EQ(last - 5 * base::kNsPerSec, Tries::kAllNs);
    EXPECT_EQ(tries.took(now), Tries::kAllNs);
    EXPECT_LT(stood, Tries::kAllNs * 2 / 3);
    EXPECT_EQ(tries.span(now), 0u);
    tries = {};
    EXPECT_EQ(tries.span(now), 250 * kMs);
}

// What a reload changes lies on what was made once, and the next one takes the last one back first: a table that it says nothing
// of is what the start made of it, and not what the last reload did.
TEST(InForce, ALibrarysTablesLieOnWhatWasMadeOnce) {
    base::LiveRows once;
    once.set(g_table[0], 7), once.set(g_table[1], 7), once.set(g_table[2], 7);
    base::LiveTables start;
    start.apply(once.patches());
    const auto said = [] { return std::vector<u32>(g_table, g_table + 4); };
    {
        packs::InForce tables;
        EXPECT_FALSE(tables.changes(nullptr));
        const auto a = std::make_shared<base::LiveRows>(), b = std::make_shared<base::LiveRows>();
        a->set(g_table[0], 1), a->set(g_table[3], 1);
        a->take(g_rows, std::vector<u16>(8, 9));
        b->set(g_table[1], 2);
        EXPECT_TRUE(tables.changes(a));
        tables.put(a);
        EXPECT_FALSE(tables.changes(a));
        EXPECT_EQ(said(), (std::vector<u32>{1, 7, 7, 1}));
        EXPECT_EQ(g_rows.size(), 8u);
        tables.put(b);
        EXPECT_EQ(said(), (std::vector<u32>{7, 2, 7, 0}));
        EXPECT_EQ(g_rows.size(), 3u);
        tables.put(nullptr);
        EXPECT_EQ(said(), (std::vector<u32>{7, 7, 7, 0}));
        tables.put(a);
    }  // (what is in force goes ahead of what the start made: WorldInfo)
    EXPECT_EQ(said(), (std::vector<u32>{7, 7, 7, 0}));
    start.undo();
    EXPECT_EQ(said(), (std::vector<u32>{0, 0, 0, 0}));
}

// What the hub's thread reads is none of a reload's to change.
TEST(InForce, KnowsWhatTheHubReads) {
    EXPECT_TRUE(proto::gen::read_by_the_hub(proto::reg::registries));
    EXPECT_TRUE(proto::gen::read_by_the_hub(&proto::reg::registries[proto::reg::kRegistries - 1].count));
    EXPECT_FALSE(proto::gen::read_by_the_hub(
        g_table));  // (what lies right behind the registries may be the hub's as well: the linker's to say)
}
