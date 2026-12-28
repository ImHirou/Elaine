// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's mind with no game: GoalSelector over scripted goals, the controls' arithmetic, a place to go.
//
// What is held here is the jar's code, read (net.minecraft.world.entity.ai.goal.GoalSelector, WrappedGoal;
// ai.control.LookControl, BodyRotationControl; ai.util.RandomPos, DefaultRandomPos, LandRandomPos): the cases
// are worked by hand from it. What a vanilla server shows of a mind - which goals run, where a mob walks - is
// compared by tools/vanilla/mob_probe.py, and the walks by tests/unit/walk_test.cpp.
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "ai/selector.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "members.hpp"
#include "states.hpp"

using namespace world;
namespace blk = proto::gen::block;

namespace {

// Goals as a script: what each would answer, and what was done to it, in order.
struct Script {
    std::vector<bool> usable, going;
    std::string log;
    bool can_use(u32 r) {
        log += "?" + std::to_string(r) + " ";
        return usable[r];
    }
    bool can_continue(u32 r) {
        log += "~" + std::to_string(r) + " ";
        return going[r];
    }
    void start(u32 r) { log += "+" + std::to_string(r) + " "; }
    void stop(u32 r) { log += "-" + std::to_string(r) + " "; }
    void tick(u32 r) { log += "t" + std::to_string(r) + " "; }
    std::string take() {
        std::string out;
        out.swap(log);
        if (!out.empty()) out.pop_back();
        return out;
    }
};

struct Selector {
    u32 running = 0;
    u8 locked[4] = {ai::kNoRow, ai::kNoRow, ai::kNoRow, ai::kNoRow};
    u8 disabled = 0;
    std::vector<ai::SelectorRow> rows;
    Script script;
    std::string tick() {
        ai::selector_tick(running, locked, disabled, rows, script);
        return script.take();
    }
    std::string tick_running() {
        ai::selector_tick_running(running, rows, false, script);
        return script.take();
    }
};

constexpr u8 kMove = ai::kFlagMove, kLook = ai::kFlagLook, kJump = ai::kFlagJump;

}  // namespace

// Goal.reducedTickDelay is "Mth.positiveCeilDiv(ticks, 2)": half, rounded up.
static_assert(ai::reduced_tick_delay(100) == 50 && ai::reduced_tick_delay(41) == 21 && ai::reduced_tick_delay(1) == 1 &&
              ai::reduced_tick_delay(0) == 0);
static_assert(ai::adjusted_tick_delay(41, true) == 41 && ai::adjusted_tick_delay(41, false) == 21);

// A goal is asked in row order, starts when it can be used, and is ticked in the tick it starts in.
TEST(Mind, ASelectorStartsWhatCanBeUsedInRowOrder) {
    Selector s;
    s.rows = {{0, kJump}, {1, kMove}, {2, kLook}};
    s.script.usable = {false, true, true};
    s.script.going = {true, true, true};
    EXPECT_EQ(s.tick(), "?0 ?1 +1 ?2 +2 t1 t2");
    EXPECT_EQ(s.running, 0b110u);
    EXPECT_EQ(s.locked[0], 1) << "MOVE";
    EXPECT_EQ(s.locked[1], 2) << "LOOK";
    // What runs is asked whether it goes on, what does not whether it can be used - and all that runs ticks.
    EXPECT_EQ(s.tick(), "~1 ~2 ?0 t1 t2");
}

// A goal of a lower priority number takes a flag from one of a greater; not the other way round, and the one
// that would not get the flag is not even asked (canUse draws: it is asked last).
TEST(Mind, APriorityTakesAFlagFromALesserOne) {
    Selector s;
    s.rows = {{3, kMove | kLook}, {5, kMove}, {7, kMove | kLook}};
    s.script.usable = {false, true, true};
    s.script.going = {true, true, true};
    EXPECT_EQ(s.tick(), "?0 ?1 +1 t1") << "row 2 wants MOVE, which row 1 holds with a lower number";
    s.script.usable[0] = true;
    EXPECT_EQ(s.tick(), "~1 ?0 -1 +0 t0") << "row 0 takes MOVE from row 1, which stops";
    EXPECT_EQ(s.running, 0b001u);
    EXPECT_EQ(s.tick(), "~0 t0") << "rows 1 and 2 cannot have MOVE: neither is asked";
    s.script.going[0] = false;
    EXPECT_EQ(s.tick(), "~0 -0 ?0 +0 t0") << "it stops, its flags are free, and it is the first to be asked again";
    s.script.usable[0] = false;
    s.script.going[0] = false;
    EXPECT_EQ(s.tick(), "~0 -0 ?0 ?1 +1 t1") << "with nobody holding MOVE the next in the rows gets it - and row 2 does not";
}

// Two goals of one priority: the one that holds a flag keeps it ("goal.getPriority() < this.getPriority()").
TEST(Mind, AnEqualPriorityDoesNotTakeAFlag) {
    Selector s;
    s.rows = {{4, kMove}, {4, kMove}};
    s.script.usable = {false, true};
    s.script.going = {true, true};
    EXPECT_EQ(s.tick(), "?0 ?1 +1 t1");
    s.script.usable[0] = true;
    EXPECT_EQ(s.tick(), "~1 t1");
}

// A goal that may not be interrupted keeps its flag from any priority.
TEST(Mind, AGoalThatMayNotBeInterruptedKeepsItsFlag) {
    Selector s;
    s.rows = {{1, kMove}, {6, kMove, false, false}};
    s.script.usable = {false, true};
    s.script.going = {true, true};
    EXPECT_EQ(s.tick(), "?0 ?1 +1 t1");
    s.script.usable[0] = true;
    EXPECT_EQ(s.tick(), "~1 t1");
}

