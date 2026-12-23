// SPDX-License-Identifier: GPL-3.0-or-later
// A warden: the book of whom it is angry at (server/mobs/warden_anger.hpp: AngerManagement), the rows it was entered with
// (tools/mcgen/mobs/warden.py) against numbers read in the 26.3 jar by hand, and how its search counts a step.
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "ai/brain.hpp"
#include "ai/navigation.hpp"
#include "proto/frame.hpp"
#include "server/mobs/warden_anger.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "../states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace server;
namespace mobs = proto::gen::mobs;

namespace {

using Found = WardenAnger::Found;

// A warden's book, given back as the test ends; whom it knows here are numbers, each its own handle and UUID.
struct Book : WardenAnger {
    Book() : WardenAnger{} {}
    ~Book() { give_back(); }
    Book(const Book&) = delete;
    Book& operator=(const Book&) = delete;
    static Uuid id(u64 who) { return {who * 3, who}; }
    i32 add(u64 who, i32 by, bool player = false) { return increase(who, id(who), player, 0, by); }
    // A second goes by: everybody is where they were, but for `gone` (away) and `dead`.
    void second(std::vector<u64> gone = {}, std::vector<u64> dead = {}, std::vector<u64> back = {}) {
        const auto in = [](const std::vector<u64>& of, u64 who) { return std::find(of.begin(), of.end(), who) != of.end(); };
        tick(
            [&](Suspect& s) {
                if (!in(back, s.id.lo)) return false;
                s.who = s.id.lo, s.player = false;
                return true;
            },
            [&](const Suspect& s) { return in(gone, s.who)   ? Found::kAway
                                           : in(dead, s.who) ? Found::kInvalid
                                                             : Found::kValid; });
    }
    std::vector<u64> order() const {
        std::vector<u64> out;
        for (u32 i = 0; i < here; ++i) out.push_back(list[i].who);
        return out;
    }
    // Those it knows by their UUID alone: who, and how angry it is at them.
    std::map<u64, i32> away() const {
        std::map<u64, i32> out;
        for (u32 i = here; i < count; ++i) out[list[i].id.lo] = list[i].anger;
        return out;
    }
};
using Order = std::vector<u64>;
using Away = std::map<u64, i32>;

const mobs::Brain& brain() { return mobs::kBrains[mobs::kBrainWarden]; }

}  // namespace

// AngerLevel: CALM from nought, AGITATED from 40, ANGRY from 80.
TEST(WardenAnger, HasThreeLevels) {
    EXPECT_EQ(anger_level(INT32_MIN), AngerLevel::kCalm);
    EXPECT_EQ(anger_level(39), AngerLevel::kCalm);
    EXPECT_EQ(anger_level(40), AngerLevel::kAgitated);
    EXPECT_EQ(anger_level(79), AngerLevel::kAgitated);
    EXPECT_EQ(anger_level(80), AngerLevel::kAngry);
}

TEST(WardenAnger, GrowsToAHundredAndFiftyAndIsOfTheHighest) {
    Book b;
    EXPECT_EQ(b.active(0), 0);
    EXPECT_EQ(b.add(1, 35), 35);
    EXPECT_EQ(b.add(1, 35), 70);
    EXPECT_EQ(b.active(0), 70);
    EXPECT_EQ(b.add(2, 10), 10);
    EXPECT_EQ(b.active(0), 70) << "of whom it is angriest at, while it is after nobody";
    EXPECT_EQ(b.active(2), 10) << "...and of whom it is after";
    EXPECT_EQ(b.active(3), 0) << "of one it holds nothing against, nought";
    EXPECT_EQ(b.add(1, 100), 150) << "MAX_ANGER";
    EXPECT_EQ(b.add(1, 1), 150);
    b.clear(1);
    EXPECT_EQ(b.active(0), 10) << "clearAnger works out the highest again";
    b.clear(9);  // (nobody)
    b.clear(2);
    EXPECT_EQ(b.active(0), 0);
    EXPECT_EQ(b.count, 0u);
}

