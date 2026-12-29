// SPDX-License-Identifier: GPL-3.0-or-later
// The frostbite, of what asks no game: its rows against what the 26.4 jar says (Zombie.registerGoals,
// Frostbite.addBehaviourGoals), how often who fights hand to hand hits (MeleeAttackGoal's attackInterval), how hard its ball hits
// (IceBall.getDamage, worked out by hand), and that powder snow does not hold it (Frostbite.makeStuckInBlock).
#include <gtest/gtest.h>

#include <vector>

#include "../states.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "proto/registries.hpp"
#include "server/entities/combat.hpp"
#include "world/dimension.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace et = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

const mobs::Mob& mob(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }

}  // namespace

TEST(Frostbite, HasTheGoalsOfItsClass) {
    const mobs::Mob& it = mob(et::kFrostbite);
    std::vector<std::pair<int, int>> goals;
    for (u32 i = it.goals; i < it.goals + u32{it.goal_count}; ++i)
        goals.emplace_back(mobs::kRows[i].priority, mobs::kRows[i].kind);
    // (No spear, no way through a village, and a stroll that minds no water. The last it has while it may break doors.)
    EXPECT_EQ(goals, (std::vector<std::pair<int, int>>{{4, mobs::kGoalZombieAttackTurtleEgg},
                                                       {8, mobs::kGoalLookAtPlayer},
                                                       {8, mobs::kGoalRandomLookAround},
                                                       {1, mobs::kGoalRangedZombieRangedAttack},
                                                       {2, mobs::kGoalRangedZombieMeleeAttack},
                                                       {3, mobs::kGoalRandomStroll},
                                                       {1, mobs::kGoalBreakDoor}}));
    EXPECT_TRUE(it.classes & mobs::kClassZombie);
    EXPECT_TRUE(it.classes & mobs::kClassRangedZombie);
}

TEST(Frostbite, HitsOnceInThirtyTicksAndAllOthersInTwenty) {
    u32 fighters = 0;
    for (const mobs::GoalRow& row : mobs::kRows) {
        switch (row.kind) {
            case mobs::kGoalMeleeAttack:
            case mobs::kGoalZombieAttack:
            case mobs::kGoalSpiderAttack:
            case mobs::kGoalSkeletonMelee:
            case mobs::kGoalDrownedAttack:
            case mobs::kGoalBeeAttack: EXPECT_EQ(row.n, 20) << row.name; break;
            case mobs::kGoalRangedZombieMeleeAttack: EXPECT_EQ(row.n, 30); break;
            default: continue;
        }
        ++fighters;
    }
    EXPECT_GT(fighters, 20u);
}

TEST(Frostbite, ItsBallHitsAsHardAsItIsFast) {
    // ceil(speed * 1.3f), in float
    using server::hit::ice_ball_damage;
    EXPECT_EQ(ice_ball_damage(0.0, 0.0, 0.0), 0.0f);
    EXPECT_EQ(ice_ball_damage(0.0, -0.01, 0.0), 1.0f);
    EXPECT_EQ(ice_ball_damage(1.5, 0.0, 0.0), 2.0f);  // 1.95: as a player throws it
    EXPECT_EQ(ice_ball_damage(1.6, 0.0, 0.0), 3.0f);  // 2.08: as a frostbite does, and has it close by
    EXPECT_EQ(ice_ball_damage(3.0, 0.0, 4.0), 7.0f);  // 6.5
    EXPECT_EQ(ice_ball_damage(1.0e300, 0.0, 0.0), 2147483648.0f);
}

TEST(Frostbite, PowderSnowDoesNotHoldIt) {
    world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
    world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    for (i32 x = 2; x < 9; ++x)
        for (i32 y = -60; y < -57; ++y) dim.set_block(x, y, 5, state_of("minecraft:powder_snow"));
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    phys::Steer steer;
    steer.zza = steer.speed = 0.21f;  // (walking east: yaw -90)
    const auto goes = [&](u32 type) {
        const phys::Kind& kind = phys::living_kind(type);
        phys::Motion m{{3.5, -60.0, 5.5}, {0, 0, 0}};
        phys::Body b;
        for (u32 tick = 0; tick < 10; ++tick) {
            EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            phys::living_move(world, kind, m, b, steer, -90.0f);
        }
        EXPECT_TRUE(b.in_powder_snow) << type;
        EXPECT_EQ(b.stuck[0] != 0.0, type == et::kZombie) << type;
        return m.pos[0];
    };
    // (Entity.move: "movement.multiply(stuckSpeedMultiplier); setDeltaMovement(Vec3.ZERO)" - nothing of a step is left for the
    // next.)
    EXPECT_GT(goes(et::kFrostbite) - 3.5, 1.5 * (goes(et::kZombie) - 3.5));
}
