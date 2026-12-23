// SPDX-License-Identifier: GPL-3.0-or-later
// What a breeze does that is arithmetic and tables: a long jump that asks no block on its way (ai/long_jump.hpp: LongJumpUtil of
// the 26.3 jar with "checkCollision = false") at the angles its follow range leaves it, what it does not land on, the debug value
// of its own. What it does in a game is tests/integration/scenarios/breeze.py's, and what a vanilla server shows of the same
// tools/vanilla/mob_steps/breeze.py's.
#include <gtest/gtest.h>

#include <vector>

#include "ai/long_jump.hpp"
#include "phys/mth.hpp"
#include "proto/packets.hpp"
#include "proto/wire.hpp"
#include "server/mobs/spawning.hpp"

#include "../states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using proto::BlockPos;
namespace cb = proto::cb;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

namespace {

constexpr float kWidth = 0.6f, kHeight = 1.77f;  // a breeze's: LONG_JUMPING has no size of its own
constexpr double kGravity = 0.08;
constexpr double kHere[3] = {0, 0, 0};

// The angles of LongJump.ALLOWED_ANGLES at which it gets there no faster than "0.058333334f * (float) FOLLOW_RANGE".
std::vector<i32> angles(const double (&to)[3], double follow_range) {
    std::vector<i32> out;
    double v[3];
    for (const i32 angle : {40, 55, 60, 75, 80})
        if (ai::jump_vector(kHere, to, 0.058333334f * static_cast<float>(follow_range), angle, kGravity, kWidth, kHeight,
                            ai::Unchecked{}, v))
            out.push_back(angle);
    return out;
}

}  // namespace

// From nought to four blocks east and five south it comes down half a block short: r = sqrt(41) - 0.5 = 5.903124, and
// v0 = sqrt(r * 0.08 / sin(2 * a)): 0.692484 at 40 degrees, 0.708905 at 55, 0.738446, 0.971850 and 1.175061 at the others. A
// breeze follows for 24 blocks: 1.4. (With twelve, 0.7: one angle is left, whatever order they are drawn in - what the scenario
// and the probe count on.)
TEST(Breeze, HowFastItJumpsIsByHowFarItFollows) {
    const double to[3] = {4, 0, 5};
    EXPECT_EQ(angles(to, 24), (std::vector<i32>{40, 55, 60, 75, 80}));
    EXPECT_EQ(angles(to, 16), (std::vector<i32>{40, 55, 60}));
    EXPECT_EQ(angles(to, 12), (std::vector<i32>{40}));
    EXPECT_EQ(angles(to, 11), (std::vector<i32>{}));
    // v0 * cos 40 = 0.530474 along the ground, four and five parts of sqrt(41); v0 * sin 40 = 0.445120 up; nineteen twentieths of
    // it.
    double v[3];
    ASSERT_TRUE(ai::jump_vector(kHere, to, 0.7f, 40, kGravity, kWidth, kHeight, ai::Unchecked{}, v));
    EXPECT_NEAR(v[0], 0.530474 * 4 / 6.403124 * 0.95, 1e-5);
    EXPECT_NEAR(v[1], 0.445120 * 0.95, 1e-5);
    EXPECT_NEAR(v[2], 0.530474 * 5 / 6.403124 * 0.95, 1e-5);
}

// "checkCollision = false": it is the way of one that asks - and finds nothing there -, but what no way is looked along for is
// not asked how long it is either: with next to no gravity it is off, for however long.
TEST(Breeze, WhatIsInItsWayItFindsOut) {
    const auto nothing_there = [](const world::Aabb&) { return true; };
    const auto a_wall = [](const world::Aabb&) { return false; };
    const double to[3] = {5, 2, -3};
    double asks[3], jumps[3];
    ASSERT_TRUE(ai::jump_vector(kHere, to, 1.4f, 60, kGravity, kWidth, kHeight, nothing_there, asks));
    EXPECT_FALSE(ai::jump_vector(kHere, to, 1.4f, 60, kGravity, kWidth, kHeight, a_wall, jumps));
    ASSERT_TRUE(ai::jump_vector(kHere, to, 1.4f, 60, kGravity, kWidth, kHeight, ai::Unchecked{}, jumps));
    for (u32 i = 0; i < 3; ++i) EXPECT_EQ(asks[i], jumps[i]) << i;
    const double east[3] = {5, 0, 0};
    EXPECT_FALSE(ai::jump_vector(kHere, east, 1.4f, 60, 1e-9, kWidth, kHeight, nothing_there, asks));
    EXPECT_TRUE(ai::jump_vector(kHere, east, 1.4f, 60, 1e-9, kWidth, kHeight, ai::Unchecked{}, jumps));
}

