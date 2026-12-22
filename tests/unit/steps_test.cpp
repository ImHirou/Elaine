// SPDX-License-Identifier: GPL-3.0-or-later
// What is heard of an entity as it walks and swims: when phys::move says a step is due and on which block
// (Entity.applyMovementEmissionAndPlaySound), and the rows of the types it is played by (gen::steps, gen_steps.py).
//
// The numbers are vanilla's, worked out by hand: a move of 0.22 along the ground adds 0.22 * 0.6 = 0.132 to moveDist,
// and a step is due as that passes the next whole number.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STEPS_HPP

using namespace world;
namespace entity_type = proto::gen::entity_type;
namespace steps = proto::gen::steps;

namespace {

constexpr double kFalls = -0.0784000015258789;  // what gravity and the air make of a mob's fall in its first tick: it stands

// The flat world (grass at y = -61), one chunk of it, and something in it that is moved.
struct Walk {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::Motion m{};
    phys::Body b;

    Walk() { dim.ticking(0, 0); }
    void at(double x, double y, double z) {
        m = {{x, y, z}, {0, 0, 0}};
        b = {};
    }
    // `ticks` moves by (dx, dy, dz): the ticks, from 1 on, at which something was to be heard.
    std::vector<u32> go(const phys::Kind& kind, double dx, double dy, double dz, u32 ticks, u8 what = phys::kHeardStep) {
        std::vector<u32> heard;
        phys::World world{dim, scratch};
        for (u32 tick = 1; tick <= ticks; ++tick) {
            phys::move(world, kind, m, b, dx, dy, dz);
            if (b.heard) {
                EXPECT_EQ(b.heard, what) << "tick " << tick;
                heard.push_back(tick);
            }
            b.heard = 0;  // (as whoever plays it takes it)
        }
        return heard;
    }
};

using Ticks = std::vector<u32>;

}  // namespace

TEST(Steps, AStepIsDueAsTheWayPassesAWholeNumber) {
    Walk w;
    const phys::Kind& cow = phys::living_kind(entity_type::kCow);
    w.at(2.5, -60.0, 5.5);
    // 0.132 a tick: 8 of them are 1.056, 16 are 2.112, 23 are 3.036, 31 are 4.092, 38 are 5.016.
    EXPECT_EQ(w.go(cow, 0.22, kFalls, 0, 40), (Ticks{8, 16, 23, 31, 38}));
    EXPECT_NEAR(w.b.move_dist, 40 * 0.132, 1e-5);
    EXPECT_EQ(w.b.next_step, 6.0f);
    EXPECT_EQ(w.b.step_on, state_of("minecraft:grass_block"));
    EXPECT_EQ(w.b.step_at[1], -61);
    // One that stands adds nothing, and hears nothing.
    const float dist = w.b.move_dist;
    EXPECT_EQ(w.go(cow, 0, kFalls, 0, 40), Ticks{});
    EXPECT_EQ(w.b.move_dist, dist);
}

TEST(Steps, HowFarAStepIsAndWhoTakesNoneIsTheTypes) {
    Walk w;
    // Turtle.nextStep: "moveDist + 0.15f" - 1.056 at the 8th, then the first past 1.206, 1.47, 1.734, 1.998.
    w.at(2.5, -60.0, 5.5);
    EXPECT_EQ(w.go(phys::living_kind(entity_type::kTurtle), 0.22, kFalls, 0, 16), (Ticks{8, 10, 12, 14, 16}));
    // Entity.MovementEmission.EVENTS: a silverfish is never heard; NONE: nor is a shulker. What does not live is none's.
    for (const u32 type : {entity_type::kSilverfish, entity_type::kEndermite, entity_type::kShulker}) {
        w.at(2.5, -60.0, 5.5);
        EXPECT_EQ(w.go(phys::living_kind(type), 0.22, kFalls, 0, 40), Ticks{}) << type;
        EXPECT_EQ(w.b.move_dist, 0.0f) << type;
    }
    w.at(2.5, -60.0, 5.5);
    EXPECT_EQ(w.go(phys::kItem, 0.22, kFalls, 0, 40), Ticks{});
}

