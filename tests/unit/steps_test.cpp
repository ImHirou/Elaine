// SPDX-License-Identifier: GPL-3.0-or-later
// What is heard of an entity as it walks and swims: when phys::move says a step is due and on which block
// (Entity.applyMovementEmissionAndPlaySound), and the rows of the types it is played by (gen::steps, gen_steps.py). And what
// the travel that a player's body makes by itself on the server leaves of the velocity something threw it with (PlayerThrow):
// its client is told that.
//
// The numbers are vanilla's, worked out by hand: a move of 0.22 along the ground adds 0.22 * 0.6 = 0.132 to moveDist,
// and a step is due as that passes the next whole number.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "states.hpp"
#include "world/block_sounds.hpp"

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
    // Entity.MovementEmission.EVENTS: a silverfish is never heard - who plays its steps asks the row - and told of all the same;
    // NONE: a shulker is neither. What does not live is none's.
    for (const u32 type : {entity_type::kSilverfish, entity_type::kEndermite}) {
        w.at(2.5, -60.0, 5.5);
        EXPECT_EQ(w.go(phys::living_kind(type), 0.22, kFalls, 0, 16), (Ticks{8, 16})) << type;
        EXPECT_TRUE(steps::kRows[type].told && !steps::kRows[type].heard) << type;
    }
    w.at(2.5, -60.0, 5.5);
    EXPECT_EQ(w.go(phys::living_kind(entity_type::kShulker), 0.22, kFalls, 0, 40), Ticks{});
    EXPECT_EQ(w.b.move_dist, 0.0f);
    EXPECT_FALSE(steps::kRows[entity_type::kShulker].told);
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
    EXPECT_EQ(w.go(pig, 0.22, kFalls, 0, 20, phys::kHeardNothing), (Ticks{8, 16}));
    EXPECT_NEAR(w.b.move_dist, 20 * 0.132, 1e-5);
    EXPECT_EQ(w.b.next_step, 3.0f);
}

// GameEvent.STEP names the state a hair below the feet (Entity.getOnPos) where STEP's sound is of what lies a fifth of a block
// down: on a carpet the carpet - which muffles it - and over a trapdoor the trapdoor, whose step nobody hears.
TEST(Steps, TheBlockThatIsToldOfIsTheOneUnderTheFeet) {
    Walk w;
    const phys::Kind& pig = phys::living_kind(entity_type::kPig);
    for (i32 x = 1; x < 15; ++x) {
        w.dim.set_block(x, -60, 2, state_of("minecraft:white_carpet"));
        w.dim.set_block(x, -50, 8, state_of("minecraft:oak_trapdoor[half=bottom,open=false]"));
    }
    w.at(2.5, -60.0, 5.5);
    w.go(pig, 0.22, kFalls, 0, 8);
    EXPECT_EQ(w.b.step_from, state_of("minecraft:grass_block"));
    w.at(2.5, -60.0 + 0.0625, 2.5);
    w.go(pig, 0.22, kFalls, 0, 8);
    EXPECT_EQ(w.b.step_from, state_of("minecraft:white_carpet"));
    w.at(2.5, -50.0 + 0.1875, 8.5);
    EXPECT_EQ(w.go(pig, 0.22, kFalls, 0, 8, phys::kHeardNothing), Ticks{8});
    EXPECT_EQ(w.b.step_from, state_of("minecraft:oak_trapdoor[half=bottom,open=false]"));
}

// Entity.checkFallDamage: "if (onGround) { if (fallDistance > 0.0) { ...; gameEvent(HIT_GROUND, position, Context.of(this,
// mainSupportingBlockPos.map(getBlockState).orElse(onState))) }" - of an item too, and of no ghast, whose own is empty; and
// behind what the blocks did (applyEffectsFromBlocks), not as it moves. One that stands falls a hair each tick, and is stopped at
// once: no fall is counted, and nobody is told.
TEST(Steps, WhoComesDownIsToldOf) {
    Walk w;
    phys::World world{w.dim, w.scratch};
    const auto falls = [&](const phys::Kind& kind, double by) {
        const double from[3] = {w.m.pos[0], w.m.pos[1], w.m.pos[2]};
        phys::move(world, kind, w.m, w.b, 0, by, 0);
        EXPECT_EQ(w.b.happened, 0) << "not as it moves";
        phys::apply_effects_from_blocks(world, kind, w.m, w.b, from);
    };
    for (const phys::Kind* kind : {&phys::living_kind(entity_type::kPig), &phys::kItem}) {
        w.at(2.5, -59.5, 5.5);
        falls(*kind, -0.2);
        EXPECT_EQ(w.b.happened, 0);
        falls(*kind, -0.4);
        ASSERT_TRUE(w.b.on_ground);
        EXPECT_EQ(w.b.happened, phys::kHitGround);
        EXPECT_EQ(w.b.fell_on, state_of("minecraft:grass_block"));
        w.b.happened = 0;
        falls(*kind, kFalls);
        EXPECT_EQ(w.b.happened, 0);
    }
    w.at(8.5, -59.5, 8.5);
    falls(phys::living_kind(entity_type::kGhast), -0.6);
    EXPECT_TRUE(w.b.on_ground);
    EXPECT_EQ(w.b.happened, 0);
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
    // EVENTS and NONE.
    for (const u32 type : {entity_type::kSilverfish, entity_type::kEndermite, entity_type::kShulker, entity_type::kItem})
        EXPECT_FALSE(row(type).heard) << type;
    // A player's are played in a way of their own (Game::play_player_step), with its own stroke.
    EXPECT_TRUE(row(entity_type::kPlayer).heard);
    EXPECT_EQ(row(entity_type::kPlayer).how, steps::kPlayer);
    EXPECT_EQ(row(entity_type::kPlayer).volume, 0.15f);
    EXPECT_EQ(row(entity_type::kPlayer).swim, steps::sound::kEntityPlayerSwim);
}

TEST(Steps, TheBlocksAStepAsksAbout) {
    const auto in = [](proto::gen::tag::Block ids, const char* name) { return is(state_of(name), ids); };
    EXPECT_TRUE(in(steps::kCamelSand, "minecraft:sand"));
    EXPECT_TRUE(in(steps::kCamelSand, "minecraft:red_sand"));
    EXPECT_TRUE(in(steps::kCamelSand, "minecraft:white_concrete_powder"));
    EXPECT_FALSE(in(steps::kCamelSand, "minecraft:white_concrete"));
    EXPECT_FALSE(in(steps::kCamelSand, "minecraft:sandstone"));
    EXPECT_TRUE(in(steps::kCrystal, "minecraft:amethyst_block"));
    EXPECT_FALSE(in(steps::kCrystal, "minecraft:amethyst_cluster[facing=up]"));
    // What a player's step sounds like where it lies on the block: in its place, or with it.
    for (const char* name : {"minecraft:lily_pad", "minecraft:powder_snow", "minecraft:small_amethyst_bud[facing=up]"}) {
        EXPECT_TRUE(in(steps::kInsideStep, name)) << name;
        EXPECT_FALSE(in(steps::kCombinationStep, name)) << name;
    }
    for (const char* name :
         {"minecraft:white_carpet", "minecraft:black_carpet", "minecraft:moss_carpet", "minecraft:snow[layers=1]"}) {
        EXPECT_TRUE(in(steps::kCombinationStep, name)) << name;
        EXPECT_FALSE(in(steps::kInsideStep, name)) << name;
    }
    // BlockSoundSet: a step of its own beside the sounds of being placed, broken and landed on.
    const auto sounds = [](const char* name) { return world::sounds_of(state_of(name)); };
    const world::BlockSounds grass = sounds("minecraft:grass_block");
    EXPECT_NE(grass.step, grass.broken);
    EXPECT_NE(grass.step, grass.fall);
    EXPECT_NE(grass.step, sounds("minecraft:stone").step);
    // #sounds_wooden, which a horse asks. The stem of a melon (hard_crop) is none of it, though a step on it is wood's; the one
    // that has its melon (wood) is.
    const auto wood = [](const char* name) {
        return proto::gen::tag::has(proto::gen::tag::block_sound_set::kSoundsWooden, world::sound_set_of(state_of(name)));
    };
    for (const char* name : {"minecraft:oak_planks", "minecraft:crimson_planks", "minecraft:warped_stem",
                             "minecraft:cherry_planks", "minecraft:bamboo_planks", "minecraft:attached_melon_stem"})
        EXPECT_TRUE(wood(name)) << name;
    for (const char* name : {"minecraft:melon_stem", "minecraft:grass_block", "minecraft:stone", "minecraft:white_wool"})
        EXPECT_FALSE(wood(name)) << name;
    EXPECT_EQ(sounds("minecraft:melon_stem").step, sounds("minecraft:oak_planks").step);
    // One that is cracked is another set (DecoratedPotBlock.getSounds); a sound there is not; and no set at all.
    EXPECT_NE(sounds("minecraft:decorated_pot[cracked=true]").broken, sounds("minecraft:decorated_pot").broken);
    EXPECT_EQ(sounds("minecraft:cactus_flower").step, proto::gen::kNoSound);
    EXPECT_NE(sounds("minecraft:cactus_flower").place, proto::gen::kNoSound);
    EXPECT_EQ(sounds("minecraft:water").place, proto::gen::kNoSound);
    EXPECT_EQ(sounds("minecraft:air").place, sounds("minecraft:stone").place);  // (as of whatever says nothing of its sounds)
    EXPECT_EQ(sounds("minecraft:anvil").volume, 0.3f);
}