// Entity.lookAt: nought is south (z), a quarter turn to the right west; "Mth.wrapDegrees" has a half turn as -180. Down is more
// than nothing. (Mth.atan2 is a table: near enough an angle, not to the bit.)
TEST(Breeze, HowOneIsTurnedToAPlace) {
    struct {
        double x, y, z;
        float yaw, pitch;
    } const ways[] = {{0, 0, 3, 0, 0},           {-3, 0, 0, 90, 0},         {3, 0, 0, -90, 0},         {0, 0, -3, -180, 0},
                      {-4, 0, 5, 38.6598f, 0},   {-4, 0, -5, 141.3402f, 0}, {4, 0, -5, -141.3402f, 0}, {0, 2, 2, 0, -45},
                      {3, -5, 4, -36.8699f, 45}, {0, 7, 0, -90, -90},       {0, -7, 0, -90, 90}};
    for (const auto& way : ways) {
        const phys::Turned turned = phys::turned_along(way.x, way.y, way.z);
        EXPECT_NEAR(turned.yaw, way.yaw, 1e-3) << way.x << ' ' << way.y << ' ' << way.z;
        EXPECT_NEAR(turned.pitch, way.pitch, 1e-3) << way.x << ' ' << way.y << ' ' << way.z;
    }
}

// EntityType.isBlockDangerous(state), which it asks of the block it would come down on: what burns
// ("NodeEvaluator.isBurningBlock": #fire, lava, magma, a campfire that is lit, a cauldron of lava), a wither rose, a berry bush,
// a cactus, powder snow - of who is not immune to it, by its type ("immuneTo") or, of the first, because no fire hurts it.
TEST(Breeze, WhatItDoesNotLandOn) {
    const auto dangerous = [](const char* block, u32 type = entity_type::kBreeze) {
        return server::block_dangerous(state_of(block), type);
    };
    for (const char* block : {"minecraft:fire", "minecraft:soul_fire", "minecraft:lava", "minecraft:magma_block",
                              "minecraft:lava_cauldron", "minecraft:campfire[lit=true]", "minecraft:wither_rose",
                              "minecraft:sweet_berry_bush", "minecraft:cactus", "minecraft:powder_snow"})
        EXPECT_TRUE(dangerous(block)) << block;
    for (const char* block : {"minecraft:air", "minecraft:stone", "minecraft:water", "minecraft:campfire[lit=false]",
                              "minecraft:honey_block", "minecraft:snow_block"})
        EXPECT_FALSE(dangerous(block)) << block;
    EXPECT_FALSE(dangerous("minecraft:magma_block", entity_type::kBlaze));
    EXPECT_TRUE(dangerous("minecraft:cactus", entity_type::kBlaze));
    EXPECT_FALSE(dangerous("minecraft:powder_snow", entity_type::kStray));
    EXPECT_FALSE(dangerous("minecraft:wither_rose", entity_type::kWitherSkeleton));
}

// Breeze.makeBrain: "brain.setDefaultActivity(Activity.FIGHT)" - where a hoglin's says IDLE, as Brain's own is.
TEST(Breeze, ItsBrainFightsUnlessItIdles) {
    EXPECT_EQ(mobs::kBrains[mobs::kMobs[mobs::kMobOf[entity_type::kHoglin]].brain].default_activity, mobs::kActivityIdle);
    const mobs::Mob& breeze = mobs::kMobs[mobs::kMobOf[entity_type::kBreeze]];
    EXPECT_EQ(mobs::kBrains[breeze.brain].default_activity, mobs::kActivityFight);
    EXPECT_EQ(breeze.max_head_y, 30);
    EXPECT_EQ(breeze.head_rot_speed, 25);
}

// Monster.checkAnyLightMonsterSpawnRules by its category and place - which it spawns by from a trial spawner and an egg alone: no
// biome has it.
TEST(Breeze, NoBiomeHasIt) {
    namespace sp = proto::gen::spawning;
    EXPECT_NE(mobs::kMobOf[entity_type::kBreeze], mobs::kNoMob);
    EXPECT_EQ(sp::kTypes[entity_type::kBreeze].category, sp::kMonster);
    for (const sp::Entry& e : sp::kEntries) EXPECT_NE(e.type, entity_type::kBreeze);
}

// DebugBreezeInfo.STREAM_CODEC: attackTarget, "ByteBufCodecs.VAR_INT.apply(ByteBufCodecs::optional)"; jumpTarget, a block
// position likewise.
TEST(Breeze, WhatAnOperatorIsToldOfIt) {
    u8 buf[cb::DebugBreeze::bound() + 8];
    const auto encoded = [&](const cb::DebugBreeze& told) { return static_cast<usize>(told.encode(buf) - buf); };
    ASSERT_EQ(encoded({false, 0, false, {}}), 2u);
    EXPECT_EQ(buf[0], 0);
    EXPECT_EQ(buf[1], 0);
    ASSERT_EQ(encoded({true, 300, false, {}}), 4u);
    EXPECT_EQ(buf[0], 1);
    EXPECT_EQ(buf[1], 0xAC);  // 300, in seven bits and seven
    EXPECT_EQ(buf[2], 0x02);
    EXPECT_EQ(buf[3], 0);
    const usize n = encoded({true, 0x7FFFFFFF, true, {-3, -60, 12}});
    EXPECT_EQ(n, cb::DebugBreeze::bound());
    proto::Reader r(buf, n);
    EXPECT_TRUE(r.boolean());
    EXPECT_EQ(r.varint(), 0x7FFFFFFFu);
    EXPECT_TRUE(r.boolean());
    // BlockPos.asLong: x in the 26 bits above, z in the 26 below them, y in the last twelve.
    EXPECT_EQ(r.be64(), (u64{0x3FFFFFD} << 38) | (u64{12} << 12) | u64{0xFC4});
    EXPECT_TRUE(r.done());
}
