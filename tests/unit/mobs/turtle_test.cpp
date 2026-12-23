// SPDX-License-Identifier: GPL-3.0-or-later
// The turtle, as far as it needs no game: its goals and what its class says of itself (Turtle.registerGoals, its constructor,
// BABY_DIMENSIONS), what it shows (HAS_EGG, LAYING_EGG), the scute of one that has grown up (gameplay/turtle_grow), and where it
// spawns (Turtle.checkTurtleSpawnRules, the biomes' lists). From the 26.3 jar.
#include <gtest/gtest.h>

#include <iterator>

#include "entity/store.hpp"
#include "item/stack.hpp"
#include "server/items/loot.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace ed = proto::gen::entity_data;
namespace et = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace sp = proto::gen::spawning;

namespace {

const mobs::Mob& turtle() { return mobs::kMobs[mobs::kMobOf[et::kTurtle]]; }

}  // namespace

TEST(Turtle, ItsGoalsAreTheOnesItsClassAdds) {
    ASSERT_NE(mobs::kMobOf[et::kTurtle], mobs::kNoMob);
    struct Of {
        const char* name;
        u8 priority, flags, bits;
        double speed;
    };
    constexpr u8 kMove = mobs::kFlagMove, kLook = mobs::kFlagLook, kJump = mobs::kFlagJump, kEvery = mobs::kRowEveryTick;
    // (Its way home and its travels set no flag: they run beside whatever else it does. A MoveToBlockGoal asks for every tick.)
    static constexpr Of kGoals[] = {
        {"TurtlePanicGoal", 0, kMove, 0, 1.2},
        {"TurtleBreedGoal", 1, kMove | kLook, 0, 1.0},
        {"TurtleLayEggGoal", 1, kMove | kJump, kEvery, 1.0},
        {"TemptGoal", 2, kMove | kLook, 0, 1.1},
        {"TurtleGoToWaterGoal", 3, kMove | kJump, kEvery, 1.0},
        {"TurtleGoHomeGoal", 4, 0, 0, 1.0},
        {"TurtleTravelGoal", 7, 0, 0, 1.0},
        {"LookAtPlayerGoal", 8, kLook, 0, 0.0},
        {"TurtleRandomStrollGoal", 9, kMove, 0, 1.0},
    };
    ASSERT_EQ(turtle().goal_count, std::size(kGoals));
    EXPECT_EQ(turtle().target_count, 0);
    for (usize i = 0; i < std::size(kGoals); ++i) {
        const mobs::GoalRow& row = mobs::kRows[turtle().goals + i];
        EXPECT_STREQ(row.name, kGoals[i].name);
        EXPECT_EQ(row.priority, kGoals[i].priority) << row.name;
        EXPECT_EQ(row.flags, kGoals[i].flags) << row.name;
        EXPECT_EQ(row.bits, kGoals[i].bits) << row.name;
        EXPECT_EQ(row.speed, kGoals[i].speed) << row.name;
    }
    EXPECT_EQ(mobs::kRows[turtle().goals + 8].n, 100);  // "new TurtleRandomStrollGoal(this, 1.0, 100)"
    // What it is tempted by, and is fed, is seagrass alone (#turtle_food).
    const mobs::GoalRow& tempt = mobs::kRows[turtle().goals + 3];
    ASSERT_EQ(tempt.item_count, 1);
    EXPECT_EQ(mobs::kItems[tempt.items], proto::gen::item::kSeagrass);
    ASSERT_EQ(turtle().food_count, 1);
    EXPECT_EQ(mobs::kItems[turtle().food], proto::gen::item::kSeagrass);
}

TEST(Turtle, AYoungOneIsThreeTenthsOfIt) {
    // BABY_DIMENSIONS: "EntityTypes.TURTLE.getDimensions()...scale(0.3f)", its eyes with the rest.
    const et::Info& grown = et::kInfo[et::kTurtle];
    EXPECT_EQ(turtle().baby[0], grown.width * 0.3f);
    EXPECT_EQ(turtle().baby[1], grown.height * 0.3f);
    EXPECT_EQ(turtle().baby[2], grown.eye_height * 0.3f);
    EXPECT_EQ(turtle().offspring, et::kTurtle);
    EXPECT_EQ(turtle().nav, mobs::kNavTurtle);
    EXPECT_EQ(turtle().move_control, mobs::kControlOwn);  // (it never goes back to waiting: it rests by its path)
    EXPECT_EQ(turtle().ambient_interval, 200);
    EXPECT_FALSE(turtle().in_part);
    EXPECT_TRUE(turtle().stays);
}