// ---------------------------------------------------------------------------- a player

namespace {

// A player as the game has one: a packet of its client's (Game::on_move: phys::player_moved) and the tick of its own that
// comes behind it (Game::tick_player_body: phys::player_tick), one each a tick.
struct Goer : Walk {
    phys::Kind kind = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
    phys::OwnWay own;
    phys::Movement leg{};
    u32 legs = 0;
    double known[3] = {0, 0, 0};
    float yaw = 0, pitch = 0;
    bool climbs = false;
    u32 jumps = 0, told = 0;  // ServerPlayer.jumpFromGround, and how often its viewers were to hear of one (Entity.needsSync)
    struct Heard {
        u32 tick;
        bool by_itself;  // in its own travel - else in the move its packet told of
        u8 what;
        BlockState on;
        double x, y;
    };
    std::vector<Heard> heard;
    u32 ticks = 0;
    std::vector<world::Aabb> walls;  // the boxes of who stands about and is a wall himself (World::walls_in)

    Goer() {
        kind.player = kind.steps = true;
        kind.jump_threshold = 0.4;
    }
    phys::World around() {
        phys::World w{dim, scratch};
        if (walls.empty()) return w;
        w.level = this;
        w.walls_in = [](void* of, const world::Aabb& area, u32, std::vector<world::Aabb>& out) {
            for (const world::Aabb& wall : static_cast<const Goer*>(of)->walls)
                if (world::intersects(world::inflated(area, 1.0e-7, 1.0e-7, 1.0e-7), wall)) out.push_back(wall);
        };
        return w;
    }
    void take(bool by_itself) {
        if (b.heard) heard.push_back({ticks, by_itself, b.heard, b.step_on, own.heard_at[0], own.heard_at[1]});
        b.heard = 0;
    }
    void packet(double dx, double dy, double dz, bool on_ground) {
        const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
        m.pos[0] += dx, m.pos[1] += dy, m.pos[2] += dz;
        phys::World world{dim, scratch};
        phys::Checked check;
        jumps += phys::player_moved(world, kind, m, b, own, from, on_ground, yaw, leg, check);
        told += b.needs_sync, b.needs_sync = false;
        for (u32 a = 0; a < 3; ++a) known[a] = leg.to[a] - leg.from[a];
        legs = 1;
        take(false);
    }
    void tick() {
        const double before[3] = {m.pos[0], m.pos[1], m.pos[2]};
        phys::World world = around();
        b.climbs = climbs;
        phys::player_tick(world, kind, m, b, own, &leg, legs, known, yaw, pitch);
        legs = 0;
        for (u32 a = 0; a < 3; ++a) EXPECT_EQ(m.pos[a], before[a]) << "tick " << ticks;  // where its client has it, all the same
        take(true);
    }
    // `n` ticks of a client that goes by so much in each.
    void go(double dx, double dy, double dz, u32 n = 1, bool on_ground = true) {
        for (; n; --n) ++ticks, packet(dx, dy, dz, on_ground), tick();
    }
    // Game::put_down: what a teleport leaves of it, wherever that takes it.
    void put_down() {
        m.vel[0] = m.vel[1] = m.vel[2] = 0;
        own.stands = b.has_support = false;
    }
    // A player that has done nothing yet.
    void put(double x, double y, double z) {
        at(x, y, z);
        own = {};
        known[0] = known[1] = known[2] = 0;
        heard.clear();
        ticks = jumps = told = 0;
    }
    // Where it has stood for a while.
    void stand(double x, double y, double z) {
        put(x, y, z);
        go(0, 0, 0, 3);
        EXPECT_TRUE(own.on_ground && own.stands);
        ticks = 0;
    }
    // Down to `floor`, from a velocity of `vy` on, going on ahead by `dx` a tick: LivingEntity.travelInAir, on its client.
    void fall(double dx, double vy, double floor) {
        for (bool down = false; !down; vy = (vy - 0.08) * static_cast<double>(0.98f)) {
            down = m.pos[1] + vy <= floor;
            go(dx, down ? floor - m.pos[1] : vy, 0, 1, down);
        }
    }
    Ticks when() const {
        Ticks all;
        for (const Heard& h : heard) all.push_back(h.tick);
        return all;
    }
};

constexpr double kJump = 0.41999998688697815;  // LivingEntity.getJumpPower: 0.42f

}  // namespace

TEST(PlayerSteps, OnTheFlatItsPacketTakesThem) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.go(0.22, 0, 0, 40);
    EXPECT_EQ(w.when(), (Ticks{8, 16, 23, 31, 38}));  // (the same 0.132 a tick as a mob's)
    for (const Goer::Heard& h : w.heard) {
        EXPECT_FALSE(h.by_itself) << h.tick;
        EXPECT_EQ(h.what, phys::kHeardStep) << h.tick;
        EXPECT_EQ(h.on, state_of("minecraft:grass_block")) << h.tick;
        EXPECT_NEAR(h.x, 2.5 + 0.22 * h.tick, 1e-9) << h.tick;
        EXPECT_EQ(h.y, -60.0) << h.tick;
    }
    // One that stands does nothing, and has a tick of gravity for all its velocity.
    const float dist = w.b.move_dist;
    w.go(0, 0, 0, 20);
    for (u32 i = 0; i < 20; ++i) w.tick();  // (nor does one whose client has nothing to say)
    EXPECT_EQ(w.b.move_dist, dist);
    EXPECT_EQ(w.heard.size(), 5u);
    EXPECT_EQ(w.m.vel[1], kFalls);
}

// Its packet's move has no height, so the server does not look for the ground again (Entity.move: "movedVertically ||
// isLocalInstanceAuthoritative()"): what is heard is the block that held it up where it came from.
TEST(PlayerSteps, TheBlockItComesFromIsHeard) {
    Goer w;
    w.dim.set_block(3, -61, 5, state_of("minecraft:stone"));
    w.stand(2.3, -60.0, 5.5);
    w.go(0.22, 0, 0, 8);  // the 7th leaves it at 3.84, the 8th at 4.06
    ASSERT_EQ(w.when(), Ticks{8});
    EXPECT_NEAR(w.heard[0].x, 4.06, 1e-9);
    EXPECT_EQ(w.heard[0].on, state_of("minecraft:stone"));
}

// Up a step the packet takes it off the ground, and nothing is heard of that; its own travel, in the same tick, comes down
// on what it has stepped on to.
TEST(PlayerSteps, UpAStepItIsHeardInItsOwnTick) {
    Goer w;
    const BlockState slab = state_of("minecraft:stone_slab[type=bottom]");
    for (i32 x = 4; x < 15; ++x) w.dim.set_block(x, -60, 5, slab);
    w.stand(2.1, -60.0, 5.5);
    w.go(0.22, 0, 0, 7);  // to 3.64: its box ends at 3.94
    w.go(0.22, 0.5, 0);
    w.go(0.22, 0, 0, 8);
    ASSERT_EQ(w.when(), (Ticks{8, 16}));
    EXPECT_TRUE(w.heard[0].by_itself);
    EXPECT_FALSE(w.heard[1].by_itself);
    for (const Goer::Heard& h : w.heard) {
        EXPECT_EQ(h.on, slab) << h.tick;
        EXPECT_EQ(h.y, -59.5) << h.tick;
    }
}