// Sorter: whom it is angry at (eighty and more) first; then a player before anybody else; then by how angry it is - and of two
// that are alike the one that came first.
TEST(WardenAnger, SortsTheAngryFirstThenPlayersThenByAnger) {
    Book b;
    b.add(1, 79);
    b.add(2, 10, true);
    EXPECT_EQ(b.order(), (Order{2, 1})) << "a player before a mob it is not angry at either";
    b.add(1, 1);  // eighty
    EXPECT_EQ(b.order(), (Order{1, 2})) << "angry at the mob: ahead of the player";
    b.add(2, 70);  // eighty as well
    EXPECT_EQ(b.order(), (Order{2, 1}));
    b.add(1, 50);
    EXPECT_EQ(b.order(), (Order{2, 1})) << "a player it is less angry at, for it is angry at both";
    b.add(3, 20);
    b.add(4, 20);
    b.add(5, 21);
    EXPECT_EQ(b.order(), (Order{2, 1, 5, 3, 4}));
    EXPECT_EQ(b.active(0), 130);
}

// tick: a point less a second; one that is left with none is no suspect any more, nor is one that is dead.
TEST(WardenAnger, RunsOutByOneASecond) {
    Book b;
    b.add(1, 35);
    b.add(2, 2);
    b.second();
    EXPECT_EQ(b.of(1), 34);
    EXPECT_EQ(b.of(2), 1);
    b.second();
    EXPECT_EQ(b.of(1), 33);
    EXPECT_EQ(b.count, 1u) << "\"if (anger <= 1) remove\", ahead of taking one off";
    b.add(3, 100);
    b.second({}, {3});
    EXPECT_EQ(b.order(), Order{1}) << "who is dead is forgotten";
    EXPECT_EQ(b.active(0), 32);
    EXPECT_EQ(b.away(), Away{}) << "...for good";
}

// One that leaves the level is known by its UUID from then on, runs out meanwhile, and is a suspect again when it is back: looked
// for every other second. What it does before that finds it, too.
TEST(WardenAnger, KnowsWhoWentAwayByTheirUuid) {
    Book b;
    b.add(1, 100);
    b.add(2, 50);
    b.add(3, 1);
    b.second({1, 3});
    EXPECT_EQ(b.order(), Order{2});
    EXPECT_EQ(b.away(), (Away{{1, 99}})) << "less the point of this second; one with none left is not kept";
    EXPECT_EQ(b.active(0), 49);
    b.second();
    EXPECT_EQ(b.away(), (Away{{1, 98}}));
    // (conversionDelay: down to nought every other time.)
    b.second({}, {}, {1});
    b.second({}, {}, {1});
    EXPECT_EQ(b.away(), Away{});
    EXPECT_EQ(b.order(), (Order{1, 2}));
    EXPECT_EQ(b.of(1), 96);
    b.second({1});
    EXPECT_EQ(b.away(), (Away{{1, 95}}));
    EXPECT_EQ(b.add(1, 35), 130) << "what is known of its UUID comes on top";
    EXPECT_EQ(b.away(), Away{});
}

// A player who has died and is back is somebody new to it: what it held against the one who died goes with that one.
TEST(WardenAnger, HoldsNothingAgainstWhoHasDiedSince) {
    Book b;
    EXPECT_EQ(b.increase(1, Book::id(1), true, 5, 90), 90);
    EXPECT_EQ(b.increase(1, Book::id(1), true, 5, 10), 100);
    EXPECT_EQ(b.increase(1, Book::id(1), true, 6, 35), 35);
    EXPECT_EQ(b.order(), Order{1});
    EXPECT_EQ(b.active(0), 35);
}

// The constructor's list, of a tag, which says any number that is not less than nought.
TEST(WardenAnger, BearsAnyNumberOfATag) {
    Book b;
    b.know(Book::id(1), INT32_MAX);
    b.know(Book::id(2), 0);
    b.know(Book::id(1), INT32_MAX - 1);  // (a map: the last word holds)
    EXPECT_EQ(b.count, 2u);
    EXPECT_EQ(b.active(0), 0) << "nobody is here";
    EXPECT_EQ(b.add(1, 35), java_add(35, INT32_MAX - 1)) << "ints that wrap";
    b.second();
    EXPECT_EQ(b.count, 0u) << "less than one: forgotten, as nought is";
    b.know(Book::id(4), 1000);
    b.delay = 0;
    b.second({}, {}, {4});
    EXPECT_EQ(b.of(4), 999) << "more than the most, until something is added to it";
    EXPECT_EQ(b.add(4, 1), 150);
}