TEST(Steps, TheBlockThatIsHeardIsAFifthOfABlockDown) {
    Walk w;
    const phys::Kind& pig = phys::living_kind(entity_type::kPig);
    for (i32 x = 1; x < 15; ++x) {
        w.dim.set_block(x, -60, 2, state_of("minecraft:white_carpet"));
        w.dim.set_block(x, -60, 5, state_of("minecraft:stone_slab[type=bottom]"));
        w.dim.set_block(x, -50, 8, state_of("minecraft:oak_trapdoor[half=bottom,open=false]"));
    }
    // On a carpet: what it lies on, and not the carpet (only a player's step asks what lies on top).
    w.at(2.5, -60.0 + 0.0625, 2.5);
    EXPECT_EQ(w.go(pig, 0.22, kFalls, 0, 8), Ticks{8});
    EXPECT_EQ(w.b.step_on, state_of("minecraft:grass_block"));
    // On a slab: the slab, whose lower half is deep enough.
    w.at(2.5, -59.5, 5.5);
    EXPECT_EQ(w.go(pig, 0.22, kFalls, 0, 8), Ticks{8});
    EXPECT_EQ(w.b.step_on, state_of("minecraft:stone_slab[type=bottom]"));
    // On a trapdoor with air under it: the step is taken - the next is due a whole number on - and nothing is heard.
    w.at(2.5, -50.0 + 0.1875, 8.5);
    EXPECT_EQ(w.go(pig, 0.22, kFalls, 0, 20), Ticks{});
    EXPECT_NEAR(w.b.move_dist, 20 * 0.132, 1e-5);
    EXPECT_EQ(w.b.next_step, 3.0f);
}

TEST(Steps, InTheAirItWaitsForTheGround) {
    Walk w;
    const phys::Kind& pig = phys::living_kind(entity_type::kPig);
    // The way through the air counts, without its height, and a step that is due there is taken where it comes down.
    w.at(2.5, -58.0, 5.5);
    EXPECT_EQ(w.go(pig, 0.22, -0.1, 0, 19), Ticks{});  // (19 tenths of the two blocks: it is not down yet)
    EXPECT_FALSE(w.b.on_ground);
    EXPECT_NEAR(w.b.move_dist, 19 * 0.132, 1e-5);
    EXPECT_EQ(w.b.next_step, 1.0f);
    EXPECT_EQ(w.go(pig, 0.22, -0.2, 0, 1), Ticks{1});
    EXPECT_TRUE(w.b.on_ground);
    EXPECT_EQ(w.b.next_step, 3.0f);  // 20 * 0.132 = 2.64: the next whole number, not the one it had missed
}

TEST(Steps, UpALadderTheHeightCounts) {
    Walk w;
    const phys::Kind& pig = phys::living_kind(entity_type::kPig);
    for (i32 y = -60; y < -54; ++y) {
        w.dim.set_block(8, y, 5, state_of("minecraft:stone"));
        w.dim.set_block(7, y, 5, state_of("minecraft:ladder[facing=west]"));
    }
    // 0.2 up a tick is 0.12: the 9th is 1.08, and the 17th 2.04. It is off the ground, and heard: what is climbed is
    // stepped on (Entity.vibrationAndSoundEffectsFromBlock: "onGround() || isClimbable").
    w.at(7.3, -59.9, 5.5);
    EXPECT_EQ(w.go(pig, 0, 0.2, 0, 17), (Ticks{9, 17}));
    EXPECT_FALSE(w.b.on_ground);
    EXPECT_EQ(w.b.step_on, state_of("minecraft:ladder[facing=west]"));
    // The same way up with no ladder there is no way at all.
    w.at(3.5, -59.9, 5.5);
    EXPECT_EQ(w.go(pig, 0, 0.2, 0, 17), Ticks{});
    EXPECT_EQ(w.b.move_dist, 0.0f);
}