// A goal with no flag runs beside anything; one with a disabled flag stops and is not asked.
TEST(Mind, FlagsThatAreDisabledStopWhatHasThem) {
    Selector s;
    s.rows = {{1, kMove}, {2, 0}, {3, kLook}};
    s.script.usable = {true, true, true};
    s.script.going = {true, true, true};
    EXPECT_EQ(s.tick(), "?0 +0 ?1 +1 ?2 +2 t0 t1 t2");
    s.disabled = kMove;
    EXPECT_EQ(s.tick(), "-0 ~1 ~2 t1 t2") << "not asked whether it goes on: goalContainsAnyFlags comes first";
    EXPECT_EQ(s.tick(), "~1 ~2 t1 t2");
    s.disabled = 0;
    EXPECT_EQ(s.tick(), "~1 ~2 ?0 +0 t0 t1 t2");
}

// The flag of a goal that was stopped by another in this look, and that the other did not take, stays its own
// until the selector next looks: a third goal that wants it is held to the stopped goal's priority.
TEST(Mind, AStoppedGoalsOtherFlagIsHeldUntilTheNextLook) {
    Selector s;
    s.rows = {{2, kMove}, {5, kMove | kLook}, {8, kLook}};
    s.script.usable = {false, true, false};
    s.script.going = {true, true, true};
    EXPECT_EQ(s.tick(), "?0 ?1 +1 t1");
    s.script.usable = {true, false, true};
    // Row 0 stops row 1 for MOVE. LOOK is still locked by row 1 (priority 5): row 2 (8) may not have it now...
    EXPECT_EQ(s.tick(), "~1 ?0 -1 +0 t0");
    EXPECT_EQ(s.locked[1], 1);
    // ...and gets it with the next look, when the lock of a goal that no longer runs is dropped.
    // (Row 1 is not asked: MOVE is row 0's, whose number is lower.)
    EXPECT_EQ(s.tick(), "~0 ?2 +2 t0 t2");
}

// On the ticks between two looks only the goals that ask for every tick are ticked.
TEST(Mind, BetweenLooksOnlyGoalsOfEveryTickAreTicked) {
    Selector s;
    s.rows = {{0, kJump, true}, {1, kMove}};
    s.script.usable = {true, true};
    s.script.going = {true, true};
    EXPECT_EQ(s.tick(), "?0 +0 ?1 +1 t0 t1");
    EXPECT_EQ(s.tick_running(), "t0");
}

// A row of a kind that is not ported is there and never runs: it is not asked.
TEST(Mind, ARowThatIsLeftOutNeverRuns) {
    Selector s;
    s.rows = {{2, kMove, false, true, true}, {5, kMove}};
    s.script.usable = {true, true};
    s.script.going = {true, true};
    EXPECT_EQ(s.tick(), "?1 +1 t1");
}

// LookControl.tick: two ticks of looking for every wish - the head turns towards what it looks at by no more
// than the speed it was given - then back to the body, ten degrees a tick.
TEST(Mind, TheHeadLooksForTwoTicksAndGoesBack) {
    ai::Mind m;
    ai::Self self{};
    self.x = 0.5, self.y = 0, self.z = 0.5, self.eye_height = 1.0f;
    self.yaw = 0, self.head_yaw = 0;
    m.body_yaw = 0;
    // A place due west, at the height of its eyes: yRot 90.
    ai::set_look_at(m, self, self.x - 4.0, self.eye_y(), self.z);
    ai::look_control(m, self);
    EXPECT_EQ(self.head_yaw, 10.0f) << "getHeadRotSpeed";
    EXPECT_EQ(self.pitch, 0.0f);
    ai::look_control(m, self);
    EXPECT_EQ(self.head_yaw, 20.0f);
    ai::look_control(m, self);  // the wish is over
    EXPECT_EQ(self.head_yaw, 10.0f);
    ai::look_control(m, self);
    EXPECT_EQ(self.head_yaw, 0.0f);
    // A place above: the pitch is nought again every tick, and then at most getMaxHeadXRot up.
    ai::set_look_at(m, self, self.x, self.eye_y() + 100.0, self.z + 1.0);
    ai::look_control(m, self);
    EXPECT_EQ(self.pitch, -40.0f);
}

// BodyRotationControl: the body follows yRot while the mob moves, and the head once it has been still for ten
// ticks - over ten more.
TEST(Mind, TheBodyFollowsTheWalkAndThenTheHead) {
    ai::Mind m;
    ai::Self self{};
    self.yaw = 90.0f, self.head_yaw = 30.0f;
    m.body_yaw = 0.0f;
    self.x = 1.0;
    ai::body_rotation(m, self, 0.0, 0.0);  // it moved a block
    EXPECT_EQ(m.body_yaw, 90.0f);
    EXPECT_EQ(self.head_yaw, 30.0f) << "within getMaxHeadYRot of the body";
    EXPECT_EQ(m.last_stable_head, 30.0f);
    // Still, the head held where it is: nothing for ten ticks...
    for (int i = 0; i < 10; ++i) ai::body_rotation(m, self, 1.0, 0.0);
    EXPECT_EQ(m.body_yaw, 90.0f);
    // ...then the body may be off by a tenth less of 75 degrees a tick: 60 off is within 67.5, not within 52.5.
    ai::body_rotation(m, self, 1.0, 0.0);
    EXPECT_EQ(m.body_yaw, 90.0f);
    ai::body_rotation(m, self, 1.0, 0.0);
    ai::body_rotation(m, self, 1.0, 0.0);
    EXPECT_EQ(m.body_yaw, 30.0f + 52.5f);
    for (int i = 0; i < 7; ++i) ai::body_rotation(m, self, 1.0, 0.0);
    EXPECT_EQ(m.body_yaw, 30.0f);
}

