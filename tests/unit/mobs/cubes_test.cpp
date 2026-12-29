// SPDX-License-Identifier: GPL-3.0-or-later
// What hops (server/mobs/mob_cubes.cpp), with no game: how it jumps, how large its size makes it, what its goals are. The numbers
// were worked out from the jar's expressions (26.3), in float as it has them, by another program than the one under test. What a
// client sees of one is the scenarios' (tests/integration/scenarios/cubes.py).
#include "server/mobs/cubes.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <span>
#include <string>
#include <vector>

#include "../nbt_bytes.hpp"
#include "../states.hpp"
#include "phys/physics.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

using namespace world;
using server::CubeCode;
namespace et = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

namespace {

// A flat world, whose ground is at -60.
struct Flat {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    Flat() { dim.ticking(0, 0); }
    phys::World world() { return {dim, scratch}; }
};

// How far up the tick of a jump takes one that rose by `rose` as it began, and whether whoever sees it is told at once.
std::pair<double, bool> jumps(const phys::Kind& kind, double rose) {
    Flat flat;
    phys::World world = flat.world();
    phys::Motion m{{8.5, -60.0, 8.5}, {0, 0, 0}};
    phys::Body b;
    phys::Steer steer;
    for (u32 tick = 0; tick < 3; ++tick) {  // (it stands)
        EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
    }
    EXPECT_TRUE(b.on_ground);
    b.needs_sync = false;
    m.vel[1] = rose;
    steer.jumping = true;
    EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
    phys::living_move(world, kind, m, b, steer, 0.0f);
    return {m.pos[1] + 60.0, b.needs_sync};
}

}  // namespace

// AbstractCubeMob.jumpFromGround: "setDeltaMovement(movement.x, (double) getJumpPower(), movement.z); needsSync = true" - where
// LivingEntity's is "Math.max((double) jumpPower, movement.y)": thrown up by more than that it is no faster for it.
TEST(Cubes, HopAsFastAsTheirPowerAndNoFaster) {
    phys::Kind slime = phys::living_kind(et::kSlime), pig = phys::living_kind(et::kPig);
    slime.hops = true;
    for (const double rose : {0.0, 0.75}) {
        const auto [up, told] = jumps(slime, rose);
        EXPECT_NEAR(up, 0.41999998688697815, 1e-12) << rose;
        EXPECT_TRUE(told) << rose;
    }
    EXPECT_NEAR(jumps(pig, 0.75).first, 0.75, 1e-12);
    // ...nor by less: one without the power to jump, which LivingEntity's lets be ("jumpPower <= 1.0E-5f"), is stopped by it.
    slime.jump_strength = pig.jump_strength = 0.0f;
    EXPECT_NEAR(jumps(slime, 0.75).first, 0.0, 1e-12);
    EXPECT_NEAR(jumps(pig, 0.75).first, 0.75, 1e-12);
}

// MagmaCube.jumpFromGround: "(double) (getJumpPower() + (float) getSize() * 0.1f)".
TEST(Cubes, AMagmaCubeHopsTheHigherTheLargerItIs) {
    phys::Kind cube = phys::living_kind(et::kMagmaCube);
    cube.hops = true;
    for (const auto& [size, up] : {std::pair{1, 0.5199999809265137}, {2, 0.6200000047683716}, {4, 0.8199999928474426}}) {
        cube.hop_more = static_cast<float>(size) * 0.1f;
        EXPECT_NEAR(jumps(cube, 0.0).first, up, 1e-12) << size;
    }
}

// MagmaCube.jumpInLiquid: in lava "(double) (0.22f + (float) getSize() * 0.05f)" whatever it was - where a Mob rises by 0.04 more
// a tick -, and in water as any.
TEST(Cubes, AMagmaCubeLeapsOutOfLava) {
    const auto leaps = [](const phys::Kind& kind, std::string_view fluid) {
        Flat flat;
        for (i32 x = 5; x < 12; ++x)
            for (i32 y = -60; y < -54; ++y)
                for (i32 z = 5; z < 12; ++z) flat.dim.set_block(x, y, z, state_of(fluid));
        flat.dim.update_light();
        flat.dim.end_tick();
        phys::World world = flat.world();
        phys::Motion m{{8.5, -58.0, 8.5}, {0, 0, 0}};
        phys::Body b;
        phys::Steer steer;
        steer.floats = true;
        for (u32 tick = 0; tick < 2; ++tick) {  // (it finds itself in it)
            EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            phys::living_move(world, kind, m, b, steer, 0.0f);
        }
        m.vel[1] = -0.5;
        b.needs_sync = false;
        const double from = m.pos[1];
        steer.jumping = true;
        EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
        return std::pair{m.pos[1] - from, b.needs_sync};
    };
    phys::Kind cube = phys::living_kind(et::kMagmaCube);
    cube.hops = true, cube.lava_leap = static_cast<double>(0.22f + 2.0f * 0.05f);
    const auto [up, told] = leaps(cube, "minecraft:lava");
    EXPECT_NEAR(up, 0.3199999928474426, 1e-9);
    EXPECT_TRUE(told);
    EXPECT_NEAR(leaps(cube, "minecraft:water").first, -0.5 + 0.03999999910593033, 1e-9);
    cube.lava_leap = 0.0;
    EXPECT_NEAR(leaps(cube, "minecraft:lava").first, -0.5 + 0.03999999910593033, 1e-9);
}