// A flight of stairs is half a block up every second or third tick. What is due in a tick that goes up is heard in the travel
// behind the packet, so of the stairs it is heard in the very ticks of the flat.
TEST(PlayerSteps, UpStairsInTheTicksOfTheFlat) {
    Goer w;
    const BlockState stairs = state_of("minecraft:stone_stairs[facing=east]");
    for (i32 i = 0; i < 9; ++i) w.dim.set_block(4 + i, -60 + i, 5, stairs);
    w.stand(2.5, -60.0, 5.5);
    for (u32 n = 0; n < 40; ++n) {
        // It is as high as the half of a stair that its side has come over.
        const double side = w.m.pos[0] + 0.22 + 0.3;
        const double y = side > 4.0 ? -60.0 + 0.5 * std::floor((side - 4.0) * 2.0 + 1.0) : -60.0;
        w.go(0.22, y - w.m.pos[1], 0);
    }
    ASSERT_EQ(w.when(), (Ticks{8, 16, 23, 31, 38}));
    EXPECT_TRUE(w.heard[0].by_itself);   // 4.34 to 4.56: over the middle of the first stair, and up
    EXPECT_FALSE(w.heard[1].by_itself);  // 6.10 to 6.32: along the lower half of the third
    for (const Goer::Heard& h : w.heard) EXPECT_EQ(h.on, stairs) << h.tick;
}

// What is heard is a fifth of a block down: where nothing is there the step is taken, and nobody hears it.
TEST(PlayerSteps, OverNothingItIsTakenUnheard) {
    Goer w;
    for (i32 x = 1; x < 15; ++x) {
        w.dim.set_block(x, -62, 5, state_of("minecraft:air"));
        w.dim.set_block(x, -61, 5, state_of("minecraft:oak_trapdoor[half=bottom]"));
    }
    w.stand(2.5, -61.0 + 0.1875, 5.5);
    w.go(0.22, 0, 0, 16);
    ASSERT_EQ(w.heard.size(), 2u);  // (the game event of each is posted all the same: GameEvent.STEP)
    for (const Goer::Heard& h : w.heard) EXPECT_EQ(h.what, phys::kHeardNothing);
    EXPECT_NEAR(w.b.move_dist, 16 * 0.132, 1e-5);
    EXPECT_EQ(w.b.next_step, 3.0f);  // the first at 1.056, the second at 2.112
}

TEST(PlayerSteps, OnACarpetItIsOnWhatThatLiesOn) {
    Goer w;
    for (i32 x = 1; x < 15; ++x) w.dim.set_block(x, -60, 5, state_of("minecraft:white_carpet"));
    w.stand(2.5, -60.0 + 0.0625, 5.5);
    w.go(0.22, 0, 0, 8);
    ASSERT_EQ(w.when(), Ticks{8});
    EXPECT_EQ(w.heard[0].on, state_of("minecraft:grass_block"));
    // ...and the block over that is the one its keeper asks (Entity.getPrimaryStepSoundBlockPos).
    EXPECT_EQ(w.dim.block(w.b.step_at[0], w.b.step_at[1] + 1, w.b.step_at[2]), state_of("minecraft:white_carpet"));
}

// In the air a step waits for the ground - which its own travel reaches a tick before its client does: that travel is made
// with the velocity its client has used, from where that has brought it.
TEST(PlayerSteps, AJumpEndsATickEarlier) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.fall(0.22, kJump, -60.0);
    EXPECT_EQ(w.ticks, 12u);  // 0.42, 0.7532, ... 1.2522 at the most, 0.4952, 0.1213: its client is down with the twelfth
    ASSERT_EQ(w.when(), Ticks{11});
    EXPECT_TRUE(w.heard[0].by_itself);
    EXPECT_EQ(w.heard[0].on, state_of("minecraft:grass_block"));
    EXPECT_NEAR(w.heard[0].x, 2.5 + 0.22 * 11, 1e-9);
    EXPECT_NEAR(w.heard[0].y, -60.0, 1e-9);  // on the ground, where its client is 0.12 above it
    EXPECT_NEAR(w.b.move_dist, 12 * 0.132, 1e-5);
    // LivingEntity.jumpFromGround, of who sprints: 0.2 ahead - to the east here - which its travel has at once, beside the
    // way of the packet: (0.22 + 0.2) * 0.6.
    Goer s;
    s.kind.sprints = true;
    s.yaw = -90.0f;
    s.stand(2.5, -60.0, 5.5);
    s.go(0.22, kJump, 0, 1, false);
    EXPECT_NEAR(s.b.move_dist, 0.252, 1e-6);
    EXPECT_NEAR(s.m.vel[0], 0.2 * 0.91, 1e-7);
    EXPECT_NEAR(s.m.vel[1], (kJump - 0.08) * 0.98, 1e-7);
}

TEST(PlayerSteps, OffAnEdgeToo) {
    Goer w;
    for (i32 x = 1; x < 5; ++x) w.dim.set_block(x, -60, 5, state_of("minecraft:stone"));
    w.stand(2.5, -59.0, 5.5);
    w.go(0.22, 0, 0, 13);  // the 13th takes it to 5.36, past the edge, and on the ground for the last time
    EXPECT_TRUE(w.b.on_ground);
    EXPECT_FALSE(w.own.on_ground);  // (its travel has found nothing there)
    w.fall(0.22, kFalls, -60.0);
    EXPECT_EQ(w.ticks, 18u);  // 0.0784, 0.2336, 0.4642, 0.7683, and down
    // The second step is due at the 16th, 0.46 down; its travel falls from there by 0.3043, and from the 17th by 0.3766.
    ASSERT_EQ(w.when(), (Ticks{8, 17}));
    EXPECT_EQ(w.heard[0].on, state_of("minecraft:stone"));
    EXPECT_TRUE(w.heard[1].by_itself);
    EXPECT_EQ(w.heard[1].on, state_of("minecraft:grass_block"));
    EXPECT_NEAR(w.heard[1].y, -60.0, 1e-9);
}

// Player.getMovementEmission: "!flying && (!onGround() || !isDiscrete()) ? ALL : NONE".
TEST(PlayerSteps, WhoSneaksOrFliesTakesNone) {
    Goer w;
    w.kind.carefully = w.kind.crouches = true;
    w.stand(2.5, -60.0, 5.5);
    w.go(0.22, 0, 0, 20);
    EXPECT_EQ(w.b.move_dist, 0.0f);
    w.kind.carefully = w.kind.crouches = false;
    w.go(0.22, 0, 0, 8);
    EXPECT_EQ(w.when(), Ticks{28});  // (nothing of the sneaking is made up for)
    // The way through the air counts, sneaking or not.
    w.kind.carefully = true;
    w.stand(2.5, -60.0, 5.5);
    w.go(0.22, kJump, 0, 1, false);
    EXPECT_NEAR(w.b.move_dist, 0.132, 1e-6);
    w.kind.carefully = false;
    w.kind.flies = true, w.kind.steps = false;
    w.stand(2.5, -60.0, 5.5);
    w.go(0.22, 0, 0, 20);
    EXPECT_EQ(w.b.move_dist, 0.0f);
    EXPECT_TRUE(w.heard.empty());
}

