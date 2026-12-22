// SPDX-License-Identifier: GPL-3.0-or-later
// What of a frog is tables and arithmetic: what it is at by what it remembers (the brain's rows of gen_brains.BRAINS under
// the engine of ai/brain.hpp), which landing it asks about next (ai/long_jump.hpp), the kind a biome gives it, whom it
// eats, where it spawns - each beside what the 26.3 jar says, written out here by hand. What it does in a game is the integration
// suite's (a_frog_catches_a_slime and those behind it), what a vanilla server shows of the same tools/vanilla/mob_probe.py's,
// part frog; how it finds its way amphibious_test.cpp's.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "ai/brain.hpp"
#include "ai/long_jump.hpp"
#include "world/block.hpp"

#include "states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace reg = proto::reg;

const mobs::Mob& frog() { return mobs::kMobs[mobs::kMobOf[entity_type::kFrog]]; }

struct Draws {
    u32 next_int(u32) { return 0; }
};

// A frog's brain as server/mobs/brains.cpp lays one out, with sixty-four bytes for each row's state.
struct FrogBrain {
    static constexpr usize kState = 64;
    const mobs::Brain& type = mobs::kBrains[frog().brain];
    ai::BrainDef def{};
    std::vector<u16> row_state;
    std::vector<u64> storage;
    FrogBrain() {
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
    // FrogAi.updateActivity, and what it is at then.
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

// "setActiveActivityToFirstValid(ImmutableList.of(TONGUE, LAY_SPAWN, LONG_JUMP, SWIM, IDLE))": the tongue is for whoever has
// a target; it lays if it is pregnant and does not leap this moment; it leaps on land, unless it is tempted, in love, or did
// lately; it swims in water; and idles out of it.
TEST(Frog, IsAtTheFirstThingItsMemoriesAllow) {
    FrogBrain f;
    ai::Brain& b = f.brain();
    const ai::BrainDef& d = f.def;
    EXPECT_EQ(ai::active_non_core(b), mobs::kActivityIdle);  // (as every brain is made)
    EXPECT_EQ(f.at(), mobs::kActivityLongJump);
    ai::set_number(b, d, mobs::kMemoryLongJumpCooldownTicks, 100);
    EXPECT_EQ(f.at(), mobs::kActivityIdle);
    ai::set_unit(b, d, mobs::kMemoryIsInWater);
    EXPECT_EQ(f.at(), mobs::kActivitySwim);
    ai::erase_memory(b, d, mobs::kMemoryLongJumpCooldownTicks);
    EXPECT_EQ(f.at(), mobs::kActivitySwim);
    ai::set_unit(b, d, mobs::kMemoryIsPregnant);
    EXPECT_EQ(f.at(), mobs::kActivityLaySpawn);
    ai::set_entity(b, d, mobs::kMemoryAttackTarget, 7);
    EXPECT_EQ(f.at(), mobs::kActivityTongue);
    // Its target goes with the activity ("ActivityData.create(TONGUE, 0, .., ATTACK_TARGET)" erases it when another takes its
    // place) - which nothing here makes it leave but that the target is gone.
    ai::erase_memory(b, d, mobs::kMemoryAttackTarget);
    EXPECT_EQ(f.at(), mobs::kActivityLaySpawn);
    // On land, with none of it: tempted and in love it stays about; in the middle of a leap it neither lays nor idles.
    ai::erase_memory(b, d, mobs::kMemoryIsInWater);
    ai::erase_memory(b, d, mobs::kMemoryIsPregnant);
    EXPECT_EQ(f.at(), mobs::kActivityLongJump);
    ai::set_entity(b, d, mobs::kMemoryTemptingPlayer, 7);
    EXPECT_EQ(f.at(), mobs::kActivityIdle);
    ai::erase_memory(b, d, mobs::kMemoryTemptingPlayer);
    ai::set_entity(b, d, mobs::kMemoryBreedTarget, 7);
    EXPECT_EQ(f.at(), mobs::kActivityIdle);
    ai::erase_memory(b, d, mobs::kMemoryBreedTarget);
    ai::set_unit(b, d, mobs::kMemoryIsPregnant);
    ai::set_flag(b, d, mobs::kMemoryLongJumpMidJump, true);
    EXPECT_EQ(f.at(), mobs::kActivityLongJump);
    // A leap that ends in water: none of the five is one it may be at, and it stays at what it was.
    ai::set_unit(b, d, mobs::kMemoryIsInWater);
    EXPECT_EQ(f.at(), mobs::kActivityLongJump);
    ai::erase_memory(b, d, mobs::kMemoryLongJumpMidJump);
    EXPECT_EQ(f.at(), mobs::kActivityLaySpawn);
}

// What its activities try in water is a GateBehavior that tries every one of its children in their order; on land it is one
// of a RunOne's, by weight: to croak, three times in seven.
TEST(Frog, SwimsByOneGateAndIdlesByAnother) {
    const mobs::Brain& brain = mobs::kBrains[frog().brain];
    const mobs::BehaviorRow* rows = mobs::kBehaviorRows + brain.rows;
    u32 swims = 0, idles = 0, lays = 0;
    for (u32 r = 0; r < brain.top; ++r) {
        const mobs::BehaviorRow& gate = rows[r];
        if (gate.shape != mobs::kShapeGate) continue;
        std::vector<std::pair<u32, u32>> children;  // (kind, weight)
        for (u32 i = 0; i < gate.child_count; ++i)
            children.push_back({rows[gate.children + i].kind, rows[gate.children + i].weight});
        const u32 policy = gate.bits & (mobs::kRowShuffled | mobs::kRowRunOne);
        using Listed = std::vector<std::pair<u32, u32>>;
        if (gate.activity == mobs::kActivitySwim) {
            ++swims;
            EXPECT_EQ(policy, 0u);
            EXPECT_EQ(children, (Listed{{mobs::kBehaviorRandomSwim, 1},
                                        {mobs::kBehaviorRandomStroll, 1},
                                        {mobs::kBehaviorSetWalkTargetFromLookTarget, 1},
                                        {mobs::kBehaviorTriggerIf, 5}}));
            EXPECT_EQ(rows[gate.children + 3].pre, mobs::kPreInWater);
        } else if (gate.activity == mobs::kActivityIdle) {
            ++idles;
            EXPECT_EQ(policy, mobs::kRowShuffled | mobs::kRowRunOne);
            EXPECT_EQ(children, (Listed{{mobs::kBehaviorRandomStroll, 1},
                                        {mobs::kBehaviorSetWalkTargetFromLookTarget, 1},
                                        {mobs::kBehaviorCroak, 3},
                                        {mobs::kBehaviorTriggerIf, 2}}));
            EXPECT_EQ(rows[gate.children + 3].pre, mobs::kPreOnGround);
        } else {
            ++lays;
            EXPECT_EQ(gate.activity, mobs::kActivityLaySpawn);
            EXPECT_EQ(policy, mobs::kRowShuffled | mobs::kRowRunOne);
            EXPECT_EQ(gate.condition_count, 0u);  // (it may croak on its way: this one asks for no memory)
        }
    }
    EXPECT_EQ(swims, 1u);
    EXPECT_EQ(idles, 1u);
    EXPECT_EQ(lays, 1u);
}

// "new LongJumpMidJump(TIME_BETWEEN_LONG_JUMPS, ..)" and "new LongJumpToPreferredBlock<>(TIME_BETWEEN_LONG_JUMPS, 2, 4,
// 3.5714288f, ..)", with UniformInt.of(100, 140): two blocks up and down, four to every side, and 3.5714288 times the 0.42 of
// its JUMP_STRENGTH at the most.
TEST(Frog, LeapsFourBlocksAtTheMost) {
    const mobs::Brain& brain = mobs::kBrains[frog().brain];
    u32 seen = 0;
    for (u32 r = brain.rows; r < brain.rows + brain.row_count; ++r) {
        const mobs::BehaviorRow& row = mobs::kBehaviorRows[r];
        if (row.activity != mobs::kActivityLongJump) continue;
        ++seen;
        EXPECT_EQ(row.n[0], 100);
        EXPECT_EQ(row.n[1], 140);
        if (row.kind == mobs::kBehaviorLongJumpMidJump) {
            EXPECT_EQ(row.max_duration, 100);  // LongJumpMidJump.TIME_OUT_DURATION
            continue;
        }
        ASSERT_EQ(row.kind, mobs::kBehaviorLongJumpToPreferredBlock);
        EXPECT_EQ(row.max_duration, 200);  // LongJumpToRandomPos.TIME_OUT_DURATION
        EXPECT_EQ(row.f[0], 3.5714288f);
        EXPECT_EQ(row.f[1], 2.0f);
        EXPECT_EQ(row.f[2], 4.0f);
    }
    EXPECT_EQ(seen, 2u);
}

// LongJumpToPreferredBlock.getJumpCandidate, "currentlyWantingPreferredOnes": the candidates are drawn one after another
// until one is over what it prefers. When there is none left, the first of the others is what it gets - and with that
// pickCandidate is through, for jumpCandidates is empty.
TEST(Frog, WantsWhatItPrefersBeforeAnythingElse) {
    using proto::BlockPos;
    const BlockPos mob{3, -60, -7};
    // Everything about it but its own block, as the same draws hand it out every time: 9 x 5 x 9 less one.
    std::mt19937 random(11);
    u32 draws = 0;
    const auto draw = [&](u32 bound) {
        ++draws;
        return static_cast<u32>(random() % bound);
    };
    std::vector<BlockPos> drawn;
    for (ai::JumpCandidates all(mob, 2, 4); !all.empty();) drawn.push_back(all.take(draw));
    ASSERT_EQ(drawn.size(), 404u);
    const BlockPos pad = drawn[100];
    const auto over_the_pad = [&](BlockPos p) { return p == pad; };
    BlockPos pos{};
    {
        random.seed(11), draws = 0;
        ai::JumpCandidates left(mob, 2, 4);
        ai::PreferredJumps wanted;
        ASSERT_TRUE(wanted.next(left, draw, over_the_pad, pos));
        EXPECT_EQ(pos, pad);
        EXPECT_EQ(draws, 101u);
        EXPECT_FALSE(left.empty());
        // It could not land there, and there is no other: all the rest is drawn, and it gets the very first.
        ASSERT_TRUE(wanted.next(left, draw, over_the_pad, pos));
        EXPECT_EQ(pos, drawn[0]);
        EXPECT_EQ(draws, 404u);
        EXPECT_TRUE(left.empty());
        EXPECT_FALSE(wanted.next(left, draw, over_the_pad, pos));
    }
    {
        random.seed(11);
        ai::JumpCandidates left(mob, 2, 4);
        ai::PreferredJumps wanted;
        ASSERT_TRUE(wanted.next(left, draw, [](BlockPos) { return false; }, pos));
        EXPECT_EQ(pos, drawn[0]);
        EXPECT_TRUE(left.empty());
    }
}

// What a_frog_leaps_onto_a_lily_pad and the probe's "a frog leaps" rest on: four blocks east of where it stands and as high,
// under a roof three blocks over its feet, it leaps at 65 degrees and at none of the other three. The middle of the block is
// half a block higher than its feet, and it comes down half a block short of that: r = 3.5, y = 0.5, "r2 * g / (r * sin(2 * a)
// - 2 * y * cos(a)^2)" = 0.98 / (3.5 * sin 130 - cos(65)^2) = 0.391601, v0 = 0.625780 - along the ground 0.264467, up
// 0.567150, and of both nineteen twentieths. It rises by v0y^2 / 2g = 2.01 blocks, and at 70 degrees by 2.54.
TEST(Frog, LeapsUnderARoofAtOneAngleAlone) {
    const entity_type::Info& info = entity_type::kInfo[entity_type::kFrog];
    const double from[3] = {10.5, -51, 9.5}, to[3] = {14.5, -50.5, 9.5};
    const auto under = [](const world::Aabb& box) { return box.max[1] <= -48.0; };
    double v[3] = {};
    for (const i32 angle : {80, 75, 70, 65})
        EXPECT_EQ(ai::jump_vector(from, to, 1.5f, angle, 0.08, info.width, info.height, under, v), angle == 65) << angle;
    EXPECT_NEAR(v[0], 0.251243, 1e-5);
    EXPECT_NEAR(v[1], 0.538792, 1e-5);
    EXPECT_NEAR(v[2], 0.0, 1e-12);
}

// data/minecraft/tags/worldgen/biome/spawns_warm_variant_frogs.json and spawns_cold_variant_frogs.json: warm in the desert, a
// mangrove swamp, a warm ocean, the jungles, the savannas, the badlands and all of the nether; cold in the snow, on the
// frozen rivers and oceans, in the deep dark and all of the end; and in any other biome temperate.
TEST(Frog, ItsKindIsItsBiomes) {
    namespace biome = reg::worldgen_biome;
    namespace kind = reg::frog_variant;
    static_assert(std::size(mobs::kFrogVariantOf) == biome::kCount);
    for (const u32 b : {biome::kDesert, biome::kMangroveSwamp, biome::kWarmOcean, biome::kJungle, biome::kBambooJungle,
                        biome::kSavannaPlateau, biome::kBadlands, biome::kNetherWastes, biome::kWarpedForest})
        EXPECT_EQ(mobs::kFrogVariantOf[b], kind::kWarm) << biome::kNames[b];
    for (const u32 b : {biome::kSnowyPlains, biome::kIceSpikes, biome::kGrove, biome::kSnowyTaiga, biome::kFrozenRiver,
                        biome::kDeepFrozenOcean, biome::kDeepDark, biome::kTheEnd, biome::kEndHighlands})
        EXPECT_EQ(mobs::kFrogVariantOf[b], kind::kCold) << biome::kNames[b];
    for (const u32 b : {biome::kSwamp, biome::kPlains, biome::kForest, biome::kRiver, biome::kTaiga, biome::kColdOcean,
                        biome::kLukewarmOcean, biome::kLushCaves})
        EXPECT_EQ(mobs::kFrogVariantOf[b], kind::kTemperate) << biome::kNames[b];
}

// data/minecraft/tags/entity_type/frog_food.json: a slime and a magma cube.
TEST(Frog, EatsTheTwoCubes) {
    EXPECT_EQ(std::vector<u32>(std::begin(mobs::kFrogEats), std::end(mobs::kFrogEats)),
              sorted({entity_type::kSlime, entity_type::kMagmaCube}));
}

// Frog.checkFrogSpawnRules: "level.getBlockState(pos.below()).is(BlockTags.FROGS_SPAWNABLE_ON) && isBrightEnoughToSpawn(level,
// pos)" - and the two swamps list it: weight 10, two to five of them.
TEST(Frog, SpawnsInTheSwamps) {
    namespace sp = proto::gen::spawning;
    namespace biome = reg::worldgen_biome;
    const sp::Type& type = sp::kTypes[entity_type::kFrog];
    EXPECT_NE(mobs::kMobOf[entity_type::kFrog], mobs::kNoMob);  // it has a mind ...
    EXPECT_TRUE(type.flags & sp::kNatural);                     // ... and its rule is entered: both make it spawn
    EXPECT_EQ(type.category, sp::kCreature);
    EXPECT_EQ(type.placement, sp::kOnGround);
    EXPECT_EQ(type.rule, sp::kRuleBrightOn);
    EXPECT_EQ(type.walk, sp::kWalkAnimal);
    std::vector<u32> on, tag;
    for (u32 i = 0; i < type.on_count; ++i) on.push_back(sp::kBlocks[type.on + i]);
    for (const char* name : {"grass_block", "mud", "mangrove_roots", "muddy_mangrove_roots"})
        tag.push_back(world::block_of(state_of(std::string("minecraft:") + name)));
    EXPECT_EQ(sorted(on), sorted(tag));
    u32 lists = 0;
    for (u32 b = 0; b < biome::kCount; ++b) {
        const sp::List& creatures = sp::kSpawns[b][sp::kCreature];
        for (u32 i = 0; i < creatures.count; ++i) {
            const sp::Entry& e = sp::kEntries[creatures.first + i];
            if (e.type != entity_type::kFrog) continue;
            ++lists;
            EXPECT_TRUE(b == biome::kSwamp || b == biome::kMangroveSwamp) << biome::kNames[b];
            EXPECT_EQ(e.weight, 10);
            EXPECT_EQ(e.min, 2);
            EXPECT_EQ(e.max, 5);
        }
    }
    EXPECT_EQ(lists, 2u);
}
