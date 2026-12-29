// SPDX-License-Identifier: GPL-3.0-or-later
// What the numbers of an older version's file mean (world/older): the steps over lists made up here, and the rows of
// older_rows.hpp over this version's own.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "world/block.hpp"
#include "world/older.hpp"
#include "world/older_rows.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_POI_HPP

namespace {

namespace older = world::older;
using older::Kind;
using older::Lists;

Lists::Of of(std::string_view registry, std::initializer_list<std::string_view> names) {
    Lists::Of made{registry, {}};
    for (const std::string_view n : names) made.entries.push_back({n, static_cast<u32>(made.entries.size())});
    return made;
}
// "stone=0 dirt=2 ...": an older version's list, and what each is now.
std::string shown(const Lists::Of& of) {
    std::string s;
    for (const Lists::Entry& e : of.entries) {
        if (!s.empty()) s += ' ';
        s.append(e.name).append("=").append(e.now == older::kGone ? "-" : std::to_string(e.now));
    }
    return s;
}
std::string shown(const std::vector<std::vector<u32>>& states) {
    std::string s;
    for (const std::vector<u32>& b : states) {
        for (const u32 n : b) s += std::to_string(n) + ' ';
        s += '|';
    }
    return s;
}

TEST(Older, ALaterListIsUndoneByRuns) {
    // Of now: three blocks, the second of four states since it got a property in front of the one it had.
    Lists lists;
    lists.of = {of("block", {"air", "new", "jukebox", "log"}), of("sound", {"a", "b", "c", "d"}), of("fresh", {"x"})};
    lists.states = {{0}, {1, 2}, {3, 4, 5, 6}, {7, 8, 9}};
    const older::Run blocks[] = {{0, 1}, {2, 2}}, sounds[] = {{3, 1}, {older::kGoneRun, 2}, {0, 2}, {older::kGoneRun, 1}};
    const older::Moved moved[] = {{"block", blocks}, {"sound", sounds}};
    const older::Gone gone[] = {
        {"sound", "silence", ""}, {"other", "nobody", ""}, {"sound", "roar", "b"}, {"sound", "last", "d"}};
    const older::Shape shapes[] = {{"jukebox", 2, 2, 1}};
    const std::string_view came[] = {"fresh"};
    ASSERT_TRUE(older::undo({1, "then", 0, moved, gone, shapes, came}, lists));
    ASSERT_EQ(lists.of.size(), 2u);
    EXPECT_EQ(shown(lists.of[0]), "air=0 jukebox=2 log=3");
    EXPECT_EQ(shown(lists.of[1]), "d=3 silence=- roar=1 a=0 b=1 last=3");
    EXPECT_EQ(shown(lists.states), "0 |5 6 |7 8 9 |");

    // ...and a step behind it: what it says is about the list as that one left it, and what comes out is still this version's.
    const older::Run before[] = {{4, 1}, {1, 2}};
    const older::Moved again[] = {{"sound", before}};
    ASSERT_TRUE(older::undo({0, "before", 0, again, {}, {}, {}}, lists));
    EXPECT_EQ(shown(lists.of[1]), "b=1 silence=- roar=1");
}

TEST(Older, AStepThatIsNoneIsRefused) {
    const auto fails = [](std::span<const older::Moved> moved, std::span<const older::Gone> gone,
                          std::span<const older::Shape> shapes) {
        Lists lists;
        lists.of = {of("block", {"air", "jukebox"}), of("sound", {"a", "b"})};
        lists.states = {{0}, {1, 2, 3}};
        return !older::undo({1, "then", 0, moved, gone, shapes, {}}, lists);
    };
    const older::Run beyond[] = {{1, 2}}, gone_one[] = {{older::kGoneRun, 1}};
    EXPECT_TRUE(fails(std::vector<older::Moved>{{"sound", beyond}}, {}, {}));
    EXPECT_TRUE(fails(std::vector<older::Moved>{{"smell", gone_one}}, {}, {}));
    EXPECT_TRUE(fails(std::vector<older::Moved>{{"sound", gone_one}}, {}, {}));  // (nobody says what)
    EXPECT_TRUE(fails(std::vector<older::Moved>{{"sound", gone_one}}, std::vector<older::Gone>{{"sound", "x", "y"}}, {}));
    EXPECT_TRUE(fails({}, {}, std::vector<older::Shape>{{"jukebox", 1, 2, 0}}));  // (three states are no two times anything)
    EXPECT_TRUE(fails({}, {}, std::vector<older::Shape>{{"note_block", 1, 1, 0}}));
}

// The number that a version's names make, by the program's own names: the rows of the version that this is are right.
TEST(Older, TheNamesOfThisVersionAreThoseItWasWrittenBy) {
    const Lists now = older::of_this_version();
    for (const older::Step& step : older::rows::kSteps)
        if (step.version == proto::gen::kWorldVersion) {
            EXPECT_EQ(older::sum(now), step.names) << step.name;
        }
    Lists other = older::of_this_version();
    std::swap(other.of[1].entries[7].name, other.of[1].entries[8].name);
    EXPECT_NE(older::sum(other), older::sum(now));
}

TEST(Older, EveryVersionBeforeThisOneIsRead) {
    std::string err;
    EXPECT_TRUE(older::all_worked_out(err)) << err;
    const older::Numbers* old = nullptr;
    EXPECT_TRUE(older::numbers_of(proto::gen::kWorldVersion, old));
    EXPECT_EQ(old, nullptr);
    for (const older::Step& step : older::rows::kSteps) {
        if (step.version >= proto::gen::kWorldVersion) continue;
        ASSERT_TRUE(older::numbers_of(step.version, old)) << step.name;
        ASSERT_NE(old, nullptr);
        EXPECT_EQ(old->version(), step.version);
        // Whatever number a file has, the answer is a number of now or none.
        for (u32 n = 0; n < 0x10000; n += n < 70000 ? 1 : 997) {
            const u32 s = old->state(n), i = old->now(Kind::kItem, n);
            EXPECT_TRUE(s == older::kGone || s < world::state::kCount) << n;
            EXPECT_TRUE(i == older::kGone || i < world::item_count()) << n;
            EXPECT_EQ(i != older::kGone, old->had(Kind::kItem, n)) << n;
        }
        EXPECT_EQ(old->state(~0u), older::kGone);
        EXPECT_EQ(old->now(Kind::kPoi, ~0u), older::kGone);
    }
    EXPECT_FALSE(older::numbers_of(older::rows::kNewest + 1, old));
    EXPECT_FALSE(older::numbers_of(older::kUnsaid - 1, old));
    EXPECT_FALSE(older::numbers_of(older::kUnsaid + 1, old));  // (there was no such version)
    EXPECT_FALSE(older::numbers_of(0, old));
    EXPECT_FALSE(older::numbers_of(-1, old));
}

// 26.3's numbers, as its reports have them (a few of each kind, looked up by hand).
TEST(Older, WhatTwentySixThreeCalledThings) {
    const older::Numbers* old = nullptr;
    ASSERT_TRUE(older::numbers_unsaid(old));
    if (!old) GTEST_SKIP() << "this is 26.3";
    const auto block = [&](u32 state) {
        const u32 now = old->state(state);
        return std::string(world::block_name(world::block_of(static_cast<world::BlockState>(now)))) + "+" +
               std::to_string(now - world::block_info_of(static_cast<world::BlockState>(now)).first_state);
    };
    EXPECT_EQ(old->state_count(), 35723u);
    EXPECT_EQ(block(0), "minecraft:air+0");
    EXPECT_EQ(block(8633), "minecraft:jukebox+1");  // has_record=true: playlist_mode is false
    EXPECT_EQ(block(8634), "minecraft:jukebox+3");
    const auto item = [&](u32 n) { return std::string(world::item_name(old->now(Kind::kItem, n))); };
    EXPECT_EQ(old->count(Kind::kItem), 1658u);
    EXPECT_EQ(item(0), "minecraft:air");
    EXPECT_EQ(item(1657), std::string(world::item_name(world::item_count() - 1)));
    EXPECT_EQ(old->count(Kind::kPoi), 21u);
    EXPECT_STREQ(proto::gen::poi::kNames[old->now(Kind::kPoi, 19)], "minecraft:test_instance");
    EXPECT_STREQ(proto::gen::poi::kNames[old->now(Kind::kPoi, 20)], "minecraft:lightning_rod");
    // (1119: intentionally_empty. One before it is where it was, by name.)
    EXPECT_TRUE(old->had(Kind::kSound, 1119));
    EXPECT_EQ(old->now(Kind::kSound, 1119), older::kGone);
    EXPECT_EQ(old->now(Kind::kSound, 1991), older::kGone);
    EXPECT_EQ(proto::gen::static_registry::kSoundEventNames[old->now(Kind::kSound, 29)], "minecraft:block.amethyst_block.break");
    // A flow is of the fluid it flowed from.
    EXPECT_EQ(old->now(Kind::kFluid, 1), old->now(Kind::kFluid, 2));
    EXPECT_EQ(old->now(Kind::kFluid, 3), old->now(Kind::kFluid, 4));
    EXPECT_NE(old->now(Kind::kFluid, 2), old->now(Kind::kFluid, 4));
}

}  // namespace