TEST(PlayerSteps, InWaterItWadesAndStrokes) {
    Goer w;
    for (i32 x = 0; x < 16; ++x)
        for (i32 z = 4; z < 8; ++z)
            for (i32 y = -60; y < -57; ++y) w.dim.set_block(x, y, z, state_of("minecraft:water"));
    // On the bottom: a step, and a stroke with it - as loud as the 0.005 that is left of gravity in water, times 0.35.
    w.stand(2.5, -60.0, 5.5);
    w.go(0.1, 0, 0, 17);  // 0.06 a tick
    ASSERT_EQ(w.when(), Ticks{17});
    EXPECT_FALSE(w.heard[0].by_itself);
    EXPECT_EQ(w.heard[0].what, phys::kHeardWade);
    EXPECT_EQ(w.heard[0].on, state_of("minecraft:grass_block"));
    EXPECT_NEAR(w.b.swim_volume, 0.005 * 0.35, 1e-7);
    // Off it: a stroke alone. (0.12 a tick.)
    w.put(2.5, -58.5, 5.5);
    w.go(0.2, 0, 0, 9, false);
    ASSERT_EQ(w.when(), Ticks{9});
    EXPECT_EQ(w.heard[0].what, phys::kHeardSwim);
    // Who swims is taken by its travel where it looks (Player.travel): 0.085 of the way from its velocity to straight down,
    // a tick, of which the water leaves eight tenths - and no gravity, of who sprints.
    w.kind.swims = w.kind.sprints = true;
    w.kind.water_slow_down = 0.9f;
    w.put(2.5, -58.5, 5.5);
    w.pitch = 90.0f;
    w.go(0.2, 0, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], -0.085 * 0.8, 1e-7);
    w.go(0.2, 0, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (-0.068 + (-1.0 + 0.068) * 0.085) * 0.8, 1e-7);
    // ...and has strokes where another would walk (Entity.vibrationAndSoundEffectsFromBlock: "!isSwimming()").
    w.pitch = 0.0f;
    w.stand(2.5, -60.0, 5.5);
    w.go(0.1, 0, 0, 17);
    ASSERT_EQ(w.when(), Ticks{17});
    EXPECT_EQ(w.heard[0].what, phys::kHeardSwim);
}

// Up a ladder the height counts - and of a player twice over: its own travel slides down by 0.15 every tick, and that is a
// way as well. Its client takes a step in fourteen ticks; the others hear one in six.
TEST(PlayerSteps, UpALadderTheOthersHearMore) {
    Goer w;
    const BlockState ladder = state_of("minecraft:ladder[facing=west]");
    for (i32 y = -60; y < -50; ++y) {
        w.dim.set_block(8, y, 5, state_of("minecraft:stone"));
        w.dim.set_block(7, y, 5, ladder);
    }
    w.climbs = true;
    w.put(7.3, -58.9, 5.5);
    w.m.vel[1] = kFalls;
    w.go(0, 0.1176, 0, 13, false);
    // 0.07056 and 0.04704 with the first, 0.07056 and 0.09 with any other: 1.08096 with the 7th, 2.04432 with the 13th.
    ASSERT_EQ(w.when(), (Ticks{7, 13}));
    for (const Goer::Heard& h : w.heard) {
        EXPECT_TRUE(h.by_itself) << h.tick;
        EXPECT_EQ(h.on, ladder) << h.tick;
        EXPECT_NEAR(h.y, -58.9 + 0.1176 * h.tick - 0.15, 1e-6) << h.tick;
    }
    // Sneaking it holds on (LivingEntity.handleOnClimbable: "isSuppressingSlidingDownLadder()"), and only its packets count.
    w.kind.carefully = w.kind.crouches = true;
    w.put(7.3, -58.9, 5.5);
    w.m.vel[1] = kFalls;
    w.go(0, 0.05, 0, 10, false);
    EXPECT_NEAR(w.b.move_dist, 10 * 0.05 * 0.6, 1e-6);
}

// Entity.makeStuckInBlock holds the next move, whoever makes it: the server's repeats its client's, which was held already.
TEST(PlayerSteps, InACobwebTheWayIsHeldTwice) {
    Goer w;
    for (i32 x = 1; x < 15; ++x) w.dim.set_block(x, -60, 5, state_of("minecraft:cobweb"));
    w.stand(2.5, -60.0, 5.5);
    w.go(0.05, 0, 0, 4);
    EXPECT_NEAR(w.b.move_dist, 4 * 0.05 * 0.25 * 0.6, 1e-7);
}

// ---- what else its travel goes by: the block under it and beside it, what it is in, and what it has drunk. The numbers are
// worked out from the jar's formulas: gravity 0.08, 0.98 of the height and 0.91 of the rest left by the air, 0.6 by a block.

// Entity.updateFluidInteraction: a player is pushed by the mean of its cells x 0.014 (WATER_FLOW_SCALE), and the water leaves
// 0.8 of what it goes by. So one that stands still in it is carried by 0.014, 0.0252, 0.03416 ... 0.07 a tick, as far as the
// server's own move of it goes: with the twenty-eighth that is 1.6805 blocks, 1.0083 of the way that counts. The others hear it.
TEST(PlayerTravel, WaterThatFlowsCarriesIt) {
    Goer w;
    const BlockState source = state_of("minecraft:water");  // (level 0, and behind it each a level lower)
    for (i32 x = 2; x < 9; ++x) w.dim.set_block(x, -60, 5, static_cast<BlockState>(source + (x - 2)));
    w.put(4.5, -60.0, 5.5);
    w.ticks = 1, w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.0112, 1e-7);
    for (const double v : {0.02016, 0.027328}) {
        w.go(0, 0, 0);
        EXPECT_NEAR(w.m.vel[0], v, 1e-7) << w.ticks;
        EXPECT_NEAR(w.m.vel[2], 0.0, 1e-12) << w.ticks;
    }
    w.go(0, 0, 0, 26);
    ASSERT_EQ(w.when(), Ticks{28});
    EXPECT_TRUE(w.heard[0].by_itself);
    EXPECT_EQ(w.heard[0].what, phys::kHeardWade);
    EXPECT_NEAR(w.heard[0].x, 4.5 + 0.0698646, 1e-6);
    EXPECT_NEAR(w.b.swim_volume, 0.0698646 * std::sqrt(0.2) * 0.35, 1e-7);
    // The packet that takes it in is no push by itself: its tick alone looks at what it is in (Entity.updateFluidInteraction).
    w.put(4.5, -60.0, 5.5);
    w.go(0, 0, 0);
    EXPECT_NEAR(w.m.vel[0], 0.014 * 0.8, 1e-7);
}

// Entity.restituteMovementAfterCollisions, on slime (getBounceRestitution 1): by 0.5 down on to it from 0.3 over it, six tenths
// of the tick. It goes back up by what it came with, 0.5, and the 0.048 that gravity has not had - of which the air
// leaves 1 - 0.6 x 0.02 - and then has its tick of gravity and air like anybody.
TEST(PlayerTravel, SlimeThrowsItBack) {
    Goer w;
    for (i32 x = 0; x < 16; ++x) w.dim.set_block(x, -61, 5, state_of("minecraft:slime_block"));
    const auto lands = [&] {
        w.put(2.5, -59.7, 5.5);
        w.m.vel[1] = -0.5;
        w.tick();
        EXPECT_TRUE(w.own.on_ground);
    };
    lands();
    EXPECT_NEAR(w.m.vel[1], (0.548 * 0.988 - 0.08) * 0.98, 1e-7);
    // Its client says that it goes up, off the ground that the server has it on: a jump (handleMovePlayer), of the higher of the
    // two.
    w.packet(0, 0.4521955, 0, false);
    EXPECT_NEAR(w.m.vel[1], 0.4521955, 1e-7);
    w.m.vel[1] = 0.1, w.own.on_ground = true;
    w.packet(0, 0.1, 0, false);
    EXPECT_EQ(w.m.vel[1], kJump);
    // Who sneaks is held (isSuppressingBounce), and so is who comes down by no more than a tick of gravity: it stands.
    w.kind.carefully = true;
    lands();
    EXPECT_EQ(w.m.vel[1], kFalls);
    w.kind.carefully = false;
    w.stand(2.5, -60.0, 5.5);
    EXPECT_EQ(w.m.vel[1], kFalls);
}

// LivingEntity.travelInAir: "movementY += (0.05 * (amplifier + 1) - movement.y) * 0.2", in the place of gravity.
TEST(PlayerTravel, WhoLevitatesRises) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.b.levitation = 1;
    for (const double v : {0.0098, 0.0174832, 0.0235068}) {
        w.tick();
        EXPECT_NEAR(w.m.vel[1], v, 1e-7);
    }
    EXPECT_FALSE(w.own.on_ground);
    for (u32 i = 0; i < 100; ++i) w.tick();
    EXPECT_NEAR(w.m.vel[1], 0.0098 / (1.0 - 0.8 * 0.98), 1e-7);  // as fast as it gets
    w.stand(2.5, -60.0, 5.5);
    w.b.levitation = 3;
    w.tick();
    EXPECT_NEAR(w.m.vel[1], 0.15 * 0.2 * 0.98, 1e-7);
}

