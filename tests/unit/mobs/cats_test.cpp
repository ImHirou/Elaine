// SPDX-License-Identifier: GPL-3.0-or-later
// The cat and the ocelot, of what asks no game: their rows against what the 26.3 jar says
// (net.minecraft.world.entity.animal.feline: registerGoals, reassessTameGoals; cat_variant, cat_sound_variant, timeline/day.json,
// the tags) - read there by hand, not by the generator -, and how a body goes that stalks or sprints
// (LivingEntity.jumpFromGround, travelInWater; Entity.updateSwimming; MagmaBlock, SlimeBlock.stepOn).
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <string_view>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "server/mobs/class_hooks.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

#include "../states.hpp"

namespace {

namespace mobs = proto::gen::mobs;
namespace cats = proto::gen::mobs::cats;
namespace et = proto::gen::entity_type;
namespace reg = proto::reg;

const mobs::Mob& mob(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }
const mobs::GoalRow& goal(u32 type, u32 at) { return mobs::kRows[mob(type).goals + at]; }
const mobs::GoalRow& target(u32 type, u32 at) { return mobs::kRows[mob(type).targets + at]; }
template <usize N>
bool has(const unsigned short (&ids)[N], u32 id) {
    return std::binary_search(std::begin(ids), std::end(ids), static_cast<unsigned short>(id));
}
u32 block(std::string_view name) { return world::block_of(state_of(name)); }

struct Goal {
    int priority, kind;
    bool operator==(const Goal&) const = default;
};
std::vector<Goal> goals(u32 type) {
    std::vector<Goal> of;
    for (u32 i = 0; i < mob(type).goal_count; ++i) of.push_back({goal(type, i).priority, goal(type, i).kind});
    return of;
}

TEST(Cats, HaveTheGoalsOfTheirClasses) {
    // (The last of each is the one it has while it keeps away from players: avoidPlayersGoal, ocelotAvoidPlayersGoal.)
    EXPECT_EQ(goals(et::kCat), (std::vector<Goal>{{1, mobs::kGoalFloat},
                                                  {1, mobs::kGoalTamableAnimalPanic},
                                                  {2, mobs::kGoalSitWhenOrderedTo},
                                                  {3, mobs::kGoalCatRelaxOnOwner},
                                                  {4, mobs::kGoalCatTempt},
                                                  {5, mobs::kGoalCatLieOnBlock},
                                                  {6, mobs::kGoalFollowOwner},
                                                  {7, mobs::kGoalCatSitOnBlock},
                                                  {8, mobs::kGoalLeapAtTarget},
                                                  {9, mobs::kGoalOcelotAttack},
                                                  {10, mobs::kGoalBreed},
                                                  {11, mobs::kGoalWaterAvoidingRandomStroll},
                                                  {12, mobs::kGoalLookAtPlayer},
                                                  {4, mobs::kGoalCatAvoidEntity}}));
    EXPECT_EQ(goals(et::kOcelot), (std::vector<Goal>{{1, mobs::kGoalFloat},
                                                     {3, mobs::kGoalOcelotTempt},
                                                     {7, mobs::kGoalLeapAtTarget},
                                                     {8, mobs::kGoalOcelotAttack},
                                                     {9, mobs::kGoalBreed},
                                                     {10, mobs::kGoalWaterAvoidingRandomStroll},
                                                     {11, mobs::kGoalLookAtPlayer},
                                                     {4, mobs::kGoalOcelotAvoidEntity}}));
    for (const u32 type : {et::kCat, et::kOcelot}) {
        EXPECT_EQ(mob(type).late, 1);
        const mobs::GoalRow& away = goal(type, mob(type).goal_count - 1u);
        EXPECT_EQ(away.f[0], 16.0f);
        EXPECT_EQ(away.speed, 0.8);
        EXPECT_EQ(away.speed2, 1.33);
        ASSERT_EQ(away.type_count, 1);
        EXPECT_EQ(mobs::kTypes[away.types], et::kPlayer);
    }
    // CatRelaxOnOwnerGoal sets no flags: it runs beside whatever moves the cat. Its two of a block ask for every tick.
    EXPECT_EQ(goal(et::kCat, 3).flags, 0);
    const mobs::GoalRow &lies = goal(et::kCat, 5), &sits = goal(et::kCat, 7);
    EXPECT_EQ(lies.speed, 1.1);
    EXPECT_EQ(lies.n, 6);
    EXPECT_EQ(sits.speed, 0.8);
    EXPECT_EQ(sits.n, 1);
    EXPECT_TRUE(lies.bits & mobs::kRowEveryTick);
    EXPECT_TRUE(sits.bits & mobs::kRowEveryTick);
}

TEST(Cats, HuntWhatTheirClassesName) {
    const auto prey = [](u32 type, u32 at) {
        const mobs::GoalRow& row = target(type, at);
        return std::vector<u32>(mobs::kTypes + row.types, mobs::kTypes + row.types + row.type_count);
    };
    ASSERT_EQ(mob(et::kCat).target_count, 2);
    EXPECT_EQ(prey(et::kCat, 0), (std::vector<u32>{et::kRabbit}));
    EXPECT_EQ(prey(et::kCat, 1), (std::vector<u32>{et::kTurtle}));
    EXPECT_EQ(target(et::kCat, 0).n, 10);  // DEFAULT_RANDOM_INTERVAL, which NonTameRandomTargetGoal hands on
    ASSERT_EQ(mob(et::kOcelot).target_count, 2);
    EXPECT_EQ(prey(et::kOcelot, 0), (std::vector<u32>{et::kChicken}));
    EXPECT_EQ(prey(et::kOcelot, 1), (std::vector<u32>{et::kTurtle}));
}

// data/minecraft/cat_variant: ten that may be anywhere, all_black where the moon is full beside them - and in a witch's hut
// before them.
TEST(Cats, AreBlackInAHutAndByAFullMoon) {
    const auto of = [](bool hut, bool full) {
        const cats::Kinds& k = cats::kKinds[hut][full];
        return std::set<u32>(k.ids, k.ids + k.count);
    };
    const auto named = [](std::string_view name) {
        return static_cast<u32>(std::find(std::begin(reg::cat_variant::kNames), std::end(reg::cat_variant::kNames), name) -
                                std::begin(reg::cat_variant::kNames));
    };
    const u32 black = named("minecraft:all_black");
    ASSERT_LT(black, reg::cat_variant::kCount);
    EXPECT_EQ(of(true, false), std::set<u32>{black});
    EXPECT_EQ(of(true, true), std::set<u32>{black});
    EXPECT_EQ(of(false, true).size(), 11u);
    EXPECT_EQ(of(false, false).size(), 10u);
    EXPECT_FALSE(of(false, false).contains(black));
    EXPECT_EQ(cats::kBrightMoon, 0.9);  // (DimensionType.MOON_BRIGHTNESS_PER_PHASE: 1, 0.75, 0.5, ...)
    EXPECT_EQ(std::vector<u32>(std::begin(cats::kBlackIn), std::end(cats::kBlackIn)),
              std::vector<u32>{static_cast<u32>(proto::gen::worldgen::structure::id::kSwampHut)});
}

TEST(Cats, SoundAsTheirVariantAndTheirAge) {
    namespace s = proto::gen::sound;
    ASSERT_EQ(std::size(cats::kSounds), 2u);
    const cats::SoundSet &grown = cats::kSounds[reg::cat_sound_variant::kClassic][0],
                         &royal = cats::kSounds[reg::cat_sound_variant::kRoyal][0];
    EXPECT_EQ(grown.ambient, s::kEntityCatAmbient);
    EXPECT_EQ(grown.stray_ambient, s::kEntityCatStrayAmbient);
    EXPECT_EQ(grown.purr, s::kEntityCatPurr);
    EXPECT_EQ(grown.purreow, s::kEntityCatPurreow);
    EXPECT_EQ(grown.beg_for_food, s::kEntityCatBegForFood);
    EXPECT_EQ(grown.eat, s::kEntityCatEat);
    EXPECT_EQ(royal.hurt, s::kEntityCatRoyalHurt);
    EXPECT_EQ(royal.death, s::kEntityCatRoyalDeath);
    for (const auto& of : cats::kSounds) EXPECT_EQ(of[1].purr, s::kEntityBabyCatPurr);
    EXPECT_EQ(mob(et::kCat).ambient_interval, 120);
    EXPECT_EQ(mob(et::kOcelot).ambient_interval, 900);
    EXPECT_EQ(mob(et::kOcelot).ambient_sound, s::kEntityOcelotAmbient);
}

TEST(Cats, LieOnBedsAndSitOnThreeKindsOfBlock) {
    EXPECT_EQ(std::size(cats::kLieOn), 16u);  // #beds: none of straw
    EXPECT_FALSE(has(cats::kLieOn, block("minecraft:straw_bed")));
    EXPECT_EQ(std::size(cats::kSitOn), 18u);
    for (const std::string_view name : {"minecraft:chest", "minecraft:furnace", "minecraft:red_bed"})
        EXPECT_TRUE(has(cats::kSitOn, block(name)));
    for (const std::string_view name : {"minecraft:trapped_chest", "minecraft:smoker"})
        EXPECT_FALSE(has(cats::kSitOn, block(name)));
    for (const std::string_view name : {"minecraft:magma_block", "minecraft:powder_snow", "minecraft:lava_cauldron"})
        EXPECT_TRUE(has(cats::kNoTeleport, block(name)));
    EXPECT_EQ(std::size(cats::kCollarDyes), 16u);
}

// timeline/day.json, "gameplay/cat_waking_up_gift_chance": 0.7 from its tick 23667, nought from 362.
TEST(Cats, BringSomethingInTheMorning) {
    EXPECT_EQ(cats::kGiftFrom, 23667);
    EXPECT_EQ(cats::kGiftUntil, 362);
    EXPECT_EQ(cats::kGiftChance, 0.7f);
}

TEST(Cats, HaveTheirCodeBehindTheirHooks) {
    const server::ClassHooks &cat = server::hooks_of(et::kCat), &ocelot = server::hooks_of(et::kOcelot);
    EXPECT_TRUE(cat.step && cat.goes && cat.after && cat.tamed && cat.made && cat.interact && cat.finalize && cat.eats);
    EXPECT_TRUE(ocelot.step && ocelot.goes && ocelot.made && ocelot.interact && ocelot.finalize && ocelot.stays);
    EXPECT_EQ(cat.goes, ocelot.goes);
    EXPECT_EQ(ocelot.tamed, nullptr);
    for (const u32 type : {et::kPig, et::kWolf, et::kZombie}) EXPECT_EQ(server::hooks_of(type).goes, nullptr) << type;
}

// ---------------------------------------------------------------------------- how it goes

constexpr i32 kGround = -60;  // (the first cell of air over the flat world)
struct Yard {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch cells;
    Yard() {
        for (i32 cx = -1; cx <= 1; ++cx)
            for (i32 cz = -1; cz <= 1; ++cz) dim.ticking(cx, cz);
    }
    void tick(const phys::Kind& kind, phys::Motion& m, phys::Body& b, bool jumps = false) {
        phys::World world{dim, cells};
        phys::Steer steer;
        steer.jumping = jumps;
        ASSERT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
    }
};

// jumpFromGround: "if (isSprinting()) addDeltaMovement(new Vec3(-Mth.sin(angle) * 0.2, 0.0, Mth.cos(angle) * 0.2))".
TEST(Cats, JumpAFifthOfABlockFurtherWhileTheySprint) {
    Yard yard;
    for (const bool sprints : {false, true}) {
        phys::Kind cat = phys::living_kind(et::kCat);
        cat.sprints = sprints;
        phys::Motion m{{0.5, static_cast<double>(kGround), 0.5}, {0.0, 0.0, 0.0}};
        phys::Body b;
        b.on_ground = true;
        yard.tick(cat, m, b, true);
        EXPECT_EQ(m.pos[1], kGround + static_cast<double>(0.42f));
        EXPECT_EQ(m.pos[2], sprints ? 0.5 + 0.2 : 0.5);
    }
}

// MagmaBlock.stepOn: "if (!entity.isSteppingCarefully() && entity instanceof LivingEntity) entity.hurt(hotFloor, 1)";
// SlimeBlock's: "if (absDeltaY < 0.1 && !entity.isSteppingCarefully()) { scale = 0.4 + absDeltaY * 0.2; ... }".
TEST(Cats, StepLightlyWhileTheyStalk) {
    Yard yard;
    const auto stands = [&](std::string_view on, bool lightly) {
        yard.dim.set_block(0, kGround - 1, 0, state_of(on));
        phys::Kind cat = phys::living_kind(et::kCat);
        cat.crouches = cat.steps_lightly = lightly;
        // (It falls onto it as whatever stands does: what does not fall is not on the ground behind its move, and steps on
        // nothing.)
        phys::Motion m{{0.5, static_cast<double>(kGround), 0.5}, {0.0, -0.0784000015258789, 0.1}};
        phys::Body b;
        b.on_ground = true;
        yard.tick(cat, m, b);
        return std::pair{(b.hurts & phys::kHurtHotFloor) != 0, m.vel[2]};
    };
    EXPECT_TRUE(stands("minecraft:magma_block", false).first);
    EXPECT_FALSE(stands("minecraft:magma_block", true).first);
    const double heavy = stands("minecraft:slime_block", false).second, light = stands("minecraft:slime_block", true).second;
    EXPECT_GT(light, 0.0);
    EXPECT_NEAR(heavy / light, 0.4, 0.02);  // (0.4 and a fifth of how fast it was falling on it: 0.0784 at the most)
}

// travelInWater: "slowDown = isSprinting() ? 0.9f : getWaterSlowDown()"; getFluidFallingAdjustedMovement: "baseGravity != 0.0 &&
// !isSprinting()"; updateSwimming: with its eyes under water as the tick begins, and until it is out of it or walks.
TEST(Cats, SwimWhileTheySprintUnderWater) {
    Yard yard;
    for (i32 x = -2; x <= 2; ++x)
        for (i32 y = kGround; y < kGround + 8; ++y)
            for (i32 z = -2; z <= 2; ++z) yard.dim.set_block(x, y, z, state_of("minecraft:water"));
    const auto goes = [&](const phys::Kind& kind, phys::Body& b) {
        phys::Motion m{{0.5, kGround + 4.0, 0.5}, {0.0, 0.1, 0.1}};
        yard.tick(kind, m, b);
        return m;
    };
    phys::Kind walks = phys::living_kind(et::kCat), sprints = walks;
    sprints.sprints = true;
    phys::Body b;
    const phys::Motion slow = goes(walks, b);
    EXPECT_EQ(slow.vel[1], 0.1 * 0.800000011920929 - 0.08 / 16.0);
    EXPECT_EQ(slow.vel[2], 0.1 * static_cast<double>(0.8f));
    EXPECT_FALSE(b.swimming);

    b = {};
    const phys::Motion fast = goes(sprints, b);
    EXPECT_EQ(fast.vel[1], 0.1 * 0.800000011920929);
    EXPECT_EQ(fast.vel[2], 0.1 * static_cast<double>(0.9f));
    EXPECT_FALSE(b.swimming);  // (its eyes had been in no water yet)
    goes(sprints, b);
    EXPECT_TRUE(b.swimming);
    goes(walks, b);
    EXPECT_FALSE(b.swimming);
}

}  // namespace
