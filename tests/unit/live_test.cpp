// SPDX-License-Identifier: GPL-3.0-or-later
// Tables that come to say something else, and are themselves again (base/live.hpp).
#include "base/live.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

#include "base/few.hpp"
#include "proto/gen/current.hpp"
#include "world/block.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace {

struct Row {
    std::string_view name;
    u16 a;
};
constexpr Row kOwn[] = {{"one", 1}, {"two", 2}};
LIVE_TABLE constinit u8 g_flags[8] = {1, 2, 3, 4, 5, 6, 7, 8};
constexpr u16 kPairs[][2] = {{1, 2}, {3, 4}};
LIVE_TABLE constinit base::Rows<Row> g_rows{kOwn};
LIVE_TABLE constinit base::Rows<u16[2]> g_pairs{kPairs};
LIVE_TABLE constinit const std::string* g_more = nullptr;

std::string said() {
    std::string out;
    for (const u8 f : g_flags) out += std::to_string(f);
    for (const Row& r : g_rows) out += " " + std::string(r.name) + std::to_string(r.a);
    for (u32 i = 0; i < std::size(g_pairs); ++i) out += " " + std::to_string(g_pairs[i][0]) + "/" + std::to_string(g_pairs[i][1]);
    return out + (g_more ? " " + *g_more : "");
}

}  // namespace

TEST(LiveTables, SayWhatTheyAreGivenAndAreThemselvesAgain) {
    const std::string own = said();
    ASSERT_EQ(own, "12345678 one1 two2 1/2 3/4");
    base::LiveRows made;
    made.take(g_rows, std::vector<Row>{{"one", 1}, {"two", 20}, {"three", 3}});
    made.take(g_pairs, std::vector<std::array<u16, 2>>{{7, 8}});
    made.set(g_flags[2], 9);
    made.set(g_flags + 6, std::vector<u8>{0, 0});
    made.point(g_more, std::make_shared<const std::string>("more"));
    EXPECT_EQ(said(), own);  // (nothing is changed by making it)
    ASSERT_EQ(made.made_for(g_rows).size(), 3u);
    EXPECT_EQ(made.made_for(g_rows)[2].name, "three");
    {
        base::LiveTables tables;
        tables.apply(made.patches());
        EXPECT_EQ(said(), "12945600 one1 two20 three3 7/8 more");
        // What comes later lies on what was there: undone first, it leaves that.
        base::LiveRows over;
        over.set(g_flags[2], 7);
        over.set(g_flags[0], 0);
        base::LiveTables reloaded;
        reloaded.apply(over.patches());
        EXPECT_EQ(said(), "02745600 one1 two20 three3 7/8 more");
        reloaded.undo();
        EXPECT_TRUE(reloaded.empty());
        EXPECT_EQ(said(), "12945600 one1 two20 three3 7/8 more");
        tables.apply(over.patches());  // (more than once: one upon the other)
        EXPECT_EQ(said(), "02745600 one1 two20 three3 7/8 more");
    }
    EXPECT_EQ(said(), own);
}

// A generated table that is changed where it lies: whoever reads it, by a number that the compiler knows as well, reads what
// stands there now.
TEST(LiveTables, OfABlockStateAreReadWhereTheyLie) {
    constexpr auto kStone = static_cast<world::BlockState>(proto::gen::block::kStone);
    ASSERT_FALSE(world::is_air(kStone));
    const u32 own = world::flags_of(kStone);
    base::LiveRows made;
    made.set(world::state::kFlags[kStone], static_cast<u8>(own | world::state::kIsAir));
    {
        base::LiveTables tables;
        tables.apply(made.patches());
        EXPECT_TRUE(world::is_air(kStone));
        EXPECT_FALSE(world::is_air(static_cast<world::BlockState>(proto::gen::block::kDirt)));
    }
    EXPECT_EQ(world::flags_of(kStone), own);
}

// They lie in pages that nobody may write, but LiveTables while it does.
TEST(LiveTables, LieWhereNobodyElseWrites) {
    if (!std::filesystem::exists("/proc/self/maps")) GTEST_SKIP() << "no system that says so";
    const auto may_be_written = [](const void* what) {
        std::ifstream maps("/proc/self/maps");
        const auto at = reinterpret_cast<std::uintptr_t>(what);
        for (std::string line; std::getline(maps, line);) {
            unsigned long long from = 0, to = 0;
            char how[5] = {};
            if (std::sscanf(line.c_str(), "%llx-%llx %4s", &from, &to, how) == 3 && at >= from && at < to) return how[1] == 'w';
        }
        ADD_FAILURE() << "nothing is there";
        return true;
    };
    base::LiveTables::seal();
    const std::vector<u8> anywhere(1);
    EXPECT_TRUE(may_be_written(anywhere.data()));
    EXPECT_FALSE(may_be_written(world::state::kFlags));
    EXPECT_FALSE(may_be_written(world::state::kRandom));
    EXPECT_FALSE(may_be_written(&proto::gen::damage::kTypes));
    const u8 own = world::state::kFlags[1];
    base::LiveRows made;
    made.set(world::state::kFlags[1], static_cast<u8>(~own));
    base::LiveTables tables;
    tables.apply(made.patches());
    EXPECT_EQ(world::state::kFlags[1], static_cast<u8>(~own));
    EXPECT_FALSE(may_be_written(world::state::kFlags));
    tables.undo();
    EXPECT_EQ(world::state::kFlags[1], own);
    EXPECT_FALSE(may_be_written(world::state::kFlags));
}

// An array that is as long as somebody says, on the stack or not.
TEST(Few, IsAsLongAsItIsMadeAndBeginsWithNoughts) {
    for (const usize n : {0u, 1u, 4u, 5u, 1000u}) {
        base::Few<u16, 4> all(n);
        ASSERT_EQ(all.size(), n);
        EXPECT_EQ(std::count(all.begin(), all.end(), 0), static_cast<std::ptrdiff_t>(n));
        for (usize i = 0; i < n; ++i) all[i] = static_cast<u16>(i + 1);
        const base::Few<u16, 4> copy = all;
        if (n) all[0] = 7;
        for (usize i = 0; i < n; ++i) ASSERT_EQ(copy[i], i + 1);
        EXPECT_EQ(copy.size(), n);
    }
}