// LivingEntity.getEffectiveGravity: 0.01 of who falls slowly, for as long as it falls.
TEST(PlayerTravel, WhoFallsSlowlyFallsByAnEighth) {
    Goer w;
    w.put(2.5, -50.0, 5.5);
    w.b.slow_falling = true;
    for (const double v : {-0.0098, -0.0194040, -0.0288159}) {
        w.tick();
        EXPECT_NEAR(w.m.vel[1], v, 1e-7);
    }
    EXPECT_FALSE(w.own.on_ground);
    w.stand(2.5, -60.0, 5.5);
    w.b.slow_falling = true;
    w.tick();
    EXPECT_NEAR(w.m.vel[1], -0.0098, 1e-9);
    EXPECT_TRUE(w.own.on_ground);
    w.go(0, kJump, 0, 1, false);  // (up it goes as anybody does)
    EXPECT_NEAR(w.m.vel[1], (kJump - 0.08) * 0.98, 1e-7);
}

// Honey: four tenths of its way (getSpeedFactor), whoever moves it - its client's packet, or the server -; half its jump
// (getJumpFactor); and what falls past it by more than 0.13 slides on by 0.05, and as much slower ahead
// (HoneyBlock.entityInside).
TEST(PlayerTravel, HoneyHoldsIt) {
    Goer w;
    for (i32 x = 0; x < 16; ++x) w.dim.set_block(x, -61, 5, state_of("minecraft:honey_block"));
    w.stand(2.5, -60.0625, 5.5);
    w.m.vel[0] = 0.4;
    w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.4 * 0.6 * 0.91, 1e-7);
    w.stand(2.5, -60.0625, 5.5);
    w.m.vel[0] = 0.4;
    w.go(0, 0, 0);
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.4 * 0.4 * 0.6 * 0.91, 1e-7);
    w.stand(2.5, -60.0625, 5.5);
    w.go(0, 0.21, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (0.42 * 0.5 - 0.08) * 0.98, 1e-7);
    // Its side is at 3.05, in the block and not yet at the honey, which begins at 3.0625.
    for (i32 y = -58; y < -52; ++y) w.dim.set_block(3, y, 5, state_of("minecraft:honey_block"));
    w.put(2.75, -55.0, 5.5);
    w.m.vel[1] = -0.3, w.m.vel[2] = 0.06;
    w.go(0, -0.3, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (-0.05 - 0.08) * 0.98, 1e-7);
    EXPECT_NEAR(w.m.vel[2], 0.06 * 0.91 * 0.05 / 0.3, 1e-7);
}

// Soul sand slows it as honey does, and lets it jump - and does not slow who has all of MOVEMENT_EFFICIENCY (Soul Speed).
TEST(PlayerTravel, SoulSandSlowsIt) {
    Goer w;
    for (i32 x = 0; x < 16; ++x) w.dim.set_block(x, -61, 5, state_of("minecraft:soul_sand"));
    w.stand(2.5, -60.125, 5.5);
    w.m.vel[0] = 0.4;
    w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.4 * 0.6 * 0.91, 1e-7);
    w.stand(2.5, -60.125, 5.5);
    w.go(0, kJump, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (kJump - 0.08) * 0.98, 1e-7);
    w.kind.movement_efficiency = 1.0;
    w.stand(2.5, -60.125, 5.5);
    w.m.vel[0] = 0.4;
    w.go(0, 0, 0);
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.6 * 0.91, 1e-7);
}

// computeModifiedFriction, of the air: 1 - (1 - 0.98) x AIR_DRAG_MODIFIER of its fall is left - of who stands, too.
TEST(PlayerTravel, WhatTheAirLeavesIsItsAttributes) {
    Goer w;
    w.kind.air_drag_modifier = 2.0;
    w.stand(2.5, -60.0, 5.5);
    EXPECT_NEAR(w.m.vel[1], -0.08 * 0.96, 1e-7);
    w.go(0, 0, 0);
    EXPECT_NEAR(w.m.vel[1], -0.08 * 0.96, 1e-7);
    w.go(0, kJump, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (kJump - 0.08) * 0.96, 1e-7);
}

// LivingEntity.getJumpBoostPower: a tenth of a block a tick more a level, which no block takes a part of.
TEST(PlayerTravel, JumpBoostIsATenthALevel) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.b.jump_boost = 2;
    w.go(0, 0.62, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (0.42 + 0.2 - 0.08) * 0.98, 1e-7);
    for (i32 x = 0; x < 16; ++x) w.dim.set_block(x, -61, 5, state_of("minecraft:honey_block"));
    w.stand(2.5, -60.0625, 5.5);
    w.b.jump_boost = 2;
    w.go(0, 0.41, 0, 1, false);
    EXPECT_NEAR(w.m.vel[1], (0.42 * 0.5 + 0.2 - 0.08) * 0.98, 1e-7);
}

// Put somewhere, it has no velocity, and its travel finds what is under it before its client says a word.
TEST(PlayerSteps, WhereItIsPutItFindsTheGround) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.fall(0.0, kJump, -60.0);
    w.dim.set_block(8, -51, 5, state_of("minecraft:stone"));
    w.m.pos[0] = 8.5, w.m.pos[1] = -50.0;
    w.put_down();
    w.tick();
    EXPECT_EQ(w.m.vel[1], kFalls);
    w.tick();
    EXPECT_TRUE(w.own.on_ground && w.own.stands && w.b.has_support);
    EXPECT_EQ(w.b.support[0], 8);
    EXPECT_EQ(w.b.support[1], -51);
    EXPECT_EQ(w.m.vel[1], kFalls);
    // In the air it falls, faster every tick, until its client says something of it - though /tp has put it on the ground
    // (TeleportCommand.performTeleport: setOnGround(true)).
    w.m.pos[0] = 3.5;
    w.put_down();
    w.b.on_ground = w.own.on_ground = true;
    for (const double falls : {-0.0784, -0.155232, -0.230527, -0.304317, -0.376630}) {
        w.tick();
        EXPECT_NEAR(w.m.vel[1], falls, 1e-6);
    }
    EXPECT_FALSE(w.own.on_ground);
}

// A hit is a velocity, which goes through one tick of that travel before anybody is told of it: half of what it had and 0.4
// away and up (LivingEntity.knockback), then the ground's friction and a tick of gravity. And it is a way: it counts.
TEST(PlayerSteps, WhatThrowsItIsTravelled) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.m.vel[0] = 0.4, w.m.vel[1] = w.m.vel[1] / 2.0 + 0.4;  // 0.3608
    w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.6 * 0.91, 1e-7);
    EXPECT_NEAR(w.m.vel[1], (0.3608 - 0.08) * 0.98, 1e-7);
    EXPECT_FALSE(w.own.on_ground);
    EXPECT_NEAR(w.b.move_dist, 0.4 * 0.6, 1e-6);
    EXPECT_NEAR(w.own.at[0], 2.9, 1e-9);  // (from there it pushes what it touches)
    EXPECT_NEAR(w.own.at[1], -60.0 + 0.3608, 1e-6);
    // Its client is told, and is off the ground with its next packet - which is no jump: it was not on it here either.
    w.go(0.2184, 0.2752, 0, 1, false);
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.6 * 0.91 * 0.91, 1e-6);
    EXPECT_NEAR(w.m.vel[1], (0.275184 - 0.08) * 0.98, 1e-6);
    EXPECT_EQ(w.jumps, 0u);
}