// getDefaultDimensions: "getType().getDimensions().scale((float) getSize())".
TEST(Cubes, AreAsManyTimesAsLargeAsTheirSize) {
    for (const u32 type : {et::kSlime, et::kMagmaCube}) {
        const server::PoseSize one = CubeCode::scaled(type, 1), four = CubeCode::scaled(type, 4);
        EXPECT_EQ(one.width, 0.52f);
        EXPECT_EQ(one.height, 0.52f);
        EXPECT_EQ(one.eyes, 0.325f);
        EXPECT_EQ(four.width, 2.0799999237060547f);
        EXPECT_EQ(four.height, 2.0799999237060547f);
        EXPECT_EQ(four.eyes, 1.2999999523162842f);
    }
    EXPECT_TRUE(CubeCode::is_cube(et::kSlime) && CubeCode::is_cube(et::kMagmaCube) && CubeCode::is_cube(et::kSulfurCube));
    EXPECT_FALSE(CubeCode::is_cube(et::kPhantom));
}

// readAdditionalSaveData: "setSize(input.getIntOr("Size", 0) + 1, false)" - the sum a Java int, whatever the tag says, and then
// "Math.clamp(size, 1, 127)".
TEST(Cubes, ATagSaysAnySizeAndIsHeldToOneToAHundredAndTwentySeven) {
    using namespace nbt_bytes;
    const auto width = [](const Bytes& tag) {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        return CubeCode::size_to_be(et::kSlime, doc.root()).width;
    };
    const auto sized = [&](i32 n) { return width(root(10, compound({i("Size", n)}))); };
    EXPECT_EQ(width(root(10, compound({}))), 0.52f);
    EXPECT_EQ(sized(0), 0.52f);
    EXPECT_EQ(sized(1), 0.52f * 2.0f);
    EXPECT_EQ(sized(3), 0.52f * 4.0f);
    EXPECT_EQ(sized(126), 0.52f * 127.0f);
    EXPECT_EQ(sized(127), 0.52f * 127.0f);
    EXPECT_EQ(sized(-5), 0.52f);
    EXPECT_EQ(sized(std::numeric_limits<i32>::max()), 0.52f);  // (one more is the least there is)
    EXPECT_EQ(sized(std::numeric_limits<i32>::min()), 0.52f);
    EXPECT_EQ(width(root(10, compound({b("Size", 1)}))), 0.52f * 2.0f);  // (a trial spawner's is a byte)
    EXPECT_EQ(width(root(10, compound({s("Size", "3")}))), 0.52f);       // (no number)
}

// AbstractCubeMob.registerGoals, which ends in its classes' addBehaviourGoals and addTargetingGoals: in that order, which is the
// one a selector asks them in.
TEST(Cubes, WantWhatTheirClassesAdd) {
    struct Goal {
        u32 kind, priority, flags, bits;
        bool operator==(const Goal&) const = default;
    };
    constexpr u32 kMove = 1, kLook = 2, kJump = 4, kTarget = 8, kEveryTick = 1;
    for (const u32 type : {et::kSlime, et::kMagmaCube}) {
        ASSERT_NE(mobs::kMobOf[type], mobs::kNoMob);
        const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
        const auto rows = [](u32 first, u32 count) {
            std::vector<Goal> out;
            for (const mobs::GoalRow& r : std::span(mobs::kRows + first, count))
                out.push_back({r.kind, r.priority, r.flags, r.bits});
            return out;
        };
        EXPECT_EQ(rows(mob.goals, mob.goal_count), (std::vector<Goal>{{mobs::kGoalCubeMobFloat, 1, kMove | kJump, kEveryTick},
                                                                      {mobs::kGoalCubeMobRandomDirection, 4, kLook, 0},
                                                                      {mobs::kGoalCubeMobKeepOnJumping, 5, kMove | kJump, 0},
                                                                      {mobs::kGoalCubeMobAttack, 2, kLook, kEveryTick}}));
        EXPECT_EQ(rows(mob.targets, mob.target_count), (std::vector<Goal>{{mobs::kGoalNearestAttackableTarget, 1, kTarget, 0},
                                                                          {mobs::kGoalNearestAttackableTarget, 3, kTarget, 0}}));
        // Of the players only those who are no further than four blocks over or under it, of the iron golems any.
        EXPECT_NE(mobs::kRows[mob.targets].select, 0);
        EXPECT_NE(mobs::kRows[mob.targets].opts & mobs::kOptPlayers, 0);
        EXPECT_EQ(mobs::kRows[mob.targets + 1].select, 0);
        ASSERT_EQ(mobs::kRows[mob.targets + 1].type_count, 1);
        EXPECT_EQ(mobs::kTypes[mobs::kRows[mob.targets + 1].types], et::kIronGolem);
        EXPECT_EQ(mob.max_head_x, 0);  // getMaxHeadXRot
        EXPECT_EQ(mob.baby[0], 0.0f);  // canBeABaby: "return false"
        EXPECT_FALSE(mob.in_part);
        EXPECT_FALSE(mob.peaceful);
    }
}