// "if (notCarryingMobPassengers())": the body of what a mob sits on follows its walk, and never the head of one that stands.
TEST(Mind, TheBodyOfWhatCarriesAMobStaysAsItWalked) {
    ai::Mind m;
    ai::Self self{};
    self.yaw = 90.0f, self.head_yaw = 30.0f, self.x = 1.0;
    ai::body_rotation(m, self, 0.0, 0.0, true);
    EXPECT_EQ(m.body_yaw, 90.0f);
    for (int i = 0; i < 40; ++i) ai::body_rotation(m, self, 1.0, 0.0, true);
    EXPECT_EQ(m.body_yaw, 90.0f);
    for (int i = 0; i < 40; ++i) ai::body_rotation(m, self, 1.0, 0.0);
    EXPECT_EQ(m.body_yaw, 30.0f) << "(and on its own again it does)";
}

// LookControl.clampHeadRotationToBody: "if (!mob.getNavigation().isDone())" - which of a mob that steers is what it steers has.
TEST(Mind, TheHeadIsHeldToTheBodyWhileWhatItSteersIsOnItsWay) {
    ai::Self self{};
    self.x = 0.5, self.z = 0.5, self.eye_height = 1.0f, self.head_yaw = 170.0f;
    ai::Mind m;
    m.body_yaw = 0.0f;
    ai::look_control(m, self, false, &m.nav);
    EXPECT_EQ(self.head_yaw, 160.0f) << "ten degrees back to the body, and no path to hold it to";
    ai::PathPool pool;
    ai::Mind mount;
    mount.nav.path = pool.make(1);
    mount.nav.path->nodes()[0] = {3, 0, 0, {}};
    ai::look_control(m, self, false, &mount.nav);
    EXPECT_EQ(self.head_yaw, static_cast<float>(self.max_head_y));
    ai::nav_stop(mount.nav, pool);
}

namespace {

// A RandomSource that says what it is told to, in order - and counts what was asked of it.
struct Draws {
    std::vector<u32> ints;
    usize at = 0, asked = 0;
    static u32 next_int(void* self, u32 bound) {
        Draws& d = *static_cast<Draws*>(self);
        ++d.asked;
        const u32 v = d.at < d.ints.size() ? d.ints[d.at++] : 0;
        return v % bound;
    }
    static float next_float(void*) { return 0.5f; }
    static double next_double(void*) { return 0.5; }
    ai::Random random() { return {this, next_int, next_float, next_double}; }
};

float grass_is_best(void* ctx, proto::BlockPos pos) {
    const Dimension& dim = *static_cast<const Dimension*>(ctx);
    return block_of(dim.block(pos.x, pos.y - 1, pos.z)) == block_of(blk::kGrassBlock) ? 10.0f : 0.0f;
}

}  // namespace

// DefaultRandomPos / LandRandomPos: every try draws x, y and z - ten tries, thirty draws - whatever becomes of
// the place; a place has to have a floor that is solid to the eye, and of two as good the first is taken.
TEST(Mind, APlaceToGoIsTheBestOfTenTries) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::Mind mind;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.malus = proto::gen::mobs::kMalus[0];
    Draws draws;
    // Reach 10 and 7: x and z are a draw of 21 less ten, y a draw of 15 less seven. First try: (3, 0, -2), on the
    // grass. Second: (1, 5, 1) - in the air, no floor. Third: (5, 0, 5): as good as the first, and later.
    draws.ints = {13, 7, 8, 11, 12, 11, 15, 7, 15};
    double out[3];
    const ai::PosAsk ask{dim, self, mind.nav, draws.random(), grass_is_best, &dim};
    // (The tries that are left draw noughts: (-10, -7, -10), under the ground - bedrock at -64 is no floor at -67.)
    ASSERT_TRUE(ai::default_random_pos(ask, 10, 7, out));
    EXPECT_EQ(draws.asked, 30u);
    EXPECT_EQ(out[0], 3.5);
    EXPECT_EQ(out[1], -60.0);
    EXPECT_EQ(out[2], -1.5);

    // A place inside solid blocks: DefaultRandomPos refuses it (a cell of dirt is BLOCKED, which costs -1:
    // GoalUtils.hasMalus), and LandRandomPos takes the first cell over the blocks.
    Draws under;
    under.ints = {13, 5, 8};  // (3, -2, -2): two below the feet, in the dirt
    const ai::PosAsk ask2{dim, self, mind.nav, under.random(), grass_is_best, &dim};
    ASSERT_TRUE(ai::land_random_pos(ask2, 10, 7, out));
    EXPECT_EQ(out[1], -60.0) << "moved up out of the ground";
    EXPECT_EQ(out[0], 3.5);

    // Water is no place on land, and costs a cow that looks for any place eight: neither takes it.
    dim.set_block(3, -61, -2, state_of("minecraft:water"));
    dim.set_block(3, -62, -2, state_of("minecraft:stone"));
    dim.update_light();
    dim.end_tick();
    Draws wet;
    wet.ints = {13, 6, 8};  // (3, -1, -2): the cell of water
    const ai::PosAsk ask3{dim, self, mind.nav, wet.random(), grass_is_best, &dim};
    const bool land = ai::land_random_pos(ask3, 10, 7, out);
    EXPECT_TRUE(!land || out[0] != 3.5 || out[2] != -1.5);
}