// Against the same said in vanilla's words: a list, two maps and a sort that is stable.
TEST(WardenAnger, IsTheBookTwoMapsAndAListWouldBe) {
    std::mt19937 rng{7};
    for (u32 round = 0; round < 40; ++round) {
        Book b;
        struct Entry {
            u64 who;
            i32 anger;
        };
        std::vector<Entry> suspects;
        std::map<u64, i32> known;
        i32 delay = 0;
        const auto is_player = [](u64 who) { return who % 3 == 0; };
        const auto sorted = [&] {
            std::stable_sort(suspects.begin(), suspects.end(), [&](const Entry& x, const Entry& y) {
                if ((x.anger >= 80) != (y.anger >= 80)) return x.anger >= 80;
                if (is_player(x.who) != is_player(y.who)) return is_player(x.who);
                return x.anger > y.anger;
            });
        };
        for (u32 step = 0; step < 400; ++step) {
            const u64 who = 1 + rng() % 12;
            const auto at = std::find_if(suspects.begin(), suspects.end(), [&](const Entry& e) { return e.who == who; });
            const u32 what = rng() % 10;
            if (what < 6) {
                const i32 by = static_cast<i32>(rng() % 60) + 1;
                i32 now;
                if (at != suspects.end()) {
                    now = at->anger = std::min(150, at->anger + by);
                } else {
                    now = std::min(150, by) + (known.count(who) ? known[who] : 0);
                    known.erase(who);
                    suspects.push_back({who, now});
                }
                sorted();
                ASSERT_EQ(b.increase(who, Book::id(who), is_player(who), 0, by), now) << round << " " << step;
            } else if (what == 6) {
                if (at != suspects.end()) suspects.erase(at);
                b.clear(who);
            } else {
                const auto away = [&](u64 one) { return one == who && what == 7; };
                const auto dead = [&](u64 one) { return one == who && what == 8; };
                if (--delay <= 0) {
                    for (auto it = known.begin(); it != known.end();)
                        if (it->first % 2 == step % 2)
                            suspects.push_back({it->first, it->second}), it = known.erase(it);
                        else
                            ++it;
                    delay = 2;
                }
                for (auto it = known.begin(); it != known.end();)
                    if (it->second <= 1)
                        it = known.erase(it);
                    else
                        --it->second, ++it;
                std::vector<Entry> left;
                for (const Entry& e : suspects) {
                    if (e.anger > 1 && !away(e.who) && !dead(e.who)) left.push_back({e.who, e.anger - 1});
                    if (e.anger > 1 && away(e.who)) known[e.who] = e.anger - 1;
                }
                suspects = left;
                sorted();
                b.tick(
                    [&](WardenAnger::Suspect& s) {
                        if (s.id.lo % 2 != step % 2) return false;
                        s.who = s.id.lo, s.player = is_player(s.who);
                        return true;
                    },
                    [&](const WardenAnger::Suspect& s) {
                        return away(s.who) ? Found::kAway : dead(s.who) ? Found::kInvalid : Found::kValid;
                    });
            }
            // (Who came back in one second and is as angry at two of them has them in the order of a hash map: not compared.)
            std::vector<std::pair<i32, bool>> mine, theirs;
            i32 most = 0;
            for (u32 i = 0; i < b.here; ++i) mine.emplace_back(b.list[i].anger, b.list[i].player);
            for (const Entry& e : suspects) theirs.emplace_back(e.anger, is_player(e.who)), most = std::max(most, e.anger);
            ASSERT_EQ(mine, theirs) << round << " " << step;
            ASSERT_EQ(b.away(), known) << round << " " << step;
            ASSERT_EQ(b.active(0), most) << round << " " << step;
            for (const Entry& e : suspects) ASSERT_EQ(b.of(e.who), e.anger) << round << " " << step;
        }
    }
}

// WardenAi.updateActivity: seven activities, the first that may be. (gen_brains.MOST_UPDATED)
TEST(WardenBrain, HasSevenActivitiesToChooseFrom) {
    const mobs::Brain& w = brain();
    ASSERT_EQ(w.update_count, 7);
    const unsigned char listed[] = {mobs::kActivityEmerge,      mobs::kActivityDig,   mobs::kActivityRoar, mobs::kActivityFight,
                                    mobs::kActivityInvestigate, mobs::kActivitySniff, mobs::kActivityIdle};
    EXPECT_TRUE(std::equal(std::begin(listed), std::end(listed), w.update));
}

