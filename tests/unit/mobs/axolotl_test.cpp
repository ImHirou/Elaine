// SPDX-License-Identifier: GPL-3.0-or-later
// What of an axolotl is tables: what it is at by what it remembers (tools/mcgen/mobs/axolotl.py under the engine of
// ai/brain.hpp), what it tries when it idles, whom it is after, how it turns, where it spawns - each beside what the 26.3 jar
// says, written out here by hand. What it does in a game is tests/integration/scenarios/axolotl.py's, what a vanilla server shows
// of the same tools/vanilla/mob_steps/axolotl.py's; how it moves in water swim_test.cpp's.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../states.hpp"
#include "ai/brain.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

const mobs::Mob& axolotl() { return mobs::kMobs[mobs::kMobOf[entity_type::kAxolotl]]; }

struct Draws {
    u32 next_int(u32) { return 0; }
};

// Its brain as server/mobs/brains.cpp lays one out, with sixty-four bytes for each row's state.
struct AxolotlBrain {
    static constexpr usize kState = 64;
    const mobs::Brain& type = mobs::kBrains[axolotl().brain];
    ai::BrainDef def{};
    std::vector<u16> row_state;
    std::vector<u64> storage;
    AxolotlBrain() {
        def.type = &type;
        def.rows = {mobs::kBehaviorRows + type.rows, type.row_count};
        def.sensors = {mobs::kSensorRows + type.sensors, type.sensor_count};
        def.activities = {mobs::kActivityRows + type.activities, type.activity_count};
        def.conditions = mobs::kConditions, def.memory_lists = mobs::kMemoryLists;
        usize at = (sizeof(ai::Brain) + 7u) & ~usize{7};
        def.sensors_at = static_cast<u16>(at);
        at = (at + type.sensor_count * sizeof(i16) + 7u) & ~usize{7};
        def.memories_at = static_cast<u16>(at);
        at += type.memory_count * sizeof(ai::Memory);
        for (u32 r = 0; r < type.row_count; ++r) row_state.push_back(static_cast<u16>(at)), at += kState;
        def.row_state = row_state.data();
        def.size = static_cast<u16>(at);
        storage.resize(at / 8 + 1);
        Draws draws;
        ai::brain_init(brain(), def, 0, draws);
    }
    ai::Brain& brain() { return *reinterpret_cast<ai::Brain*>(storage.data()); }
    // "brain.setActiveActivityToFirstValid(ImmutableList.of(PLAY_DEAD, FIGHT, IDLE))", and what it is at then.
    u32 at() {
        ai::set_active_to_first_valid(brain(), def, {type.update, type.update_count});
        return ai::active_non_core(brain());
    }
};

std::vector<u32> sorted(std::vector<u32> list) {
    std::sort(list.begin(), list.end());
    return list;
}

}  // namespace

// It fights whoever it is after, and plays dead before it fights - and whichever it leaves, what it was that for is forgotten:
// "ActivityData.create(FIGHT, 0, .., ATTACK_TARGET)", "ActivityData.create(PLAY_DEAD, .., Set.of(PLAY_DEAD_TICKS present),
// Set.of(PLAY_DEAD_TICKS))".
TEST(Axolotl, PlaysDeadBeforeItFights) {
    AxolotlBrain a;
    ai::Brain& b = a.brain();
    const ai::BrainDef& d = a.def;
    EXPECT_EQ(ai::active_non_core(b), mobs::kActivityIdle);  // (as every brain is made)
    EXPECT_EQ(a.at(), mobs::kActivityIdle);
    ai::set_entity(b, d, mobs::kMemoryAttackTarget, 7);
    EXPECT_EQ(a.at(), mobs::kActivityFight);
    ai::set_number(b, d, mobs::kMemoryPlayDeadTicks, 200);
    EXPECT_EQ(a.at(), mobs::kActivityPlayDead);
    EXPECT_FALSE(ai::has_memory(b, d, mobs::kMemoryAttackTarget));
    // (ValidatePlayDead ends it: "body.getBrain().useDefaultActivity()".)
    ai::use_default_activity(b, d);
    EXPECT_EQ(ai::active_non_core(b), mobs::kActivityIdle);
    EXPECT_FALSE(ai::has_memory(b, d, mobs::kMemoryPlayDeadTicks));
    EXPECT_EQ(a.at(), mobs::kActivityIdle);
}