// ServerPlayer.jumpFromGround: "if (player.onGround() && !isOnGround && movedUpwards)", of the server's own body.
TEST(PlayerThrow, AJumpIsOneOffTheGroundItsBodyIsOnHere) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.go(0, kJump, 0, 1, false);
    EXPECT_EQ(w.jumps, 1u);
    EXPECT_EQ(w.told, 1u);
    EXPECT_NEAR(w.m.vel[1], (kJump - 0.08) * 0.98, 1e-7);
    w.go(0, 0.3332, 0, 1, false);  // (higher: that is the same one)
    EXPECT_EQ(w.jumps, 1u);
    // A client that is down again sooner than anybody falls may go up at once: here its body goes up for six ticks of a jump -
    // by 0.42, 0.333, 0.248, 0.165, 0.083 and 0.003 - and is down with the seventh, whatever its client says of the ground.
    w.stand(2.5, -60.0, 5.5);
    w.go(0, kJump, 0, 1, false);
    w.go(0, -kJump, 0, 1, true);
    w.go(0, kJump, 0, 1, false);
    EXPECT_EQ(w.jumps, 1u);
    w.go(0, -kJump, 0, 1, true);
    w.go(0, 0, 0, 2);
    EXPECT_FALSE(w.own.on_ground);
    w.go(0, 0, 0, 1);
    EXPECT_TRUE(w.own.on_ground);
    w.go(0, kJump, 0, 1, false);
    EXPECT_EQ(w.jumps, 2u);
    // One too weak to leave the ground costs what a jump costs, and is no velocity to tell of (getJumpPower() <= 1.0E-5F).
    w.kind.jump_strength = 0.0f;
    w.stand(2.5, -60.0, 5.5);
    w.go(0, 0.1, 0, 1, false);
    EXPECT_EQ(w.jumps, 1u);
    EXPECT_EQ(w.told, 0u);
}

// What is left of a throw from tick to tick, while its client stays where it is: off the ground at once - so that nothing that
// hits it now lifts it again -, slowed by the ground's friction in the first tick (block x 0.91) and by the air's until it is
// down, with the sixth; and gone below 0.003, all but the tick of gravity of who stands. The next blow keeps half of that.
TEST(PlayerThrow, ItDiesAwayTickByTick) {
    Goer w;
    const auto thrown = [&](const std::vector<double>& x) {
        const double y[] = {0.2751840, 0.1912803, 0.1090547, 0.0284736, -0.0504958, kFalls, kFalls, kFalls};
        w.stand(2.5, -60.0, 5.5);
        w.m.vel[0] = 0.4, w.m.vel[1] = w.m.vel[1] / 2.0 + 0.4;
        for (u32 i = 0; i < x.size(); ++i) {
            w.tick();
            EXPECT_NEAR(w.m.vel[0], x[i], 1e-6) << "tick " << i + 1;
            EXPECT_NEAR(w.m.vel[1], y[i], 1e-6) << "tick " << i + 1;
            EXPECT_EQ(w.own.on_ground, i >= 5) << "tick " << i + 1;
        }
    };
    thrown({0.2184000, 0.1987440, 0.1808571, 0.1645799, 0.1497677, 0.1362887, 0.0744136, 0.0406298});
    for (u32 i = 0; i < 6; ++i) w.tick();
    EXPECT_EQ(w.m.vel[0], 0.0);
    EXPECT_EQ(w.m.vel[1], kFalls);
    // On ice: 0.98 x 0.91 of it, and then the same but for the ground.
    for (i32 x = 0; x < 16; ++x) w.dim.set_block(x, -61, 5, state_of("minecraft:packed_ice"));
    thrown({0.3567200, 0.3246152, 0.2953999, 0.2688139, 0.2446206, 0.2226048, 0.1985190, 0.1770392});
}

// LivingEntity.tick: "super.tick(); updatingUsingItem(); ... aiStep()". What a player drinks may throw it, in the middle of its
// tick: by that it travels at once.
TEST(PlayerThrow, WhatItDrinksThrowsItBeforeItTravels) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    {
        phys::World world{w.dim, w.scratch};
        phys::player_base_tick(world, w.kind, w.m, w.b);
    }
    w.m.vel[0] = 0.4, w.m.vel[1] = 0.3608;
    phys::World world{w.dim, w.scratch};
    phys::player_travel(world, w.kind, w.m, w.b, w.own, &w.leg, 0, w.known, 0.0f, 0.0f);
    EXPECT_NEAR(w.m.vel[0], 0.4 * 0.6 * 0.91, 1e-7);
    EXPECT_NEAR(w.m.vel[1], (0.3608 - 0.08) * 0.98, 1e-7);
    EXPECT_FALSE(w.own.on_ground);
    EXPECT_EQ(w.m.pos[0], 2.5);
}

// Entity.move: a wall ends the way there, and the velocity - and its client, which the travel does not move, is told so.
TEST(PlayerThrow, AWallStopsIt) {
    Goer w;
    for (i32 y = -60; y < -57; ++y) w.dim.set_block(3, y, 5, state_of("minecraft:stone"));
    w.stand(2.5, -60.0, 5.5);
    w.m.vel[0] = 0.4, w.m.vel[1] = 0.3608, w.m.vel[2] = 0.2;
    w.tick();
    EXPECT_EQ(w.m.vel[0], 0.0);  // (it had a fifth of a block)
    EXPECT_NEAR(w.m.vel[1], (0.3608 - 0.08) * 0.98, 1e-7);
    EXPECT_NEAR(w.m.vel[2], 0.2 * 0.6 * 0.91, 1e-7);
}

// SlimeBlock.stepOn slows who stands on it and goes along. Whom a push has just lifted does not stand, whatever its client last
// said: 0.1 up of a tick of gravity down is off the ground (AbstractArrow.doKnockback).
TEST(PlayerThrow, SlimeDoesNotHoldWhoIsPushedOffIt) {
    Goer w;
    for (i32 x = 0; x < 16; ++x) w.dim.set_block(x, -61, 5, state_of("minecraft:slime_block"));
    w.stand(2.5, -60.0, 5.5);
    w.m.vel[0] = 0.2, w.m.vel[1] += 0.1;
    w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.2 * 0.8 * 0.91, 1e-7);
    EXPECT_NEAR(w.m.vel[1], (0.0216 - 0.08) * 0.98, 1e-7);
    // Along the ground it does: 0.4 and a fifth of the height it goes by of what the ground's friction left.
    w.stand(2.5, -60.0, 5.5);
    w.m.vel[0] = 0.2;
    w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.2 * 0.8 * 0.91 * (0.4 + 0.0784 * 0.2), 1e-7);
}

// Its client stands where there is no block: on one of its own, and here it falls, faster every tick, as on a vanilla server - or
// on who is a wall himself (a shulker): on that its travel ends, so that a blow finds it on the ground, and lifts it.
// Entity.verticalCollisionBelow, which its connection asks before its next packet, says which.
TEST(PlayerThrow, WhomItsClientStandsOnHoldsIt) {
    Goer w;
    w.put(2.5, -55.0, 5.5);
    w.m.vel[1] = kFalls;
    w.packet(0, 0, 0, true);
    for (double falls = kFalls; falls > -0.3;) {
        w.tick();
        falls = (falls - 0.08) * 0.98;
        EXPECT_NEAR(w.m.vel[1], falls, 1e-6);
        EXPECT_FALSE(w.own.on_ground || w.b.vertical_collision_below) << falls;
    }
    w.walls.push_back({{2.0, -56.0, 5.0}, {3.0, -55.0, 6.0}});
    for (u32 i = 0; i < 4; ++i) {
        w.tick();
        EXPECT_TRUE(w.own.on_ground && w.b.vertical_collision_below) << i;
        EXPECT_EQ(w.m.vel[1], kFalls) << i;
    }
    w.walls.clear();
    // Where it says it does not, it falls.
    w.go(0, -0.1, 0, 2, false);
    EXPECT_FALSE(w.own.on_ground);
    EXPECT_LT(w.m.vel[1], -0.2);
}

