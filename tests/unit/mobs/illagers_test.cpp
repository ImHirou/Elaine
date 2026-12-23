// SPDX-License-Identifier: GPL-3.0-or-later
// What an evoker's spell is without a game (server/mobs/fangs.hpp): where its fangs come up and what one of them does when. The
// numbers were worked out once more, from the jar's expressions (26.3: Mth, Evoker$EvokerAttackSpellGoal, EvokerFangs), by
// another program than the one under test. And what the generator made of the illagers that cast.
#include "server/mobs/fangs.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace fangs = server::fangs;
namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;

// Two blocks off: five about it at once, then eight further out, three ticks later.
TEST(Fangs, StandInTwoRingsAboutOneThatIsNear) {
    const double from[3] = {0.5, -60.0, 0.5}, to[3] = {2.5, -60.0, 1.25};
    fangs::Place got[fangs::kMost];
    const fangs::Place want[13] = {
        {0x1.e78d478p+0, 0x1.06d3d5cp+0, 0.3587706983089447f, 0}, {0x1.bb8bb84p-2, 0x1.ff9e53p+0, 1.6154078245162964f, 0},
        {-0x1.e4422ep-1, 0x1.cc8d318p-1, 2.872044801712036f, 0},  {-0x1.4e9c12p-2, -0x1.80cf47p-1, 4.1286821365356445f, 0},
        {0x1.6f502a8p+0, -0x1.589df8p-1, 5.385319232940674f, 0},  {0x1.8de8ddcp-2, 0x1.7fae9a8p+1, 1.6154078245162964f, 3},
        {-0x1.584469p+0, 0x1.17f70f8p+1, 2.400805950164795f, 3},  {-0x1.ff5d35p+0, 0x1.8de8ddcp-2, 3.186204195022583f, 3},
        {-0x1.2fee1fp+0, -0x1.584469p+0, 3.971602201461792f, 3},  {0x1.390b912p-1, -0x1.ff5d35p+0, 4.75700044631958f, 3},
        {0x1.2c22348p+1, -0x1.2fee1fp+0, 5.542398929595947f, 3},  {0x1.7fae9a8p+1, 0x1.390b912p-1, 6.327796936035156f, 3},
        {0x1.17f70f8p+1, 0x1.2c22348p+1, 7.113195419311523f, 3},
    };
    ASSERT_EQ(fangs::laid(from, to, got), 13u);
    for (u32 i = 0; i < 13; ++i) {
        EXPECT_EQ(got[i].x, want[i].x) << i;
        EXPECT_EQ(got[i].z, want[i].z) << i;
        EXPECT_EQ(got[i].angle, want[i].angle) << i;
        EXPECT_EQ(got[i].delay, want[i].delay) << i;
    }
}

// Further off: sixteen in a line, a block and a quarter and a tick apart.
TEST(Fangs, RunInALineToOneThatIsFar) {
    const double from[3] = {0.5, -60.0, 0.5}, to[3] = {-7.25, -58.0, -3.5};
    fangs::Place got[fangs::kMost];
    ASSERT_EQ(fangs::laid(from, to, got), 16u);
    const double want[16][2] = {
        {-0x1.38b5b5p-1, -0x1.2c5dfep-4},    {-0x1.b8b5b5p+0, -0x1.4b177f8p-1},   {-0x1.6a8847cp+1, -0x1.38519fap+0},
        {-0x1.f8b5b5p+1, -0x1.cb177f8p+0},   {-0x1.4371912p+2, -0x1.2eeeafbp+1},  {-0x1.8a8847cp+2, -0x1.78519fap+1},
        {-0x1.d19efe6p+2, -0x1.c1b48f9p+1},  {-0x1.0c5ada8p+3, -0x1.058bbfcp+2},  {-0x1.2fe635dp+3, -0x1.2a3d37b8p+2},
        {-0x1.5371912p+3, -0x1.4eeeafbp+2},  {-0x1.76fcec7p+3, -0x1.73a027a8p+2}, {-0x1.9a8847cp+3, -0x1.98519fap+2},
        {-0x1.be13a31p+3, -0x1.bd031798p+2}, {-0x1.e19efe6p+3, -0x1.e1b48f9p+2},  {-0x1.02952cd8p+4, -0x1.033303c4p+3},
        {-0x1.145ada8p+4, -0x1.158bbfcp+3},
    };
    for (i32 i = 0; i < 16; ++i) {
        EXPECT_EQ(got[i].x, want[i][0]) << i;
        EXPECT_EQ(got[i].z, want[i][1]) << i;
        EXPECT_EQ(got[i].angle, -2.6651251316070557f) << i;
        EXPECT_EQ(got[i].delay, i);
    }
}