// DefaultRandomPos.getPosAway: a try draws an angle (a float), a distance (a double) and - if that lies in the
// square - a height; with the draws in the middle the place lies straight away from what is run from, half of
// sqrt(2) times the reach off (the square root of a half of it, times Mth.SQRT_OF_TWO).
TEST(Mind, APlaceAwayLiesAwayFromWhatItIsRunFrom) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -3; cx <= 3; ++cx)
        for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
    ai::Mind mind;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.malus = proto::gen::mobs::kMalus[0];
    Draws draws;
    draws.ints = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7};  // (of fifteen heights: its own, ten times)
    double out[3];
    const ai::PosAsk ask{dim, self, mind.nav, draws.random(), grass_is_best, &dim};
    const double cat[3] = {3.5, -60.0, 0.5};  // three blocks east of it
    ASSERT_TRUE(ai::default_random_pos_away(ask, 16, 7, cat, out));
    EXPECT_EQ(draws.asked, 10u) << "a height a try that lies in the square";
    // West of it, sixteen blocks: sqrt(0.5) * 16 * sqrt(2).
    EXPECT_EQ(out[0], -15.5);
    EXPECT_EQ(out[1], -60.0);
    EXPECT_EQ(out[2], 0.5);
}

// LandRandomPos.getPosAway: the draws of the other, but a place in the ground is the first cell over it and none is in
// water; and one that stands right in what it is to be away from goes a way that is drawn - "nextDouble() - 0.5", twice.
TEST(Mind, ALandPlaceAwayIsMovedUpOutOfTheGround) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -3; cx <= 3; ++cx)
        for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
    ai::Mind mind;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.malus = proto::gen::mobs::kMalus[0];
    const std::vector<u32> two_below(10, 5);  // (of fifteen heights, the sixth: -2 - in the dirt)
    double out[3];
    const double cat[3] = {3.5, -60.0, 0.5};  // three blocks east of it
    Draws draws;
    draws.ints = two_below;
    const ai::PosAsk ask{dim, self, mind.nav, draws.random(), grass_is_best, &dim};
    ASSERT_TRUE(ai::land_random_pos_away(ask, 16, 7, cat, out));
    EXPECT_EQ(draws.asked, 10u);
    EXPECT_EQ(out[0], -15.5);  // (as far as DefaultRandomPos goes with these draws: the case above)
    EXPECT_EQ(out[1], -60.0) << "on the grass, not in the dirt under it";
    EXPECT_EQ(out[2], 0.5);
    Draws same;
    same.ints = two_below;
    const ai::PosAsk ask2{dim, self, mind.nav, same.random(), grass_is_best, &dim};
    EXPECT_FALSE(ai::default_random_pos_away(ask2, 16, 7, cat, out)) << "DefaultRandomPos moves nothing up, and refuses dirt";

    // Right in it: the way is drawn before the ten tries, x and then z - 0.0 and 0.5 are straight west.
    struct Doubles {
        std::vector<double> said;
        u32 asked = 0;
        static u32 next_int(void*, u32) { return 7; }
        static float next_float(void*) { return 0.5f; }
        static double next_double(void* self) {
            Doubles& d = *static_cast<Doubles*>(self);
            const u32 at = d.asked++;
            return at < d.said.size() ? d.said[at] : 0.5;
        }
    };
    Doubles way{{0.0, 0.5}};
    const ai::PosAsk ask3{dim,           self, mind.nav, {&way, Doubles::next_int, Doubles::next_float, Doubles::next_double},
                          grass_is_best, &dim};
    const double here[3] = {0.5, -60.0, 0.5};
    ASSERT_TRUE(ai::land_random_pos_away(ask3, 16, 7, here, out));
    EXPECT_EQ(way.asked, 12u) << "two of the way, and a distance a try";
    EXPECT_EQ(out[0], -15.5);
    EXPECT_EQ(out[2], 0.5);

    // Water on the grass where all ten tries lead: there is no place.
    dim.set_block(-16, -60, 0, state_of("minecraft:water"));
    dim.update_light();
    dim.end_tick();
    Draws wet;
    wet.ints = two_below;
    const ai::PosAsk ask4{dim, self, mind.nav, wet.random(), grass_is_best, &dim};
    EXPECT_FALSE(ai::land_random_pos_away(ask4, 16, 7, cat, out));
}

// BlockTags.HOGLIN_REPELLENTS, as the generator read it: what a hoglin's sensor looks for (mob_hoglins.cpp).
TEST(Mind, AHoglinIsRepelledByFourBlocks) {
    const std::vector<u32> had = members_of(proto::gen::mobs::kHoglinRepellents);
    std::vector<u32> want;
    for (const world::BlockState s : {blk::kWarpedFungus, blk::kPottedWarpedFungus, blk::kNetherPortal, blk::kRespawnAnchor})
        want.push_back(block_of(s));
    std::sort(want.begin(), want.end());
    EXPECT_EQ(had, want);
}