TEST(Steps, InWaterItIsAStrokeAsLoudAsItIsFast) {
    Walk w;
    const phys::Kind& pig = phys::living_kind(entity_type::kPig);
    for (i32 x = 0; x < 16; ++x)
        for (i32 z = 4; z < 8; ++z)
            for (i32 y = -60; y < -57; ++y) w.dim.set_block(x, y, z, state_of("minecraft:water"));
    w.at(2.5, -58.5, 5.5);
    w.m.vel[0] = 0.1, w.m.vel[1] = 0.02;
    w.b.in_water = true;
    EXPECT_EQ(w.go(pig, 0.22, 0, 0, 8, phys::kHeardSwim), Ticks{8});
    // Entity.waterSwimSound: sqrt(0.1^2 * 0.2 + 0.02^2) = sqrt(0.0024) = 0.0489898, times 0.35
    EXPECT_NEAR(w.b.swim_volume, 0.0171464, 1e-6);
    EXPECT_EQ(w.b.next_step, 2.0f);
    // On the bottom it walks: a step on what is under the water.
    w.at(2.5, -60.0, 5.5);
    w.b.in_water = true;
    EXPECT_EQ(w.go(pig, 0.22, kFalls, 0, 8), Ticks{8});
    EXPECT_EQ(w.b.step_on, state_of("minecraft:grass_block"));
}

// What a type says of its steps. (Which sound each number is, is what the scenarios hear by name: mobs_are_heard_*.)
TEST(Steps, TheRowsOfTheTypes) {
    const auto row = [](u32 type) -> const steps::Row& { return steps::kRows[type]; };
    for (const u32 type : {entity_type::kCreeper, entity_type::kEnderman, entity_type::kBlaze, entity_type::kSnowGolem,
                           entity_type::kVindicator, entity_type::kArmorStand}) {
        EXPECT_TRUE(row(type).heard) << type;
        EXPECT_EQ(row(type).how, steps::kBlock) << type;
        EXPECT_EQ(row(type).volume, 0.15f) << type;
    }
    for (const u32 type : {entity_type::kSheep, entity_type::kZombie, entity_type::kSkeleton, entity_type::kSpider,
                           entity_type::kPolarBear, entity_type::kArmadillo, entity_type::kZoglin, entity_type::kHoglin,
                           entity_type::kGoat, entity_type::kFrog, entity_type::kSniffer}) {
        EXPECT_TRUE(row(type).heard) << type;
        EXPECT_EQ(row(type).how, steps::kSound) << type;
        EXPECT_EQ(row(type).when, steps::kAlways) << type;
        EXPECT_EQ(row(type).volume, 0.15f) << type;
        EXPECT_NE(row(type).sound, 0) << type;
    }
    // Some by name: a table shifted by a row would pass all of the above.
    EXPECT_EQ(row(entity_type::kHoglin).sound, steps::sound::kEntityHoglinStep);
    EXPECT_EQ(row(entity_type::kGoat).sound, steps::sound::kEntityGoatStep);
    EXPECT_EQ(row(entity_type::kFrog).sound, steps::sound::kEntityFrogStep);
    EXPECT_EQ(row(entity_type::kSniffer).sound, steps::sound::kEntitySnifferStep);
    EXPECT_EQ(row(entity_type::kCamel).sound, steps::sound::kEntityCamelStep);
    EXPECT_EQ(row(entity_type::kCamel).other, steps::sound::kEntityCamelStepSand);
    // A class below another has its own sound of the same method, or the other's.
    EXPECT_NE(row(entity_type::kHusk).sound, row(entity_type::kZombie).sound);
    EXPECT_EQ(row(entity_type::kZombifiedPiglin).sound, row(entity_type::kZombie).sound);
    EXPECT_NE(row(entity_type::kStray).sound, row(entity_type::kSkeleton).sound);
    EXPECT_EQ(row(entity_type::kCaveSpider).sound, row(entity_type::kSpider).sound);
    // Loud ones: heard at the whole of it - and a camel by the sand it is on.
    EXPECT_EQ(row(entity_type::kIronGolem).volume, 1.0f);
    EXPECT_EQ(row(entity_type::kCamel).volume, 1.0f);
    EXPECT_EQ(row(entity_type::kCamelHusk).volume, 0.4f);
    for (const u32 type : {entity_type::kCamel, entity_type::kCamelHusk}) {
        EXPECT_EQ(row(type).when, steps::kOnSand);
        EXPECT_NE(row(type).sound, row(type).other);
    }
    EXPECT_NE(row(entity_type::kCamel).sound, row(entity_type::kCamelHusk).sound);
    // By their sound set, and by their age where they have none of their own.
    for (const u32 type : {entity_type::kCow, entity_type::kMooshroom, entity_type::kPig, entity_type::kChicken}) {
        EXPECT_TRUE(row(type).set) << type;
        EXPECT_EQ(row(type).when, steps::kYoung) << type;
    }
    // What is hostile swims as that; a hoglin too, which is an animal; and Entity's own.
    EXPECT_EQ(row(entity_type::kHoglin).swim, row(entity_type::kZombie).swim);
    EXPECT_NE(row(entity_type::kCow).swim, row(entity_type::kZombie).swim);
    EXPECT_NE(row(entity_type::kDrowned).swim, row(entity_type::kZombie).swim);
    // EVENTS, NONE, and a player, whose steps are not played here.
    for (const u32 type :
         {entity_type::kSilverfish, entity_type::kEndermite, entity_type::kShulker, entity_type::kPlayer, entity_type::kItem})
        EXPECT_FALSE(row(type).heard) << type;
}