// How long each of what it does lasts: WardenAi's durations - "Mth.ceil" of 100, 133.59999, 84 and 83.2 -, SonicBoom.DURATION;
// and what is held against it by a memory with nothing in it.
TEST(WardenBrain, RunsWhatItDoesForAsLongAsTheJarSays) {
    std::map<std::string, std::pair<int, int>> lasts;
    const mobs::Brain& w = brain();
    for (u32 i = w.rows; i < w.rows + static_cast<u32>(w.row_count); ++i)
        if (mobs::kBehaviorRows[i].shape == mobs::kShapeBehavior)
            lasts[mobs::kBehaviorRows[i].name] = {mobs::kBehaviorRows[i].min_duration, mobs::kBehaviorRows[i].max_duration};
    using Ticks = std::pair<int, int>;
    EXPECT_EQ(lasts["Digging"], (Ticks{100, 100}));
    EXPECT_EQ(lasts["Emerging"], (Ticks{134, 134}));
    EXPECT_EQ(lasts["Roar"], (Ticks{84, 84}));
    EXPECT_EQ(lasts["Sniffing"], (Ticks{84, 84}));
    EXPECT_EQ(lasts["SonicBoom"], (Ticks{60, 60}));
    for (const unsigned char memory :
         {mobs::kMemoryRecentProjectile, mobs::kMemoryTouchCooldown, mobs::kMemoryVibrationCooldown, mobs::kMemoryDigCooldown,
          mobs::kMemorySonicBoomCooldown, mobs::kMemoryIsEmerging, mobs::kMemoryIsSniffing})
        EXPECT_NE(w.slot_of[memory], mobs::kNoSlot) << mobs::kMemoryNames[memory];
}

// Its rows of the class: no despawning, a voice of four, water it keeps up in, and where its sonic boom comes from.
TEST(WardenBrain, IsEnteredAsItsClassSaysOfItself) {
    const mobs::Mob& w = mobs::kMobs[mobs::kMobOf[proto::gen::entity_type::kWarden]];
    EXPECT_TRUE(w.stays);
    EXPECT_FALSE(w.peaceful);
    EXPECT_EQ(w.nav, mobs::kNavWarden);
    EXPECT_EQ(w.walk_value, mobs::kWalkValueNone);
    EXPECT_NEAR(mobs::warden::kChest, 1.6, 1e-6);
}

// Warden$1$1.distance: "from.distanceToXZ(to)" - a step up is as long as one on the level. A hill lies in the way, three blocks
// high in its middle and a block narrower with each. What a search takes next is the node of the least f, g + 1.5 h. On the way
// up those are, by a warden's count, 11.12, 11.08 and - on the top, four steps from where it began - 4 + 1.5 * 5 = 11.5; the way
// about the hill begins with sqrt(2) + 1.5 * sqrt(50) = 12.02: it goes over it. To any other mob each step up is sqrt(2) long,
// and the top is at 5.24 + 7.5 = 12.74: it goes about it.
TEST(WardenPath, CountsAStepUpAsOneOnTheLevel) {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    for (i32 cx = -1; cx <= 1; ++cx)
        for (i32 cz = -1; cz <= 1; ++cz) dim.ticking(cx, cz);
    const i32 high[] = {0, 0, 1, 2, 3, 2, 1, 0, 0};
    for (i32 x = 0; x < 9; ++x)
        for (i32 y = 0; y < high[x]; ++y) dim.set_block(x, -60 + y, 8, state_of("minecraft:stone"));
    ai::PathScratch scratch;
    ai::PathPool pool;
    const auto top_of_the_way = [&](u8 nav_kind) {
        ai::Self self{};
        self.x = 0.5, self.y = -60.0, self.z = 8.5;
        self.width = 0.9f, self.height = 2.9f, self.max_up_step = 0.6f, self.follow_range = 24.0f;
        self.on_ground = true, self.max_fall = 3;
        self.malus = mobs::kMalus[mobs::kMalusRow[proto::gen::entity_type::kWarden]];
        self.who.somebody = true, self.who.bottom = self.y;
        ai::Nav nav;
        nav.kind = nav_kind;
        const proto::BlockPos there[1] = {{8, -60, 8}};
        ai::Path* const p = ai::find_path(dim, ai::walker_of(self, nav), there, {24.0f, 0, 384, 1.0f}, scratch, pool);
        EXPECT_NE(p, nullptr);
        if (!p) return 0;
        EXPECT_TRUE(p->reached);
        i32 top = -60;
        for (u32 i = 0; i < p->count; ++i) top = std::max(top, p->nodes()[i].y);
        pool.drop(p);
        return top;
    };
    EXPECT_EQ(top_of_the_way(mobs::kNavWarden), -57) << "over the hill";
    EXPECT_EQ(top_of_the_way(mobs::kNavGround), -60) << "about it";
}