// WallClimberNavigation: a spider whose path is done goes on for the place it was asked a path to - the corner of
// that block, which is what its move control is handed - until it is within its own width of the block's middle.
// GroundPathNavigation.trimPath: a navigation that avoids the sun ends its path where the sky begins. And a path
// a goal was handed in its canUse is not given back by who stops the navigation before the goal has started.
TEST(Mind, AWallClimberGoesOnAndAPathEndsWhereTheSunBegins) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.width = 1.4f, self.height = 0.9f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[0];
    self.who.somebody = true, self.who.bottom = self.y;
    ai::NavEnv env{dim, scratch, pool, 100};
    {
        ai::Mind mind;
        ai::nav_init(mind.nav, 16.0);
        mind.nav.kind = proto::gen::mobs::kNavWallClimber;
        ASSERT_TRUE(ai::nav_move_to_entity(mind, self, env, {6, -60, 0}, 0, 1.0));
        EXPECT_TRUE(mind.nav.has_path_to);
        const i32 ticks = mind.nav.tick;
        mind.nav.path->next = mind.nav.path->count;  // (it has walked it)
        mind.move_op = ai::kMoveWait;
        ai::nav_tick(mind, self, env);
        EXPECT_EQ(mind.nav.tick, ticks) << "a navigation with no path counts no tick";
        EXPECT_EQ(mind.move_op, ai::kMoveTo);
        EXPECT_EQ(mind.wanted[0], 6.0);
        EXPECT_EQ(mind.wanted[1], -60.0);
        EXPECT_EQ(mind.wanted[2], 0.0);
        // Within its width of the middle of the block: it has come.
        self.x = 5.6;
        mind.move_op = ai::kMoveWait;
        ai::nav_tick(mind, self, env);
        EXPECT_FALSE(mind.nav.has_path_to);
        EXPECT_EQ(mind.move_op, ai::kMoveWait);
        ai::nav_stop(mind.nav, pool);
        self.x = 0.5;
    }
    {
        // WallClimberNavigation.moveTo(entity, speed), which a skeleton that steers a spider asks: a reach of nought, where
        // another's is one...
        for (const bool climbs : {false, true}) {
            ai::Mind mind;
            ai::nav_init(mind.nav, 16.0);
            if (climbs) mind.nav.kind = proto::gen::mobs::kNavWallClimber;
            ASSERT_TRUE(ai::nav_move_to_entity(mind, self, env, {6, -60, 0}, 1.25));
            EXPECT_EQ(mind.nav.path->count, climbs ? 7u : 6u);
            EXPECT_EQ(mind.nav.speed_modifier, 1.25);
            // ...and where there is no way, as no chunk is there: another's leaves what it has as it was; a spider's goes for it
            // all the same, as fast as it was told, once it is done with what it has.
            EXPECT_EQ(ai::nav_move_to_entity(mind, self, env, {160, -60, 0}, 2.0), climbs);
            EXPECT_EQ(mind.nav.speed_modifier, climbs ? 2.0 : 1.25);
            ASSERT_TRUE(mind.nav.path);
            ai::nav_stop(mind.nav, pool);
            mind.move_op = ai::kMoveWait;
            ai::nav_tick(mind, self, env);
            EXPECT_EQ(mind.move_op, climbs ? ai::kMoveTo : ai::kMoveWait);
            if (climbs) {
                EXPECT_EQ(mind.wanted[0], 160.0);
                EXPECT_EQ(mind.speed_modifier, 2.0);
            }
        }
    }
    {
        // The sky is over everything east of x = 3: a path of seven nodes ends with the third.
        ai::Mind mind;
        ai::nav_init(mind.nav, 16.0);
        mind.nav.avoid_sun = true;
        env.sees_sky = [](void*, proto::BlockPos pos) { return pos.x >= 3; };
        ASSERT_TRUE(ai::nav_move_to(mind, self, env, 6.5, -60.0, 0.5, 0, 1.0));
        EXPECT_EQ(mind.nav.path->count, 3u);
        // ...unless the mob itself stands under it.
        ai::nav_stop(mind.nav, pool);
        env.sees_sky = [](void*, proto::BlockPos) { return true; };
        ASSERT_TRUE(ai::nav_move_to(mind, self, env, 6.5, -60.0, 0.5, 0, 1.0));
        EXPECT_EQ(mind.nav.path->count, 7u);
        // Asked again for where it goes, a goal is handed the path the navigation has; a goal that stops for it
        // stops the navigation - and the path is the first goal's still, to hand back with its start.
        env.sees_sky = nullptr;
        ai::Path* const had = mind.nav.path;
        ai::Path* path = ai::nav_create_path(mind, self, env, {6, -60, 0}, 0);
        EXPECT_EQ(path, had);
        ai::nav_lend(mind.nav, path);
        ai::nav_stop(mind.nav, pool);
        EXPECT_EQ(mind.nav.path, nullptr);
        ai::nav_take(mind.nav);
        ASSERT_TRUE(ai::nav_move_to(mind, self, env, path, 1.0));
        EXPECT_EQ(mind.nav.path, had);
        EXPECT_EQ(had->count, 7u);
        ai::nav_stop(mind.nav, pool);
    }
}

// Mob.onPathfindingStart / onPathfindingDone: a search may go by other maluses than the mob's own (Self::search_malus) -
// a sniffer's in water or on fire, to which water costs nothing. An island behind two blocks of water is reached so,
// and is not by one that minds the water.
TEST(Mind, ASearchGoesByTheMalusesItIsGiven) {
    namespace path = proto::gen::path;
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    for (i32 x = 4; x <= 8; ++x)
        for (i32 z = -2; z <= 2; ++z)
            if (x != 6 || z != 0) dim.set_block(x, -61, z, state_of("minecraft:water"));
    dim.update_light();
    dim.end_tick();
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    mind.nav.can_float = true;
    mind.nav.max_visited = 4096;  // (what lies beside water costs: it looks far about before it goes in)
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.width = 0.9f, self.height = 1.4f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.who.somebody = true, self.who.bottom = self.y;
    float minds[path::kTypeCount], wades[path::kTypeCount];
    std::copy_n(proto::gen::mobs::kMalus[0], path::kTypeCount, minds);
    std::copy_n(proto::gen::mobs::kMalus[0], path::kTypeCount, wades);
    minds[path::kWater] = -1.0f, wades[path::kWater] = 0.0f;
    self.malus = minds;
    ai::NavEnv env{dim, scratch, pool, 100};
    const auto reaches = [&] {
        ai::Path* found = ai::nav_create_path(mind, self, env, {6, -60, 0}, 0);
        const bool reached = found && found->reached;
        pool.drop(found);
        return reached;
    };
    EXPECT_FALSE(reaches());
    self.search_malus = wades;
    EXPECT_TRUE(reaches());
    self.search_malus = nullptr;
    EXPECT_FALSE(reaches());
}