// A client that goes up and down by a hair, as often as it likes in one tick, has jumped every time - and is pushed 0.2 ahead,
// if it sprints, by the first sixteen of them (phys::kJumpPushes).
TEST(PlayerThrow, NoHeapOfJumpsHoldsItFast) {
    Goer w;
    w.kind.sprints = true;
    w.yaw = -90.0f;
    w.stand(2.5, -60.0, 5.5);
    const auto hop = [&](u32 times) {
        for (; times; --times) w.packet(0, 0.001, 0, false), w.packet(0, -0.001, 0, true);
    };
    hop(10);  // (as many as a second of an honest client's ticks can bring: each counts)
    EXPECT_NEAR(w.m.vel[0], 10 * 0.2, 1e-6);
    hop(4990);
    EXPECT_EQ(w.jumps, 5000u);
    EXPECT_NEAR(w.m.vel[0], phys::kJumpPushes * 0.2, 1e-6);
    // Thirty of them in every tick, and in the air as each tick ends, so that nothing but the air slows it: 3.2 on, and 0.91 of
    // it left, is 35.6 at the most. (Each a push would be 66: phys::kFastest.)
    double furthest = 0;
    for (u32 tick = 0; tick < 200; ++tick) {
        w.packet(0, 0.001, 0, false);
        w.tick();
        furthest = std::max(furthest, w.own.at[0] - 2.5);
        w.packet(0, -0.001, 0, true);
        hop(29);
    }
    EXPECT_GT(furthest, 30.0);
    EXPECT_LT(furthest, 35.7);
}

// What a player's body is swept along is held to phys::kFastest an axis; and what is no number is no velocity.
TEST(PlayerThrow, NoThrowTakesItAcrossTheWorld) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    w.m.vel[0] = 1000.0, w.m.vel[1] = kJump;
    w.tick();
    EXPECT_NEAR(w.own.at[0], 2.5 + phys::kFastest, 1e-9);
    EXPECT_LE(w.m.vel[0], phys::kFastest);
    EXPECT_GT(w.m.vel[0], 0.0);
    for (const double none : {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        w.stand(2.5, -60.0, 5.5);
        w.m.vel[2] = none;
        w.tick();
        EXPECT_EQ(w.m.vel[0], 0.0);
        EXPECT_EQ(w.m.vel[1], kFalls);
        EXPECT_EQ(w.m.vel[2], 0.0);
    }
}

// Entity.restituteMovementAfterCollisions: a bounce goes by how much of its velocity took it as far as it got. A cobweb takes the
// velocity and lets go of what it held: that divides by nought, and Entity.setDeltaMovement passes over what is not finite.
TEST(PlayerThrow, ABounceByNoVelocityIsNone) {
    Goer w;
    w.kind.bounciness = 1.0;
    w.dim.set_block(2, -58, 5, state_of("minecraft:stone"));  // (a fifth of a block over its head)
    w.stand(2.5, -60.0, 5.5);
    w.b.stuck[0] = 0.25, w.b.stuck[1] = 0.05, w.b.stuck[2] = 0.25;
    w.m.vel[1] = 5.0;
    phys::World world{w.dim, w.scratch};
    phys::move(world, w.kind, w.m, w.b, 0.0, 5.0, 0.0);  // (a quarter of a block, as it is held)
    EXPECT_TRUE(w.b.vertical_collision);
    for (const double v : w.m.vel) EXPECT_EQ(v, 0.0);
    // With a velocity it does: back by what it came with, less the share of a tick's gravity and drag of the way it had.
    w.stand(2.5, -60.0, 5.5);
    w.m.vel[1] = 0.4;
    phys::move(world, w.kind, w.m, w.b, 0.0, 0.4, 0.0);
    EXPECT_NEAR(w.m.vel[1], (0.5 * 0.08 - 0.4) * (1.0 - 0.5 * 0.02), 1e-7);
}

// LivingEntity.travelFallFlying, worked out by hand for one that goes east by a block a tick and down by a tenth.
TEST(PlayerThrow, WhoGlidesGoesWhereItLooks) {
    Goer w;
    const auto glide = [&](float pitch) {
        w.put(2.5, -50.0, 5.5);
        w.own.glides = true;
        w.yaw = -90.0f, w.pitch = pitch;
        w.m.vel[0] = 1.0, w.m.vel[1] = -0.1;
        w.b.fall_distance = 20;
        w.tick();
        EXPECT_NEAR(w.m.vel[2], 0.0, 1e-6);
        EXPECT_FALSE(w.own.on_ground);
    };
    // Lying flat: a quarter of its weight pulls (-0.12), a tenth of the fall goes ahead (1.012, -0.108), and a tenth of what
    // that is faster than it came is taken back (1.0108). Of that 0.99 is left, and 0.98 of the height.
    glide(0.0f);
    EXPECT_NEAR(w.m.vel[0], 1.0108 * 0.99, 1e-6);
    EXPECT_NEAR(w.m.vel[1], -0.108 * 0.98, 1e-6);
    EXPECT_EQ(w.b.fall_distance, 1.0);  // checkFallDistanceAccumulation: nobody that comes down so slowly has fallen far
    // Thirty degrees up: cos^2 is 0.75, so -0.135 and then -0.124875 and 1.010125; half of its speed x 0.04 is 0.02 back and
    // 0.064 up; and a tenth of the way to the speed it came with.
    glide(-30.0f);
    EXPECT_NEAR(w.m.vel[0], 0.9911125 * 0.99, 1e-4);
    EXPECT_NEAR(w.m.vel[1], -0.060875 * 0.98, 1e-4);
    // Through a vine it glides on (LivingEntity.onClimbable: "if (isFallFlying() && state.is(BlockTags.CAN_GLIDE_THROUGH))
    // return false"), and a ladder it holds on to - for good (travelFallFlying: stopFallFlying).
    w.climbs = true;
    w.dim.set_block(2, -50, 5, state_of("minecraft:vine"));
    glide(0.0f);
    EXPECT_NEAR(w.m.vel[0], 1.0108 * 0.99, 1e-6);
    EXPECT_TRUE(w.own.glides);
    EXPECT_FALSE(w.b.climbs);
    w.dim.set_block(2, -50, 5, state_of("minecraft:ladder"));
    glide(0.0f);
    EXPECT_FALSE(w.own.glides);
    w.dim.set_block(2, -50, 5, state_of("minecraft:air"));
    w.climbs = false;
    // Without its wings it falls like anybody (updateFallFlying: "if (!canGlide()) setSharedFlag(7, false)").
    w.put(2.5, -50.0, 5.5);
    w.own.glides = true, w.own.wings = false;
    w.m.vel[0] = 1.0, w.m.vel[1] = -0.1;
    w.tick();
    EXPECT_FALSE(w.own.glides);
    EXPECT_NEAR(w.m.vel[0], 1.0 * 0.91, 1e-6);
    EXPECT_NEAR(w.m.vel[1], (-0.1 - 0.08) * 0.98, 1e-7);
    // Into a wall it goes no further; and on the ground, or at something to climb, it glides no more.
    for (i32 y = -52; y < -46; ++y) w.dim.set_block(3, y, 5, state_of("minecraft:stone"));
    glide(0.0f);
    EXPECT_EQ(w.m.vel[0], 0.0);
    EXPECT_TRUE(w.own.glides);
    w.climbs = true;
    w.tick();
    EXPECT_FALSE(w.own.glides);
    w.climbs = false;
    w.stand(2.5, -60.0, 5.5);
    w.own.glides = true;
    w.tick();
    EXPECT_FALSE(w.own.glides);
    EXPECT_EQ(w.m.vel[1], kFalls);
}

