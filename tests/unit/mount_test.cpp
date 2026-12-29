// SPDX-License-Identifier: GPL-3.0-or-later
// What is ridden and is no horse, with no game: how long a pig runs for the carrot on its rider's stick, a camel's dash and what
// it waits for the next, lava as a strider has it - a floor -, and water that bears a camel with somebody on it.
//
// The cases are worked by hand from the jar's code (26.3). What a vanilla server's own do, tick by tick, is compared by
// tools/vanilla/mount_probe.py, and the scenarios of tests/integration/run.py ride them.
#include <gtest/gtest.h>

#include "ai/navigation.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "server/mobs/mounts.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ITEMS_HPP

#include "members.hpp"
#include "states.hpp"

using namespace world;
using server::Dash;
using server::Steering;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

// ---------------------------------------------------------------------------- what is counted

// tickBoost: "if (boosting && boostTime++ > boostTimeTotal()) { boosting = false; .. }" - nought to total + 1 are asked, and
// total + 1 is the first that is more.
TEST(Mounts, ABoostRunsForItsTimeAndTwoTicksMore) {
    for (const i32 total : {0, 1, 140, 700}) {
        Steering s{true, 0};
        i32 ticks = 0;
        while (!s.tick(total)) ASSERT_LT(++ticks, 2000);
        EXPECT_EQ(ticks, total + 1) << total;  // (that many it still ran behind; in the next it stopped)
        EXPECT_FALSE(s.boosting);
        EXPECT_EQ(s.boost_ticks, total + 2);  // ...and what it had run is kept, and counts no more
        EXPECT_FALSE(s.tick(total));
        EXPECT_EQ(s.boost_ticks, total + 2);
    }
    // A tag says any number: Java's int goes round.
    Steering s{true, 0x7FFFFFFF};
    EXPECT_FALSE(s.tick(0x7FFFFFFF));
    EXPECT_EQ(s.boost_ticks, -0x7FFFFFFF - 1);
}

// Camel: setDashing(true) has the cooldown begin at 55; from below 50 on a dash ends where it stands on something - and that sets
// nothing anew while it counts.
TEST(Mounts, ADashLastsFiveTicksAndIsWaitedForFiftyFive) {
    Dash d;
    d.changed();
    EXPECT_EQ(d.cooldown, 55);
    i32 tick = 0;
    while (!d.may_end()) {  // (Camel.tick asks this first, and counts then)
        EXPECT_FALSE(d.tick());
        ++tick;
    }
    EXPECT_EQ(tick, 6);  // 55 .. 50 are too soon
    EXPECT_EQ(d.cooldown, 49);
    d.changed();  // it ends here
    EXPECT_EQ(d.cooldown, 49);
    while (!d.tick()) ASSERT_LT(++tick, 100);
    EXPECT_EQ(tick, 54);  // the fifty-fifth: it is ready, and heard
    EXPECT_EQ(d.cooldown, 0);
    EXPECT_FALSE(d.tick());
    // One that comes down after that - it was in the air for as long - waits as long again: "dashCooldown == 0 ? 55 :
    // dashCooldown".
    d.changed();
    EXPECT_EQ(d.cooldown, 55);
}

// ---------------------------------------------------------------------------- lava

namespace {

// A pool of lava, two deep and thirteen wide, in the ground of a flat world: its top cells at y -61, the grass about it as high.
struct Pool {
    static constexpr i32 kTop = -61;
    static constexpr double kFloor = kTop + 0.5;
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    explicit Pool(std::string_view fluid = "minecraft:lava") {
        for (i32 cx = -2; cx <= 2; ++cx)
            for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
        const BlockState s = state_of(fluid);
        for (i32 x = -6; x <= 6; ++x)
            for (i32 y = kTop - 1; y <= kTop; ++y)
                for (i32 z = -6; z <= 6; ++z) dim.set_block(x, y, z, s);
        dim.update_light();
        dim.end_tick();
    }
    // A tick of what lives and thinks, as Game::tick_living has it: and a strider's tail behind it. True: it rises.
    bool tick(const phys::Kind& k, phys::Motion& m, phys::Body& b, float forward = 0.0f) {
        phys::Steer steer;
        steer.zza = steer.speed = forward;
        EXPECT_EQ(phys::living_begin(world, k, m, b), phys::Fate::kStays);
        phys::living_move(world, k, m, b, steer, -90.0f);  // (forward is east)
        return k.lava_walker && phys::float_on_lava(world, k, m, b);
    }
};

Who strider_at(double bottom) {
    Who who;
    who.somebody = who.lava = true, who.bottom = bottom;
    return who;
}

}  // namespace