// WalkNodeEvaluator.tryFindFirstGroundNodeBelow: "if (y - currentY > this.mob.getMaxFallDistance())" - what the game answers of
// that mob as the path is made (NavEnv::max_fall), whatever its Self was made with; and that where nobody answers. A mob
// four blocks over the grass on nine stones: a drop of five.
TEST(Mind, ASearchAsksHowFarItsMobMayFall) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    for (i32 x = -1; x <= 1; ++x)
        for (i32 z = -1; z <= 1; ++z) dim.set_block(x, -56, z, blk::kStone);
    dim.update_light();
    dim.end_tick();
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Mind mind;
    mind.slot = 7;
    ai::nav_init(mind.nav, 16.0);
    ai::Self self{};
    self.x = 0.5, self.y = -55.0, self.z = 0.5;
    self.width = 0.9f, self.height = 1.4f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[0];
    self.who.somebody = true, self.who.bottom = self.y;
    ai::NavEnv env{dim, scratch, pool, 100};
    const auto reaches = [&] {
        ai::Path* found = ai::nav_create_path(mind, self, env, {6, -60, 0}, 0);
        const bool reached = found && found->reached;
        pool.drop(found);
        return reached;
    };
    i32 falls = 5;
    env.ctx = &falls;
    env.max_fall = [](void* ctx, u32 slot) { return slot == 7 ? *static_cast<const i32*>(ctx) : 0; };
    EXPECT_TRUE(reaches());
    falls = 4;
    EXPECT_FALSE(reaches());
    env.max_fall = nullptr;
    EXPECT_FALSE(reaches());
    self.max_fall = 5;
    EXPECT_TRUE(reaches());
}

// GroundPathNavigation.createPath: a target in the air is the ground below it, one in solid blocks the first
// cell over them - and a mob that is asked again for where it is going is handed the path it has.
TEST(Mind, ANavigationKeepsThePathItHas) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    EXPECT_EQ(mind.nav.max_visited, 256);
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.width = 0.9f, self.height = 1.4f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[0];
    self.who.somebody = true, self.who.bottom = self.y;
    ai::NavEnv env{dim, scratch, pool, 100};

    // In the air it cannot ask.
    self.on_ground = false;
    EXPECT_EQ(ai::nav_create_path(mind, self, env, {6, -60, 0}, 1), nullptr);
    self.on_ground = true;
    // A target five blocks up in the air is the ground below it.
    ai::Path* path = ai::nav_create_path(mind, self, env, {6, -55, 0}, 1);
    ASSERT_NE(path, nullptr);
    EXPECT_EQ(path->target.y, -60);
    ASSERT_TRUE(ai::nav_move_to(mind, self, env, path, 1.25));
    EXPECT_EQ(mind.nav.path, path);
    // Asked again for the same place: the same path, and no search.
    EXPECT_EQ(ai::nav_create_path(mind, self, env, {6, -55, 0}, 1), path);
    // "targetPos = path.getTarget()" is said of every path that is found, and not of the one that is taken: a place that was only
    // tried is where it goes from then on, and asked for that place it hands back the way it is on. (So a goat that finds where
    // it will ram from while it is off for a stroll takes the stroll to its end first: PrepareRamNearestTarget,
    // MoveToTargetSink.)
    ai::Path* tried = ai::nav_create_path(mind, self, env, {0, -60, 5}, 1);
    ASSERT_NE(tried, nullptr);
    ASSERT_NE(tried, path);
    pool.drop(tried);
    EXPECT_EQ(ai::nav_create_path(mind, self, env, {0, -60, 5}, 1), path);
    EXPECT_NE(mind.nav.path->target.z, 5);
    mind.nav.target = path->target;  // (as it was, for what follows)
    // Along it: a tick hands the next node to the move control, and a new path of the same nodes does not start
    // the mob over (Path.sameAs).
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.move_op, ai::kMoveTo);
    path->next = 2;
    mind.nav.has_target = false;  // (so that it searches again)
    ai::Path* again = ai::nav_create_path(mind, self, env, {6, -55, 0}, 1);
    ASSERT_NE(again, nullptr);
    EXPECT_NE(again, path);
    ASSERT_TRUE(ai::nav_move_to(mind, self, env, again, 1.25));
    EXPECT_EQ(mind.nav.path, path);
    EXPECT_EQ(path->next, 2u);
    // A hundred ticks in which it does not move: the path is given up (doStuckDetection).
    mind.steer.speed = 0.25f;
    for (int i = 0; i < 102 && mind.nav.path; ++i) {
        ++env.game_time;
        ai::nav_tick(mind, self, env);
    }
    EXPECT_EQ(mind.nav.path, nullptr);
    EXPECT_TRUE(mind.nav.done());
}