// initIdleActivity's last: "new GateBehavior<>(ImmutableMap.of(WALK_TARGET, VALUE_ABSENT), ImmutableSet.of(), ORDERED, TRY_ALL,
// ..)", of five - it strolls on land alone ("RandomStroll.stroll(0.15f, false)").
TEST(Axolotl, IdlesByAGateThatTriesAll) {
    const mobs::Brain& brain = mobs::kBrains[axolotl().brain];
    const mobs::BehaviorRow* rows = mobs::kBehaviorRows + brain.rows;
    u32 gates = 0, chosen = 0;
    for (u32 r = 0; r < brain.top; ++r) {
        const mobs::BehaviorRow& gate = rows[r];
        if (gate.shape != mobs::kShapeGate) continue;
        EXPECT_EQ(gate.activity, mobs::kActivityIdle);
        std::vector<std::pair<u32, u32>> children;  // (kind, weight)
        for (u32 i = 0; i < gate.child_count; ++i)
            children.push_back({rows[gate.children + i].kind, rows[gate.children + i].weight});
        using Listed = std::vector<std::pair<u32, u32>>;
        if (gate.bits & mobs::kRowRunOne) {
            ++chosen;
            EXPECT_EQ(children,
                      (Listed{{mobs::kBehaviorAxolotlFollowTemptation, 1}, {mobs::kBehaviorAxolotlBabyFollowAdult, 1}}));
            continue;
        }
        ++gates;
        EXPECT_EQ(gate.bits & mobs::kRowShuffled, 0);
        EXPECT_EQ(gate.condition_count, 1u);
        EXPECT_EQ(children, (Listed{{mobs::kBehaviorRandomSwim, 2},
                                    {mobs::kBehaviorRandomStroll, 2},
                                    {mobs::kBehaviorAxolotlWalkTargetFromLookTarget, 3},
                                    {mobs::kBehaviorTriggerIf, 5},
                                    {mobs::kBehaviorTriggerIf, 5}}));
        EXPECT_EQ(rows[gate.children + 1].pre, mobs::kPreOutOfWater);
        EXPECT_EQ(rows[gate.children + 1].f[0], 0.15f);
        EXPECT_EQ(rows[gate.children + 3].pre, mobs::kPreInWater);
        EXPECT_EQ(rows[gate.children + 4].pre, mobs::kPreOnGround);
    }
    EXPECT_EQ(gates, 1u);
    EXPECT_EQ(chosen, 1u);
}

// data/minecraft/tags/entity_type/axolotl_always_hostiles.json and axolotl_hunt_targets.json.
TEST(Axolotl, IsAfterWhatHuntsAndWhatSwims) {
    EXPECT_EQ(std::vector<u32>(std::begin(mobs::axolotl::kAlwaysHostiles), std::end(mobs::axolotl::kAlwaysHostiles)),
              sorted({entity_type::kDrowned, entity_type::kGuardian, entity_type::kElderGuardian}));
    EXPECT_EQ(std::vector<u32>(std::begin(mobs::axolotl::kHuntTargets), std::end(mobs::axolotl::kHuntTargets)),
              sorted({entity_type::kTropicalFish, entity_type::kPufferfish, entity_type::kSalmon, entity_type::kCod,
                      entity_type::kSquid, entity_type::kGlowSquid, entity_type::kTadpole}));
}

// "super(axolotl, 85, 10, 0.1f, 0.5f, false)" and "super(axolotl, 20)" of its two controls, getMaxHeadXRot and getMaxHeadYRot:
// 1 - it looks with its whole body -, BABY_DIMENSIONS "scalable(0.375f, 0.21f).withEyeHeight(0.09375f)", and that it goes when it
// is far from everybody ("removeWhenFarAway"), which no other animal does.
TEST(Axolotl, IsMadeAsItsConstructorSays) {
    const mobs::Mob& type = axolotl();
    EXPECT_EQ(type.smooth.max_turn_x, 85);
    EXPECT_EQ(type.smooth.max_turn_y, 10);
    EXPECT_EQ(type.smooth.in_water, 0.1f);
    EXPECT_EQ(type.smooth.outside_water, 0.5f);
    EXPECT_FALSE(type.smooth.gravity);
    EXPECT_EQ(type.smooth_look, 20);
    EXPECT_EQ(type.max_head_x, 1);
    EXPECT_EQ(type.max_head_y, 1);
    EXPECT_EQ(type.nav, mobs::kNavAmphibious);
    EXPECT_EQ(type.baby[0], 0.375f);
    EXPECT_EQ(type.baby[1], 0.21f);
    EXPECT_EQ(type.baby[2], 0.09375f);
    EXPECT_FALSE(type.stays);
    EXPECT_EQ(type.offspring, entity_type::kAxolotl);
}

// checkAxolotlSpawnRules: "level.getBlockState(pos.below()).is(BlockTags.AXOLOTLS_SPAWNABLE_ON)", which is clay, in water - and
// the lush caves alone list it, four to six together, of a category of its own.
TEST(Axolotl, SpawnsOverClayInLushCaves) {
    namespace sp = proto::gen::spawning;
    namespace biome = proto::reg::worldgen_biome;
    const sp::Type& type = sp::kTypes[entity_type::kAxolotl];
    EXPECT_NE(mobs::kMobOf[entity_type::kAxolotl], mobs::kNoMob);
    EXPECT_TRUE(type.flags & sp::kNatural);
    EXPECT_EQ(type.category, sp::kAxolotls);
    EXPECT_EQ(type.placement, sp::kInWater);
    ASSERT_EQ(type.on_count, 1);
    EXPECT_EQ(sp::kBlocks[type.on], world::block_of(state_of("minecraft:clay")));
    u32 lists = 0;
    for (u32 b = 0; b < biome::kCount; ++b) {
        const sp::List& list = sp::kSpawns[b][sp::kAxolotls];
        for (u32 i = 0; i < list.count; ++i) {
            const sp::Entry& e = sp::kEntries[list.first + i];
            ++lists;
            EXPECT_EQ(b, biome::kLushCaves) << biome::kNames[b];
            EXPECT_EQ(e.type, entity_type::kAxolotl);
            EXPECT_EQ(e.weight, 10);
            EXPECT_EQ(e.min, 4);
            EXPECT_EQ(e.max, 6);
        }
    }
    EXPECT_EQ(lists, 1u);
}