// LiquidBlock.getCollisionShape: half a block of a source, to who stands on lava and is above that, where no lava is over it.
TEST(Mounts, LavaIsHalfABlockToAStriderAboveIt) {
    Pool pool;
    const Aabb low{{0.1, Pool::kTop + 0.1, 0.1}, {0.9, Pool::kTop + 0.4, 0.9}};
    const auto free = [&](const Aabb& box, const Who& who) { return no_collision(pool.dim, box, kAskSections, who); };
    EXPECT_FALSE(free(low, strider_at(Pool::kFloor)));
    EXPECT_FALSE(free(low, strider_at(Pool::kFloor + 3.0)));
    EXPECT_TRUE(free(low, strider_at(Pool::kFloor - 0.001)));                                             // it is not above it
    EXPECT_TRUE(free({{0.1, Pool::kTop + 0.51, 0.1}, {0.9, Pool::kTop + 0.9, 0.9}}, strider_at(-50.0)));  // half a block it is
    Who other = strider_at(-50.0);
    other.lava = false;
    EXPECT_TRUE(free(low, other));  // a pig sinks
    EXPECT_TRUE(free(low, {}));
    // Lava with lava over it is no floor; a flowing one is none either.
    EXPECT_TRUE(free({{0.1, Pool::kTop - 0.9, 0.1}, {0.9, Pool::kTop - 0.6, 0.9}}, strider_at(-50.0)));
    pool.dim.set_block(0, Pool::kTop, 0, state_of("minecraft:lava[level=1]"));
    EXPECT_TRUE(free(low, strider_at(-50.0)));
    // ...and of a source under a flowing one: isSame asks what fluid it is, not how much.
    EXPECT_TRUE(free({{0.1, Pool::kTop - 0.9, 0.1}, {0.9, Pool::kTop - 0.6, 0.9}}, strider_at(-50.0)));
}

// It comes down on lava as on a floor, from however high, and stands. (What the fall does to it is another matter: of the tick it
// comes down in, Strider.checkFallDamage asks whether it was in lava as that began.)
TEST(Mounts, AStriderFallsOntoLavaAndStands) {
    Pool pool;
    const phys::Kind strider = phys::living_kind(entity_type::kStrider);
    ASSERT_TRUE(strider.lava_walker);
    phys::Motion m{{0.5, -45.0, 0.5}, {0, 0, 0}};
    phys::Body b;
    for (u32 i = 0; i < 100; ++i) pool.tick(strider, m, b);
    EXPECT_EQ(m.pos[1], Pool::kFloor);
    EXPECT_TRUE(b.on_ground);
    EXPECT_EQ(b.fall_distance, 0.0);
    EXPECT_GT(b.lava_height, 0.0);
    // It goes on it as on the ground (shouldTravelInFluid: no) - where a zombie, let go in the same place, sinks and wades.
    const double from = m.pos[0];
    for (u32 i = 0; i < 20; ++i) EXPECT_FALSE(pool.tick(strider, m, b, 0.2f));
    EXPECT_EQ(m.pos[1], Pool::kFloor);
    const phys::Kind zombie = phys::living_kind(entity_type::kZombie);
    ASSERT_FALSE(zombie.lava_walker);
    phys::Motion zm{{0.5, Pool::kFloor, 0.5}, {0, 0, 0}};
    phys::Body zb;
    for (u32 i = 0; i < 20; ++i) pool.tick(zombie, zm, zb, 0.2f);
    EXPECT_LT(zm.pos[1], Pool::kFloor - 0.2);
    EXPECT_GT(m.pos[0] - from, 2.0 * (zm.pos[0] - 0.5));
}

// floatStrider, too deep in it: "setDeltaMovement(getDeltaMovement().scale(0.5).add(0.0, 0.05, 0.0))" - up, slowly, until lava is
// a floor to it again.
TEST(Mounts, AStriderInLavaRisesToItsTop) {
    Pool pool;
    const phys::Kind strider = phys::living_kind(entity_type::kStrider);
    phys::Motion m{{0.5, Pool::kTop - 0.8, 0.5}, {0, 0, 0}};
    phys::Body b;
    u32 rose = 0;
    double before = m.pos[1];
    for (u32 i = 0; i < 200; ++i) {
        const bool rises = pool.tick(strider, m, b);
        rose += rises;
        if (i > 0 && rises) {
            EXPECT_GT(m.pos[1], before);
        }
        before = m.pos[1];
    }
    EXPECT_GT(rose, 20u);
    EXPECT_NEAR(m.pos[1], Pool::kFloor, 1e-5);
    EXPECT_TRUE(b.on_ground);
}