// PathNavigation.moveTo: "if (pathChanged) resetStuckCheck()" - one that is told with every tick to go where it goes already has a
// hundred ticks for it all the same; and advancePath: every node that is passed gives it as many again.
TEST(Mind, WhoIsToldAgainWhereToGoIsStuckAllTheSame) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.width = 0.6f, self.height = 1.95f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[0];
    self.who.somebody = true, self.who.bottom = self.y;
    ai::NavEnv env{dim, scratch, pool, 100};
    // (Slow enough that no node of its way is overdue before that: three times "distance / speed * 20" ticks.)
    mind.steer.speed = 0.1f;
    const auto told = [&] {
        return ai::nav_move_to(mind, self, env, ai::nav_create_path(mind, self, env, {8, -60, 0}, 0), 1.0);
    };
    const auto lasts = [&](u32 most) {  // the ticks until its path is given up, told anew with each
        for (u32 tick = 1; tick <= most; ++tick) {
            ++env.game_time;
            ai::nav_tick(mind, self, env);
            if (!mind.nav.path) return tick;
            EXPECT_TRUE(told());
        }
        return most + 1;
    };
    ASSERT_TRUE(told());
    ASSERT_GT(mind.nav.path->count, 6u);
    EXPECT_EQ(lasts(300), 102u);  // (the tick in which it passes the node it stands on, and a hundred and one without one)
    // ...and of one that has come a block further after sixty of them, which passes a node, a hundred from there.
    mind.nav.has_target = false;
    ASSERT_TRUE(told());
    EXPECT_EQ(lasts(60), 61u);
    self.x = 1.5;
    EXPECT_EQ(lasts(300), 102u);  // (the tick in which it passes it, and those)
}

// ...wherever in the air it is: over the world as under it there is nothing to walk through on the way to what is there. (A
// player is where its client says, twenty million blocks up if it says so, and whoever is after it asks again whenever it has
// moved. The heights here are as far as a number goes: a cell at a time that is minutes.)
TEST(Mind, ATargetBeyondTheWorldIsLookedForInIt) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    dim.set_block(3, 300, 0, blk::kStone);                          // something high up...
    for (i32 y = -64; y <= -61; ++y) dim.set_block(3, y, 0, kAir);  // ...with nothing under it,
    for (i32 y = -64; y <= -61; ++y) dim.set_block(0, y, 5, kAir);  // and a column of nothing at all
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.width = 0.9f, self.height = 1.4f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[0];
    self.who.somebody = true, self.who.bottom = self.y;
    ai::NavEnv env{dim, scratch, pool, 100};
    const auto looked_for = [&](i32 x, i32 y, i32 z) {
        ai::Path* path = ai::nav_create_path(mind, self, env, {x, y, z}, 1);
        const i32 at = path ? path->target.y : INT32_MIN;
        pool.drop(path);
        return at;
    };
    constexpr i32 kFar = 2'000'000'000;
    for (u32 round = 0; round < 100; ++round) {
        // From above, the ground; from below, the first block over it - and out of that, the ground's top again.
        ASSERT_EQ(looked_for(6, kFar, 0), -60);
        ASSERT_EQ(looked_for(6, -kFar, 0), -60);
        // Where the ground is a stone at 300, its top from above; from below that stone too.
        ASSERT_EQ(looked_for(3, kFar, 0), 301);
        ASSERT_EQ(looked_for(3, -kFar, 0), 301);
        // Where there is nothing: the cell over where it stands, or over the world.
        ASSERT_EQ(looked_for(0, kFar, 5), kFar + 1);
        ASSERT_EQ(looked_for(0, -kFar, 5), 320);
    }
    // As near as makes no difference to how it is looked for: the answers are those of the long way.
    EXPECT_EQ(looked_for(6, 319, 0), -60);
    EXPECT_EQ(looked_for(6, 320, 0), -60);
    EXPECT_EQ(looked_for(6, -65, 0), -60);
    EXPECT_EQ(looked_for(3, 299, 0), 301);  // (none below it: up, and out of the stone)
    EXPECT_EQ(looked_for(0, 319, 5), 320);
    EXPECT_EQ(looked_for(0, 320, 5), 321);
    EXPECT_EQ(looked_for(0, 100, 5), 320);
}

// WalkNodeEvaluator.getPathTypeWithinMobBB: a shut door that a hand opens is a way (WALKABLE_DOOR) to a mob whose
// navigation opens doors (Zombie.setCanBreakDoors: "navigation.setCanOpenDoors(canBreakDoors)") and to no other - and
// one of iron to nobody.
TEST(Mind, AShutDoorIsAWayToWhoOpensDoors) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    // Four walls about (6, 0), three blocks high, and a door in the one towards the mob.
    for (i32 x = 5; x <= 7; ++x)
        for (i32 z = -1; z <= 1; ++z)
            for (i32 y = -60; y <= -58; ++y)
                if (x != 6 || z != 0) dim.set_block(x, y, z, blk::kStone);
    const auto hang = [&](BlockState lower) {
        dim.set_block(5, -60, 0, lower);
        dim.set_block(5, -59, 0, static_cast<BlockState>(lower - 8));  // (half: the upper one's eight come first)
    };
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.width = 0.6f, self.height = 1.95f, self.max_up_step = 0.6f, self.follow_range = 35.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[0];
    self.who.somebody = true, self.who.bottom = self.y;
    ai::NavEnv env{dim, scratch, pool, 100};
    // The type of the path's node in the doorway; -1: no path gets to the middle of the four walls.
    const auto doorway = [&](bool opens) {
        ai::Mind mind;
        ai::nav_init(mind.nav, 35.0);
        mind.nav.can_open_doors = opens;
        ai::Path* path = ai::nav_create_path(mind, self, env, {6, -60, 0}, 0);
        i32 type = -1;
        for (u32 i = 0; path && path->reached && i < path->count; ++i)
            if (path->nodes()[i].x == 5) type = path->nodes()[i].type;
        pool.drop(path);
        return type;
    };
    hang(blk::kOakDoor);
    EXPECT_EQ(doorway(false), -1);
    EXPECT_EQ(doorway(true), proto::gen::path::kWalkableDoor);
    hang(blk::kIronDoor);
    EXPECT_EQ(doorway(false), -1);
    EXPECT_EQ(doorway(true), -1);
}