TEST(Turtle, ItShowsItsEggAndItsDigging) {
    // SynchedEntityData.defineId: HAS_EGG and LAYING_EGG, behind AgeableMob's two (16, 17), both booleans that begin as no.
    EXPECT_EQ(ed::turtle::kHasEgg, 18u);
    EXPECT_EQ(ed::turtle::kLayingEgg, 19u);
    entity::Store store{4};
    entity::Store::Moves moved;
    const u32 row = store.create(et::kTurtle, false, Uuid{7, 1}, 0, 64, 0, 0, 0, moved);
    store.dirty[row] = 0;
    EXPECT_EQ(store.shown(row, ed::turtle::kHasEgg), 0);
    EXPECT_FALSE(store.set_shown(row, ed::turtle::kHasEgg, 0));
    EXPECT_EQ(store.dirty[row], 0u);
    EXPECT_TRUE(store.set_shown(row, ed::turtle::kHasEgg, 1));
    EXPECT_EQ(store.dirty[row], 1u << 18);
    EXPECT_EQ(store.shown(row, ed::turtle::kLayingEgg), 0);
    EXPECT_TRUE(store.set_shown(row, ed::turtle::kLayingEgg, 1));
    EXPECT_EQ(store.dirty[row], 1u << 18 | 1u << 19);
}

TEST(Turtle, OneThatHasGrownUpLeavesAScute) {
    // gameplay/turtle_grow: one roll of one entry, with no function and no condition - and nothing drawn for it.
    const item::ItemStack nothing;
    server::loot::Context ctx{world::kAir,
                              &nothing,
                              true,
                              nullptr,
                              [](void*, i32) { return world::kAir; },
                              [](void*) {
                                  ADD_FAILURE() << "a float is drawn";
                                  return 0.0f;
                              },
                              [](void*, u32) {
                                  ADD_FAILURE() << "an int is drawn";
                                  return 0u;
                              }};
    server::loot::Who who;
    who.type = et::kTurtle;
    who.living = true;
    ctx.who[0] = &who;
    server::loot::Drop out[server::loot::kMaxDrops];
    ASSERT_EQ(server::loot::table_loot(ctx, proto::gen::loot::kTurtleGrow, out), 1u);
    EXPECT_EQ(out[0].item, proto::gen::item::kTurtleScute);
    EXPECT_EQ(out[0].count, 1);
}

// Turtle.checkTurtleSpawnRules: "pos.getY() < level.getSeaLevel() + 4 && TurtleEggBlock.onSand(level, pos) &&
// isBrightEnoughToSpawn(level, pos)". And whose creatures it is one of: a beach's, weight 5, two to five of them.
TEST(Turtle, ItSpawnsOnBeaches) {
    namespace biome = proto::reg::worldgen_biome;
    const sp::Type& type = sp::kTypes[et::kTurtle];
    EXPECT_TRUE(type.flags & sp::kNatural);  // (its rule is entered, and it has a mind: both make it spawn)
    EXPECT_EQ(type.category, sp::kCreature);
    EXPECT_EQ(type.placement, sp::kOnGround);
    EXPECT_EQ(type.rule, sp::kRuleTurtle);
    EXPECT_EQ(type.walk, sp::kWalkTurtle);
    ASSERT_EQ(type.on_count, std::size(proto::gen::attached::kSand));  // #sand
    u32 lists = 0;
    for (u32 b = 0; b < biome::kCount; ++b) {
        const sp::List& creatures = sp::kSpawns[b][sp::kCreature];
        for (u32 i = 0; i < creatures.count; ++i) {
            const sp::Entry& e = sp::kEntries[creatures.first + i];
            if (e.type != et::kTurtle) continue;
            ++lists;
            EXPECT_EQ(b, biome::kBeach);
            EXPECT_EQ(e.weight, 5);
            EXPECT_EQ(e.min, 2);
            EXPECT_EQ(e.max, 5);
        }
    }
    EXPECT_EQ(lists, 1u);
}