// "distanceToSqr(target) < 9.0": three blocks off is not near - and how high it is counts.
TEST(Fangs, AreInALineFromThreeBlocksOn) {
    const double from[3] = {0, 0, 0};
    fangs::Place got[fangs::kMost];
    const double three[3] = {3, 0, 0}, less[3] = {2.99, 0, 0}, above[3] = {1, 3, 0}, there[3] = {0, 0, 0};
    EXPECT_EQ(fangs::laid(from, three, got), 16u);
    EXPECT_EQ(fangs::laid(from, less, got), 13u);
    EXPECT_EQ(fangs::laid(from, above, got), 16u);
    EXPECT_EQ(fangs::laid(from, there, got), 13u);
}

// Of one that waits for `warmup` ticks: in which of its ticks it comes out, bites and is gone. (With no wait it comes out in its
// first, bites in its eighth and is gone in its twenty-third.)
TEST(Fangs, ComeOutBiteAndGo) {
    for (const i32 warmup : {0, 3, 15}) {
        fangs::Life f;
        f.warmup = warmup;
        i32 out = 0, bites = 0, gone = 0;
        for (i32 tick = 1; tick <= 100 && !gone; ++tick) {
            const u8 does = fangs::tick(f);
            if (does & fangs::kComesOut) {
                EXPECT_EQ(std::exchange(out, tick), 0);
            }
            if (does & fangs::kBites) {
                EXPECT_EQ(std::exchange(bites, tick), 0);
            }
            if (does & fangs::kGone) gone = tick;
        }
        EXPECT_EQ(out, warmup + 1);
        EXPECT_EQ(bites, warmup + 8);
        EXPECT_EQ(gone, warmup + 23);
    }
}

// `Warmup` is any int: one that is past its bite never bites, and the least there is comes round to the most.
TEST(Fangs, TakeWhateverTheTagSays) {
    fangs::Life past;
    past.warmup = -8;
    for (i32 tick = 1; tick <= 23; ++tick) EXPECT_FALSE(fangs::tick(past) & fangs::kBites) << tick;
    fangs::Life least;
    least.warmup = INT32_MIN;
    EXPECT_EQ(fangs::tick(least), 0);
    EXPECT_EQ(least.warmup, INT32_MAX);
}

namespace {

std::span<const mobs::GoalRow> targets_of(u32 type) {
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
    return {mobs::kRows + mob.targets, mob.target_count};
}
bool has_goal(u32 type, std::string_view name) {
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
    const std::span<const mobs::GoalRow> goals{mobs::kRows + mob.goals, mob.goal_count};
    return std::ranges::any_of(goals, [&](const mobs::GoalRow& row) { return row.name == name; });
}

}  // namespace

TEST(Illagers, ThatCastThink) {
    for (const u32 type : {u32{et::kEvoker}, u32{et::kIllusioner}}) {
        ASSERT_NE(mobs::kMobOf[type], mobs::kNoMob);
        const auto classes = mobs::kMobs[mobs::kMobOf[type]].classes;
        EXPECT_TRUE(classes & mobs::kClassSpellcasterIllager);
        EXPECT_TRUE(classes & mobs::kClassRaider);
        EXPECT_TRUE(has_goal(type, "RaiderCelebration"));  // (Raider's come before its own)
        // setUnseenMemoryTicks(300), of whom it must see: a player. (An evoker's of an iron golem has none, and must not see it.)
        u32 long_memory = 0;
        for (const mobs::GoalRow& row : targets_of(type)) {
            long_memory += (row.opts & mobs::kOptLongMemory) != 0;
            if (row.opts & mobs::kOptPlayers) {
                EXPECT_TRUE(row.opts & mobs::kOptLongMemory);
            }
        }
        EXPECT_EQ(long_memory, type == et::kEvoker ? 2u : 3u);
    }
    EXPECT_TRUE(has_goal(et::kEvoker, "EvokerWololoSpellGoal"));
    EXPECT_TRUE(has_goal(et::kIllusioner, "RangedBowAttackGoal"));
    EXPECT_FALSE(has_goal(et::kVindicator, "SpellcasterCastingSpellGoal"));
}