// Strider.StriderPathNavigation: lava is a place to stop at; and a search begins at the top of the lava it is in
// (WalkNodeEvaluator.getStart: canStandOnFluid) - anybody else's over the first thing below that is in the way.
TEST(Mounts, AStridersWaysLeadOverLava) {
    Pool pool;
    const auto of = [](u8 kind) {
        ai::Nav nav;
        nav.kind = kind;
        return nav;
    };
    const proto::BlockPos lava{0, Pool::kTop, 0}, over{0, Pool::kTop + 1, 0}, grass{10, Pool::kTop + 1, 10};
    EXPECT_TRUE(ai::nav_stable_destination(of(mobs::kNavStrider), pool.dim, lava));
    EXPECT_FALSE(ai::nav_stable_destination(of(mobs::kNavGround), pool.dim, lava));
    EXPECT_FALSE(ai::nav_stable_destination(of(mobs::kNavStrider), pool.dim, over));
    EXPECT_TRUE(ai::nav_stable_destination(of(mobs::kNavStrider), pool.dim, grass));
    ai::Self self{};
    self.x = self.z = 0.5, self.y = Pool::kFloor;
    self.width = 0.9f, self.height = 1.7f, self.max_up_step = 0.6f, self.max_fall = 3;
    self.malus = mobs::kMalus[mobs::kMalusRow[entity_type::kStrider]];
    self.who = strider_at(self.y);
    ai::PathScratch scratch;
    const auto start = [&](u8 kind) {
        const ai::Walker who = ai::walker_of(self, of(kind));
        scratch.begin();
        ai::detail::Search q{ai::Cells(pool.dim), who, scratch, 1, 1};
        return scratch.nodes[ai::detail::walk_start(q)].y;
    };
    EXPECT_EQ(start(mobs::kNavStrider), Pool::kTop);
    EXPECT_EQ(start(mobs::kNavGround), Pool::kTop + 1);
}

// ---------------------------------------------------------------------------- water that bears it

// LivingEntity.floatInLiquidWhileRidden, behind the rest of its travel in water: so much more upwards a tick.
TEST(Mounts, WaterBearsACamelWithSomebodyOnIt) {
    Pool pool("minecraft:water");
    phys::Kind alone = phys::living_kind(entity_type::kCamel), ridden = alone;
    ASSERT_FALSE(alone.floats_ridden);
    ridden.floats_ridden = true;
    phys::Motion a{{0.5, Pool::kTop - 0.9, 0.5}, {0, 0, 0}}, r = a;
    phys::Body ab, rb;
    pool.tick(alone, a, ab), pool.tick(ridden, r, rb);
    ASSERT_GT(rb.water_height, 0.4);  // (isInFluidDeeperThan(getFluidJumpThreshold(), ...))
    EXPECT_EQ(r.pos[1], a.pos[1]);
    EXPECT_EQ(r.vel[1], a.vel[1] + 0.03999999910593033);
    for (u32 i = 0; i < 40; ++i) pool.tick(alone, a, ab), pool.tick(ridden, r, rb);
    EXPECT_GT(r.pos[1], a.pos[1] + 0.5);
}

// ---------------------------------------------------------------------------- its rows

// Strider.registerGoals, as the generator read it: what is not every mob's.
TEST(Mounts, AStriderHasItsRows) {
    const mobs::Mob& m = mobs::kMobs[mobs::kMobOf[entity_type::kStrider]];
    ASSERT_EQ(m.goal_count, 9u);
    EXPECT_EQ(m.nav, mobs::kNavStrider);
    EXPECT_EQ(m.walk_value, mobs::kWalkValueStrider);
    EXPECT_TRUE(m.water_sensitive);
    EXPECT_FALSE(m.classes & mobs::kClassMonster);  // (it lives with the monsters and is an Animal)
    EXPECT_EQ(m.offspring, entity_type::kStrider);
    EXPECT_EQ(members_of(m.food), std::vector<u32>{proto::gen::item::kWarpedFungus});
    const mobs::GoalRow* rows = &mobs::kRows[m.goals];
    EXPECT_EQ(rows[2].kind, mobs::kGoalTempt);
    EXPECT_EQ(members_of(rows[2].items).size(), 2u);  // the fungus, and one on a stick
    EXPECT_EQ(rows[3].kind, mobs::kGoalStriderGoToLava);
    EXPECT_EQ(rows[5].kind, mobs::kGoalRandomStroll);
    EXPECT_EQ(rows[5].n, 60);
    EXPECT_EQ(rows[8].kind, mobs::kGoalLookAtPlayer);
    ASSERT_EQ(rows[8].type_count, 1u);
    EXPECT_EQ(mobs::kTypes[rows[8].types], entity_type::kStrider);
    EXPECT_EQ(rows[6].type_count, 0u);  // (a player)
    // PathType.LAVA: a strider's nothing, and water the dearest there is - where it is anybody else's the other way round.
    const float* malus = mobs::kMalus[mobs::kMalusRow[entity_type::kStrider]];
    EXPECT_EQ(malus[proto::gen::path::kLava], 0.0f);
    EXPECT_EQ(malus[proto::gen::path::kWater], -1.0f);
}