// Zombie.breakDoorGoal: "new BreakDoorGoal(this, DOOR_BREAKING_PREDICATE)" - on hard alone, and in 240 ticks
// (BreakDoorGoal.getDoorBreakTime: "Math.max(240, doorBreakTime)", which is -1) - is the last goal of all that are one,
// and is not there until it is said to be (Mob::late).
TEST(Mind, AZombieHasAGoalToBreakDoorsThatComesAndGoes) {
    namespace mobs = proto::gen::mobs;
    namespace type = proto::gen::entity_type;
    for (const u32 zombie : {u32{type::kZombie}, u32{type::kHusk}, u32{type::kZombifiedPiglin}}) {
        ASSERT_NE(mobs::kMobOf[zombie], mobs::kNoMob);
        const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[zombie]];
        const mobs::GoalRow& row = mobs::kRows[mob.goals + mob.goal_count - 1];
        EXPECT_EQ(mob.late, 1);
        EXPECT_EQ(row.kind, mobs::kGoalBreakDoor);
        EXPECT_EQ(row.priority, 1);
        EXPECT_EQ(row.flags, 0);
        EXPECT_EQ(row.n, 1u << 3);  // (Difficulty.HARD's id)
        EXPECT_EQ(row.f[0], 240.0f);
    }
}

// A vindicator's rows that are like no other's (Vindicator.registerGoals): a hit of its own - Raider.class - it lets be; one
// that is called Johnny looks for whatever lives, with every look and with no draw (NearestAttackableTargetGoal's interval of
// nought); it looks at a player with every look, and at any mob (Mob.class) now and then. And what a raider and one of a patrol
// have (Raider, PatrollingMonster and AbstractIllager.registerGoals, and the constructor of each goal).
TEST(Mind, AVindicatorLooksForWhateverLivesAndLetsRaidersBe) {
    namespace mobs = proto::gen::mobs;
    namespace type = proto::gen::entity_type;
    ASSERT_NE(mobs::kMobOf[type::kVindicator], mobs::kNoMob);
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type::kVindicator]];
    ASSERT_EQ(mob.goal_count, 14);
    ASSERT_EQ(mob.target_count, 5);
    const std::span<const mobs::GoalRow> goals{mobs::kRows + mob.goals, mob.goal_count};
    const std::span<const mobs::GoalRow> targets{mobs::kRows + mob.targets, mob.target_count};
    EXPECT_EQ(targets[0].kind, mobs::kGoalHurtByTarget);
    EXPECT_EQ(targets[0].opts & (mobs::kOptIgnoreRaiders | mobs::kOptAlert), mobs::kOptIgnoreRaiders | mobs::kOptAlert);
    EXPECT_EQ(targets[4].kind, mobs::kGoalVindicatorJohnnyAttack);
    EXPECT_EQ(targets[4].priority, 4);
    EXPECT_EQ(targets[4].n, 0);
    EXPECT_EQ(targets[4].opts & (mobs::kOptLiving | mobs::kOptPlayers), mobs::kOptLiving);
    EXPECT_EQ(goals[12].kind, mobs::kGoalLookAtPlayer);
    EXPECT_EQ(goals[12].f[0], 3.0f);
    EXPECT_EQ(goals[12].f[1], 1.0f);
    EXPECT_EQ(goals[12].opts & mobs::kOptMobs, 0);
    EXPECT_EQ(goals[13].f[0], 8.0f);
    EXPECT_EQ(goals[13].f[1], 0.02f);
    EXPECT_EQ(goals[13].opts & mobs::kOptMobs, mobs::kOptMobs);
    struct Of {
        u8 kind, priority, flags, bits;
    };
    constexpr u8 kMove = mobs::kFlagMove, kLook = mobs::kFlagLook, kEvery = mobs::kRowEveryTick;
    static constexpr Of kRaid[] = {
        {mobs::kGoalLongDistancePatrol, 4, kMove, 0}, {mobs::kGoalObtainRaidLeaderBanner, 1, kMove, 0},
        {mobs::kGoalPathfindToRaid, 3, kMove, 0},     {mobs::kGoalRaiderMoveThroughVillage, 4, kMove, 0},
        {mobs::kGoalRaiderCelebration, 5, kMove, 0},  {mobs::kGoalVindicatorBreakDoor, 2, kMove, kEvery},
        {mobs::kGoalRaiderOpenDoor, 3, 0, kEvery},    {mobs::kGoalHoldGroundAttack, 4, kMove | kLook, kEvery}};
    for (const Of& of : kRaid) {
        u32 found = 0;
        for (const mobs::GoalRow& row : goals) {
            if (row.kind != of.kind) continue;
            ++found;
            EXPECT_EQ(row.priority, of.priority) << row.name;
            EXPECT_EQ(row.flags, of.flags) << row.name;
            EXPECT_EQ(row.bits, of.bits) << row.name;
        }
        EXPECT_EQ(found, 1u) << u32{of.kind};
    }
    EXPECT_EQ(goals[0].kind, mobs::kGoalLongDistancePatrol);  // (PatrollingMonster's first: "super.registerGoals()")
    EXPECT_EQ(goals[0].speed, 0.7);
    EXPECT_EQ(goals[0].speed2, 0.595);
    EXPECT_EQ(goals[3].speed, static_cast<double>(1.05f));  // RaiderMoveThroughVillageGoal(this, 1.05f, 1)
    EXPECT_EQ(goals[3].n, 1);
    EXPECT_EQ(goals[7].n, 1u << 2 | 1u << 3);  // a door is broken on normal and hard, in 240 ticks
    EXPECT_EQ(goals[7].f[0], 240.0f);
}