// Player.maybeBackOffFromEdge, of its own travel: who sneaks is pushed no further than there is something under it. It is 0.6
// wide, so over the edge of a block it stands in the middle of with 0.8: of 0.9 a twentieth is taken, again and again, until
// 0.75 are left. What it was to go it keeps for the next tick (0.6 x 0.91 of it).
TEST(PlayerThrow, WhoSneaksIsPushedOverNoEdge) {
    Goer w;
    const auto block = [&](i32 x, i32 y, i32 z, const char* name) { w.dim.set_block(x, y, z, state_of(name)); };
    const auto pushed = [&](double x, double z, double y = kFalls) {
        w.stand(2.5, -57.0, 5.5);
        w.m.vel[0] = x, w.m.vel[1] = y, w.m.vel[2] = z;
        w.tick();
    };
    block(2, -58, 5, "minecraft:stone");
    pushed(0.9, 0);
    EXPECT_NEAR(w.own.at[0], 3.4, 1e-9);
    w.kind.carefully = true;
    pushed(0.9, 0);
    EXPECT_NEAR(w.own.at[0], 3.25, 1e-9);
    EXPECT_NEAR(w.m.vel[0], 0.9 * 0.6 * 0.91, 1e-6);
    pushed(0, -0.9);
    EXPECT_NEAR(w.own.at[2], 4.75, 1e-9);
    // Thrown up it goes where it is thrown.
    pushed(0.9, 0, 0.3);
    EXPECT_NEAR(w.own.at[0], 3.4, 1e-9);
    // Half a block down is a step, and no edge.
    block(3, -58, 5, "minecraft:stone_slab");
    pushed(0.9, 0);
    EXPECT_NEAR(w.own.at[0], 3.4, 1e-9);
    // Along x there is a block, and along z: but not where both would take it.
    block(3, -58, 5, "minecraft:stone");
    block(2, -58, 6, "minecraft:stone");
    pushed(0.9, 0.9);
    EXPECT_NEAR(w.own.at[0], 3.25, 1e-9);
    EXPECT_NEAR(w.own.at[2], 6.25, 1e-9);
    block(3, -58, 5, "minecraft:air");
    // Who is a wall himself is something to stand on (Level.noCollision asks for both).
    w.walls.push_back({{3.0, -58.0, 5.0}, {4.0, -57.0, 6.0}});
    pushed(0.9, 0);
    EXPECT_NEAR(w.own.at[0], 3.4, 1e-9);
    w.walls.clear();
    // isAboveGround: in the air too, as long as what it has fallen and what is left to the ground are a step together (0.6).
    for (const double fallen : {0.2, 0.4}) {
        w.put(2.5, -56.7, 5.5);
        w.b.fall_distance = fallen;
        w.m.vel[0] = 0.9, w.m.vel[1] = -0.1;
        w.tick();
        EXPECT_NEAR(w.own.at[0], fallen < 0.3 ? 3.25 : 3.4, 1e-9) << fallen;
    }
    // Whoever steps down five blocks (the attribute step_height) finds the ground there, and no edge.
    w.kind.max_up_step = 5.0f;
    w.dim.set_block(2, -48, 5, state_of("minecraft:stone"));
    for (const double top : {-52.0, -53.0}) {
        w.stand(2.5, -47.0, 5.5);
        w.dim.set_block(3, static_cast<i32>(top) - 1, 5, state_of("minecraft:stone"));
        w.m.vel[0] = 0.9;
        w.tick();
        EXPECT_NEAR(w.own.at[0], top == -52.0 ? 3.4 : 3.25, 1e-9) << top;
        w.dim.set_block(3, static_cast<i32>(top) - 1, 5, state_of("minecraft:air"));
    }
    w.kind.max_up_step = 0.6f;
    // Who flies goes over every edge.
    w.put(2.5, -57.0, 5.5);
    w.kind.flies = true, w.kind.steps = false;
    w.m.vel[0] = 0.9, w.m.vel[1] = -0.1;
    w.tick();
    EXPECT_NEAR(w.own.at[0], 3.4, 1e-9);
}

// Player.travel, of who flies: nothing falls, and six tenths of a height are left where the air leaves nine of the rest.
TEST(PlayerThrow, WhoFliesComesToRest) {
    Goer w;
    w.kind.flies = true, w.kind.steps = false;
    w.put(2.5, -50.0, 5.5);
    w.tick();
    for (const double v : w.m.vel) EXPECT_EQ(v, 0.0);
    w.m.vel[0] = 0.5, w.m.vel[1] = 0.3;
    w.tick();
    EXPECT_NEAR(w.m.vel[0], 0.5 * 0.91, 1e-7);
    EXPECT_NEAR(w.m.vel[1], 0.3 * 0.6, 1e-12);
    for (i32 y = -52; y < -46; ++y) w.dim.set_block(3, y, 5, state_of("minecraft:stone"));
    w.tick();
    EXPECT_EQ(w.m.vel[0], 0.0);
    EXPECT_NEAR(w.m.vel[1], 0.3 * 0.36, 1e-12);
}

// What a client says is any number. Every way that vanilla lets a packet take somebody counts towards the next step - a tick's
// first, its fifth, from the fourth's place to the fifth's on the other side of where it began, and that of one that glides -,
// and one across the world, where nobody is asked, does not.
TEST(PlayerSteps, AWayWithoutEndIsNone) {
    Goer w;
    w.stand(2.5, -60.0, 5.5);
    double way = 0;
    for (const double far : {10.0, -22.3, 42.3, -73.3}) {
        w.go(far, 0, 0);
        way += std::fabs(far);
        EXPECT_NEAR(w.b.move_dist, way * 0.6, 1e-4) << far;
    }
    const float dist = w.b.move_dist;
    for (const double far : {240.0, 2.0e7}) {
        w.go(far, 0, 0);
        EXPECT_EQ(w.b.move_dist, dist) << far;
    }
    // The next step lies ahead of whatever way it has behind it.
    w.stand(2.5, -60.0, 5.5);
    w.b.move_dist = 3.0e9f;
    w.go(0.5, 0, 0);
    EXPECT_EQ(w.when(), Ticks{1});
    EXPECT_GE(w.b.next_step, 3.0e9f);
}

// handlePlayerPositionChange, "moved too quickly!": squared, a hundred from where its tick on the server began - three hundred of
// who glides - for each packet since, up to five, and for a sixth and all behind it one packet's; and as much more as the
// velocity the server knows of takes it in a tick, whichever way that goes.
TEST(PlayerSteps, HowFarAPacketMayTakeIt) {
    const double first[3] = {100.5, -60.0, -8.5}, stands[3] = {0, kFalls, 0};
    const auto refused = [&](double far, u32 packets, bool glides, const double (&vel)[3]) {
        const double to[3] = {first[0] + far * 2 / 7, first[1] + far * 3 / 7, first[2] - far * 6 / 7};  // (2, 3 and 6 are 7)
        return phys::too_quick(first, to, vel, packets, glides);
    };
    EXPECT_FALSE(refused(10.0, 1, false, stands));
    for (u32 packets = 1; packets <= 5; ++packets) {
        EXPECT_FALSE(refused(10.0 * std::sqrt(packets) - 0.01, packets, false, stands)) << packets;
        EXPECT_TRUE(refused(10.0 * std::sqrt(packets) + 0.01, packets, false, stands)) << packets;
        EXPECT_FALSE(refused(std::sqrt(300.0 * packets) - 0.01, packets, true, stands)) << packets;
        EXPECT_TRUE(refused(std::sqrt(300.0 * packets) + 0.01, packets, true, stands)) << packets;
    }
    for (const u32 packets : {6u, 7u, 20u, 255u}) {
        EXPECT_FALSE(refused(9.99, packets, false, stands)) << packets;
        EXPECT_TRUE(refused(10.01, packets, false, stands)) << packets;
        EXPECT_FALSE(refused(17.32, packets, true, stands)) << packets;
        EXPECT_TRUE(refused(17.33, packets, true, stands)) << packets;
    }
    // Thrown by ten blocks a tick: another hundred.
    const double thrown[3] = {8.0, 0.0, -6.0};
    EXPECT_FALSE(refused(std::sqrt(200.0) - 0.01, 1, false, thrown));
    EXPECT_TRUE(refused(std::sqrt(200.0) + 0.01, 1, false, thrown));
    // As far as a place can be said to be (Game::on_move holds it to that), and nowhere else at all.
    EXPECT_TRUE(refused(3.0e7, 5, true, thrown));
    EXPECT_FALSE(refused(0.0, 255, false, stands));
}

// Game::player_kind asks a player's attributes for its travel only where one of them is its own: the rest is a Kind's.
TEST(PlayerSteps, WhatAKindHasByItselfIsAPlayers) {
    const phys::AttributeValues player = phys::default_attributes(entity_type::kPlayer);
    const phys::Kind kind = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
    EXPECT_EQ(kind.gravity, player.gravity);
    EXPECT_EQ(kind.max_up_step, static_cast<float>(player.step_height));
    EXPECT_EQ(kind.friction_modifier, player.friction_modifier);
    EXPECT_EQ(kind.air_drag_modifier, player.air_drag_modifier);
    EXPECT_EQ(kind.bounciness, player.bounciness);
    EXPECT_EQ(kind.water_efficiency, player.water_movement_efficiency);
    EXPECT_EQ(kind.movement_efficiency, player.movement_efficiency);
    EXPECT_EQ(kind.jump_strength, static_cast<float>(player.jump_strength));
}