TEST(Steps, TheBlocksAStepAsksAbout) {
    const auto in = [](const auto& ids, const char* name) {
        return std::find(std::begin(ids), std::end(ids), block_of(state_of(name))) != std::end(ids);
    };
    EXPECT_TRUE(in(steps::kCamelSand, "minecraft:sand"));
    EXPECT_TRUE(in(steps::kCamelSand, "minecraft:red_sand"));
    EXPECT_TRUE(in(steps::kCamelSand, "minecraft:white_concrete_powder"));
    EXPECT_FALSE(in(steps::kCamelSand, "minecraft:white_concrete"));
    EXPECT_FALSE(in(steps::kCamelSand, "minecraft:sandstone"));
    EXPECT_TRUE(in(steps::kCrystal, "minecraft:amethyst_block"));
    EXPECT_FALSE(in(steps::kCrystal, "minecraft:amethyst_cluster[facing=up]"));
    // SoundType: a step of its own beside the sounds of being placed, broken and landed on.
    const BlockInfo& grass = block_info_of(state_of("minecraft:grass_block"));
    EXPECT_NE(grass.step_sound, grass.break_sound);
    EXPECT_NE(grass.step_sound, grass.fall_sound);
    EXPECT_NE(grass.step_sound, block_info_of(state_of("minecraft:stone")).step_sound);
    // AbstractHorse.isWoodSoundType. The stem of a melon (SoundType.HARD_CROP) is none, though a step on it is wood's; the one
    // that has its melon (WOOD) is.
    const auto wood = [](const char* name) {
        const unsigned short placed = block_info_of(state_of(name)).place_sound;
        return std::find(std::begin(steps::kHorseWood), std::end(steps::kHorseWood), placed) != std::end(steps::kHorseWood);
    };
    for (const char* name : {"minecraft:oak_planks", "minecraft:crimson_planks", "minecraft:warped_stem",
                             "minecraft:cherry_planks", "minecraft:bamboo_planks", "minecraft:attached_melon_stem"})
        EXPECT_TRUE(wood(name)) << name;
    for (const char* name : {"minecraft:melon_stem", "minecraft:grass_block", "minecraft:stone", "minecraft:white_wool"})
        EXPECT_FALSE(wood(name)) << name;
    EXPECT_EQ(block_info_of(state_of("minecraft:melon_stem")).step_sound,
              block_info_of(state_of("minecraft:oak_planks")).step_sound);
}
