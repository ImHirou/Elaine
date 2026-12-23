// SPDX-License-Identifier: GPL-3.0-or-later
// Leads: how one pulls (phys/leash.hpp), who can be on one (the generated table), what keeps somebody within its home, and the
// packet that says who holds whom. The numbers of the pulls are those of a second program, written from the jar's code by itself
// (Python: its doubles, floats rounded by hand); what a vanilla server does with a cow is tools/vanilla/mob_probe.py's, part
// `leash`.
#include <gtest/gtest.h>

#include <random>

#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "entity/leads.hpp"
#include "entity/store.hpp"
#include "phys/leash.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "states.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_LEASHES_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace leashes = proto::gen::leashes;
namespace entity_type = proto::gen::entity_type;

struct Pull {
    phys::LeashEnd led;
    double known[3];
    phys::LeashEnd holder;
    double slack;
    bool quad;
    double momentum;       // before it
    double add[3], after;  // what it adds, and the momentum behind it
};

phys::LeashEnd cow(double x, double y, double z, double vx, double vy, double vz, float yaw) {
    return {{x, y, z}, {vx, vy, vz}, 0.9f, 1.4f, yaw};
}
phys::LeashEnd player(double x, double y, double z, double vx, double vy, double vz, float yaw) {
    return {{x, y, z}, {vx, vy, vz}, 0.6f, 1.8f, yaw};
}

}  // namespace

// Leashable.checkElasticInteractions: one lead, from the front of who is on it to the middle of who holds it - pulled in full
// where it goes the other way, by three tenths where it goes that way (and turned by all of it), of a mob without a mind whose
// velocity counts as none; and four of them, each a quarter.
TEST(Leash, PullsAsVanillaDoes) {
    const Pull pulls[] = {
        {cow(0.5, -60.0, 0.5, 0, -0.0784000015258789, 0, 37.0f),
         {0, -0.0784000015258789, 0},
         player(8.75, -60.0, 3.25, 0, 0, 0, -120.0f),
         6.0,
         false,
         0.0,
         {0x1.191f346d32398p+1, 0x1.6072819ce9c26p-6, 0x1.3b7d75ef12ad7p-1},
         0x1.7e75886b813c5p+3},
        {cow(0.5, -60.0, 0.5, 0.11, -0.0784000015258789, 0.02, 200.5f),
         {0.11, -0.0784000015258789, 0.02},
         player(9.0, -58.0, -3.0, 0.2, 0.1, -0.05, 10.0f),
         6.0,
         false,
         1.5,
         {0x1.66be73eeb6438p-1, 0x1.0aea9d2aa24fap-4, -0x1.0ce84c945abb8p-2},
         -0x1.1eadf14fc37dep+3},
        {cow(0.5, -60.0, 0.5, 0, 0, 0, 0.0f),
         {0.3, 0.0, 0.1},
         player(-7.5, -60.0, -1.0, -0.2, 0, 0, 0.0f),
         6.0,
         false,
         -3.25,
         {-0x1.271a832ef4fe6p-1, 0x1.ab1c13cf20214p-9, -0x1.1acc47fdd739bp-3},
         -0x1.a0d3105f71eadp+3},
        {{{10.5, 64.0, 10.5}, {0, -0.1, 0}, 1.9f, 1.75f, 63.0f},
         {0, -0.1, 0},
         {{14.5, 75.0, 3.0}, {0.05, 0.02, -0.3}, 4.0f, 4.0f, -31.0f},
         10.0,
         true,
         0.0,
         {0x1.1e69666e8b687p+0, 0x1.a40fbf8366967p-1, -0x1.0f85f02dfdb3fp+1},
         0x1.0a3308af869a8p+4},
    };
    for (const Pull& p : pulls) {
        double add[3] = {0, 0, 0}, momentum = p.momentum;
        ASSERT_TRUE(phys::leash_pull(p.led, p.known, p.holder, p.slack, p.quad, add, momentum));
        for (u32 a = 0; a < 3; ++a) EXPECT_EQ(add[a], p.add[a]) << "axis " << a;
        EXPECT_EQ(momentum, p.after);
    }
}

// A lead that is not stretched adds nothing, and leaves the turning as it is.
TEST(Leash, SlackIsNoPull) {
    double add[3] = {7, 7, 7}, momentum = 2.0;
    const double still[3] = {0, 0, 0};
    EXPECT_FALSE(
        phys::leash_pull(cow(0.5, -60, 0.5, 0, 0, 0, 0), still, player(5.5, -60, 0.5, 0, 0, 0, 0), 6.0, false, add, momentum));
    EXPECT_EQ(momentum, 2.0);
    EXPECT_EQ(add[0], 7.0);
}

// PathfinderMob.closeRangeLeashBehaviour: two blocks short of who leads it - and nowhere, within two blocks.
TEST(Leash, FollowsToTwoBlocksShortOfItsHolder) {
    double to[3];
    const double at[3] = {1.0, 64.0, 1.0}, holder[3] = {6.0, 64.0, 1.0}, near[3] = {2.0, 64.0, 1.0};
    phys::close_range(at, holder, to);
    EXPECT_EQ(to[0], 4.0);
    EXPECT_EQ(to[1], 64.0);
    EXPECT_EQ(to[2], 1.0);
    phys::close_range(at, near, to);
    EXPECT_EQ(to[0], 1.0);
    phys::close_range(at, at, to);  // (Vec3.normalize of nothing: nothing)
    EXPECT_EQ(to[0], 1.0);
    EXPECT_EQ(to[2], 1.0);
}

// canBeLeashed, by class: no enemy but the hoglins, no villager, fish, bat, turtle or panda.
TEST(Leash, WhoCanBeLed) {
    const auto can = [](u32 type) { return leashes::kRows[type].can; };
    for (const u32 type :
         {entity_type::kCow, entity_type::kIronGolem, entity_type::kSnowGolem, entity_type::kHoglin, entity_type::kZoglin,
          entity_type::kSquid, entity_type::kDolphin, entity_type::kAxolotl, entity_type::kCat, entity_type::kFrog,
          entity_type::kSniffer, entity_type::kCamel, entity_type::kAllay, entity_type::kStrider, entity_type::kSkeletonHorse,
          entity_type::kOakBoat, entity_type::kBambooChestRaft})
        EXPECT_EQ(can(type), leashes::kCanAlways) << "type " << type;
    for (const u32 type :
         {entity_type::kZombie, entity_type::kCreeper, entity_type::kPiglin, entity_type::kVillager,
          entity_type::kWanderingTrader, entity_type::kCod, entity_type::kBat, entity_type::kTurtle, entity_type::kPanda,
          entity_type::kGhast, entity_type::kArmorStand, entity_type::kPlayer, entity_type::kLeashKnot, entity_type::kMinecart})
        EXPECT_EQ(can(type), leashes::kCanNever) << "type " << type;
    EXPECT_EQ(can(entity_type::kWolf), leashes::kCanUnlessAngry);
    EXPECT_EQ(can(entity_type::kZombieHorse), leashes::kCanUnlessMobRides);
    EXPECT_EQ(can(entity_type::kSulfurCube), leashes::kCanWithBody);

    EXPECT_EQ(leashes::kRows[entity_type::kCow].elastic, 6.0);
    EXPECT_EQ(leashes::kRows[entity_type::kCow].snap, 12.0);
    EXPECT_EQ(leashes::kRows[entity_type::kHappyGhast].elastic, 10.0);
    EXPECT_EQ(leashes::kRows[entity_type::kHappyGhast].snap, 16.0);
    EXPECT_EQ(leashes::kRows[entity_type::kTraderLlama].follow, 2.0);
    EXPECT_FALSE(leashes::kRows[entity_type::kAllay].flags & leashes::kStaysClose);
    EXPECT_TRUE(leashes::kRows[entity_type::kCamel].flags & leashes::kQuad);
    EXPECT_FALSE(leashes::kRows[entity_type::kLlama].flags & leashes::kQuad);
    EXPECT_EQ(leashes::kRows[entity_type::kOakBoat].flags, leashes::kLeashable | leashes::kQuad) << "no mob: it does not follow";
    EXPECT_TRUE(leashes::kRows[entity_type::kHappyGhast].flags & leashes::kQuadHolder);
}

// ClientboundSetEntityLinkPacket: two ints, not VarInts - and the second is 0 where nobody holds it.
TEST(Leash, SetEntityLinkIsTwoInts) {
    const auto bytes = [](const proto::cb::SetEntityLink& p) {
        u8 out[16] = {};
        const u8* end = p.encode(out);
        EXPECT_EQ(static_cast<usize>(end - out), 8u);
        EXPECT_LE(static_cast<usize>(end - out), p.bound());
        return std::vector<u8>(out, out + 8);
    };
    EXPECT_EQ(bytes({300, 2}), (std::vector<u8>{0, 0, 1, 0x2c, 0, 0, 0, 2}));
    EXPECT_EQ(bytes({5, 0}), (std::vector<u8>{0, 0, 0, 5, 0, 0, 0, 0}));
}

// Mob.isWithinHome: no further than the radius from the lower corner of the block to that of the other - a block that far is out.
TEST(Leash, AHomeIsAsWideAsItsRadius) {
    ai::Self self{};
    EXPECT_TRUE(self.within_home(proto::BlockPos{1000, 0, 0}));  // (no home: anywhere)
    EXPECT_FALSE(self.restricted(10));
    self.home_radius = 5;
    self.home_position[0] = 10, self.home_position[1] = 64, self.home_position[2] = -4;
    EXPECT_TRUE(self.within_home(proto::BlockPos{14, 64, -4}));
    EXPECT_FALSE(self.within_home(proto::BlockPos{15, 64, -4}));
    EXPECT_TRUE(self.within_home(proto::BlockPos{13, 67, -4 + 2}));
    EXPECT_FALSE(self.within_home(proto::BlockPos{13, 68, -4}));
    // GoalUtils.mobRestricted: within the radius, the reach and one more of the middle of it.
    self.x = 10.5, self.y = 64.5, self.z = -3.5 + 15.9;
    EXPECT_TRUE(self.restricted(10));
    self.z = -3.5 + 16.0;
    EXPECT_FALSE(self.restricted(10));
    // "homeRadius * homeRadius" is an int's product: of a tag's 65536 it is nought, and nothing is within.
    self.home_radius = 65536;
    EXPECT_FALSE(self.within_home(proto::BlockPos{10, 64, -4}));
}

namespace {

// A RandomSource that says what it is told to - and counts what was asked of it.
struct Draws {
    std::vector<u32> ints;
    usize at = 0, asked = 0, doubles = 0;
    static u32 next_int(void* self, u32 bound) {
        Draws& d = *static_cast<Draws*>(self);
        ++d.asked;
        return (d.at < d.ints.size() ? d.ints[d.at++] : 0) % bound;
    }
    static float next_float(void*) { return 0.5f; }
    static double next_double(void* self) {
        ++static_cast<Draws*>(self)->doubles;
        return 0.5;
    }
    ai::Random random() { return {this, next_int, next_float, next_double}; }
};

float all_alike(void*, proto::BlockPos) { return 1.0f; }

}  // namespace

// RandomPos.generateRandomPosTowardDirection: who has a home draws two doubles more a try, and is bent towards it by a quarter of
// its reach (half of the draw's half) - and GoalUtils.isRestricted: a place outside is none.
TEST(Leash, AStrollStaysAboutTheHome) {
    world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
    world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::Mind mind;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.malus = proto::gen::mobs::kMalus[0];
    self.home_radius = 5;
    self.home_position[0] = 4, self.home_position[1] = -60, self.home_position[2] = -4;
    double out[3];
    {
        // (3, 0, -2), and 0.5 * 10 / 2 = 2.5 towards the home: x up, z down - (6.0, -4.0) from where it stands.
        Draws draws;
        draws.ints = {13, 7, 8};
        const ai::PosAsk ask{dim, self, mind.nav, draws.random(), all_alike, nullptr};
        ASSERT_TRUE(ai::default_random_pos(ask, 10, 7, out));
        EXPECT_EQ(draws.asked, 30u);
        EXPECT_EQ(draws.doubles, 20u);
        EXPECT_EQ(out[0], 6.5);
        EXPECT_EQ(out[2], -3.5);
    }
    {
        // (-6, 0, 6) is bent to (-3.5, 3.5) from it: (-3, 4), nine blocks from its home. None of the ten will do.
        Draws draws;
        for (u32 i = 0; i < 10; ++i) draws.ints.insert(draws.ints.end(), {4, 7, 16});
        const ai::PosAsk ask{dim, self, mind.nav, draws.random(), all_alike, nullptr};
        EXPECT_FALSE(ai::default_random_pos(ask, 10, 7, out));
        self.home_radius = -1;  // (the same draws of one that has none)
        draws.at = 0;
        ASSERT_TRUE(ai::default_random_pos(ask, 10, 7, out));
        EXPECT_EQ(out[0], -5.5);
        EXPECT_EQ(out[2], 6.5);
    }
}

// The way home of who has one and is outside it is walked, at the speed its class says (Blaze.registerGoals: "new
// MoveTowardsRestrictionGoal(this, 1)").
TEST(Leash, ABlazeWalksHome) {
    namespace mobs = proto::gen::mobs;
    const mobs::Mob& blaze = mobs::kMobs[mobs::kMobOf[entity_type::kBlaze]];
    u32 found = 0;
    for (u32 i = blaze.goals; i < blaze.goals + blaze.goal_count; ++i) {
        if (mobs::kRows[i].kind != mobs::kGoalMoveTowardsRestriction) continue;
        ++found;
        EXPECT_EQ(mobs::kRows[i].speed, 1.0);
        EXPECT_EQ(mobs::kRows[i].bits & mobs::kRowLeftOut, 0) << "its row runs";
    }
    EXPECT_EQ(found, 1u);
}

// A mob on a lead looks for its way in every tick, and a search that would find what the last one found is not made
// (ai::nav_move_to_again). Two of one mob: one makes every search, and is what vanilla has; whatever changes about them, the
// other's navigation is the same, field for field, after every tick.
namespace {

struct TwoOfOne {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    struct One {
        ai::Mind mind;
        ai::PathScratch scratch;
        ai::PathPool pool;
    } plain, wise;
    ai::NavAsked asked{};
    ai::Self self{};
    double to[3] = {24.5, -60.0, 15.5};
    i64 tick = 0;
    u32 searched = 0, spared = 0;
    bool entity = false;  // whether it goes to an entity there (nav_move_to_entity_again), and not to the place
    double lid = 1.0;     // how high every shulker box is: it moves without a change of the block

    static constexpr i32 kY = -60, kLow = 10, kHigh = 20;  // (a pen over the edge of a chunk, on either axis)

    static i32 lids(const void* user, i32 x, i32 y, i32 z, world::BlockState, double out[][6]) {
        const double lid = static_cast<const TwoOfOne*>(user)->lid;
        if (lid == 1.0) return world::Dimension::kTableShape;
        const double box[6] = {x + 0.0, y + 0.0, z + 0.0, x + 1.0, y + lid, z + 1.0};
        std::copy(box, box + 6, out[0]);
        return 1;
    }

    TwoOfOne() {
        for (i32 cx = -3; cx <= 3; ++cx)
            for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
        dim.set_moving_shapes(&TwoOfOne::lids, this);
        for (One* o : {&plain, &wise}) ai::nav_init(o->mind.nav, 16.0);
        becomes(entity_type::kCow);
        self.follow_range = 16.0f, self.max_up_step = 0.6f;
        self.on_ground = true, self.max_fall = 3;
        self.who.somebody = true;
        stands(15, kY, 15);
    }
    ~TwoOfOne() {
        for (One* o : {&plain, &wise}) ai::nav_stop(o->mind.nav, o->pool);
    }
    void becomes(u32 type) {
        self.width = entity_type::kInfo[type].width, self.height = entity_type::kInfo[type].height;
        self.malus = proto::gen::mobs::kMalus[proto::gen::mobs::kMalusRow[type]];
    }
    void stands(double x, double y, double z) {
        self.x = x + 0.5, self.y = y, self.z = z + 0.5;
        self.who.bottom = self.y;
    }
    void wall(i32 x, i32 z, world::BlockState s) { dim.set_block(x, kY, z, s), dim.set_block(x, kY + 1, z, s); }
    void pen(world::BlockState s) {
        for (i32 i = kLow; i <= kHigh; ++i) wall(i, kLow, s), wall(i, kHigh, s), wall(kLow, i, s), wall(kHigh, i, s);
    }
    // One tick of both: they ask, and follow what they have. It goes: from node to node, as a mob does.
    void goes(bool walks) {
        ++tick;
        ai::NavEnv a{dim, plain.scratch, plain.pool, tick}, b{dim, wise.scratch, wise.pool, tick};
        plain.scratch.nodes.clear(), wise.scratch.nodes.clear();
        if (entity) {
            const proto::BlockPos at{static_cast<i32>(std::floor(to[0])), static_cast<i32>(std::floor(to[1])),
                                     static_cast<i32>(std::floor(to[2]))};
            const bool went = ai::nav_move_to_entity(plain.mind, self, a, at, 1.0);
            ASSERT_EQ(ai::nav_move_to_entity_again(asked, wise.mind, self, b, at, 1.0), went) << tick;
        } else {
            const bool went = ai::nav_move_to(plain.mind, self, a, to[0], to[1], to[2], 1, 1.0);
            ASSERT_EQ(ai::nav_move_to_again(asked, wise.mind, self, b, to[0], to[1], to[2], 1, 1.0), went) << tick;
        }
        if (!plain.scratch.nodes.empty()) (wise.scratch.nodes.empty() ? spared : searched) += 1;
        same();
        ai::nav_tick(plain.mind, self, a), ai::nav_tick(wise.mind, self, b);
        same();
        if (const ai::Path* p = plain.mind.nav.path; walks && p && !p->done())
            stands(p->nodes()[p->next].x, p->nodes()[p->next].y, p->nodes()[p->next].z);
    }
    void same() {
        const ai::Nav &p = plain.mind.nav, &w = wise.mind.nav;
        ASSERT_EQ(p.path == nullptr, w.path == nullptr) << tick;
        if (p.path) {
            ASSERT_EQ(p.path->count, w.path->count) << tick;
            for (u32 i = 0; i < p.path->count; ++i) {
                const ai::PathNode &m = p.path->nodes()[i], &n = w.path->nodes()[i];
                ASSERT_TRUE(m.x == n.x && m.y == n.y && m.z == n.z) << tick << ", node " << i;
            }
            ASSERT_EQ(p.path->next, w.path->next) << tick;
        }
        ASSERT_EQ(p.has_target, w.has_target) << tick;
        ASSERT_EQ(p.target, w.target) << tick;
        ASSERT_EQ(p.reach, w.reach) << tick;
        ASSERT_EQ(p.stuck, w.stuck) << tick;
        ASSERT_EQ(p.timeout_timer, w.timeout_timer) << tick;
        ASSERT_EQ(p.timeout_limit, w.timeout_limit) << tick;
        for (u32 i = 0; i < 3; ++i) ASSERT_EQ(p.timeout_node[i], w.timeout_node[i]) << tick;
        ASSERT_EQ(p.last_stuck_check, w.last_stuck_check) << tick;
        ASSERT_EQ(p.speed_modifier, w.speed_modifier) << tick;
    }
};

}  // namespace

// In a pen with its holder outside it, or beside its holder: once it is where its way ends, it looks no more - and again as soon
// as a block of the pen is another.
TEST(Leash, AWayIsLookedForOnce) {
    TwoOfOne t;
    t.pen(state_of("minecraft:stone"));
    for (u32 i = 0; i < 40; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    ASSERT_NE(t.asked.changes, 0u);
    const u32 searched = t.searched, spared = t.spared;
    for (u32 i = 0; i < 100; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_EQ(t.searched, searched);
    EXPECT_EQ(t.spared, spared + 100);
    // Far off a block changes: nothing. A gap in the pen: it is out, and with its holder.
    t.dim.set_block(-40, t.kY, -40, state_of("minecraft:stone"));
    ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_EQ(t.searched, searched);
    t.wall(t.kHigh, 15, world::kAir);
    for (u32 i = 0; i < 40; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_GT(t.searched, searched);
    EXPECT_EQ(t.self.x, t.to[0] - 1.0);  // (a reach of one: the block beside it will do)
}

// How far a search looks is a part of what was asked: the pen's gap is on the far side, too far round for a cow that looks
// sixteen blocks far - it stays where it is, and looks no more -, and not for one that is made to look further (its
// FOLLOW_RANGE).
TEST(Leash, WhoLooksFurtherLooksAgain) {
    TwoOfOne t;
    t.pen(state_of("minecraft:stone"));
    t.wall(t.kLow, 15, world::kAir);
    for (u32 i = 0; i < 60; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_EQ(t.self.x, t.kHigh - 0.5);
    ASSERT_NE(t.asked.changes, 0u);
    t.self.follow_range = 48.0f;
    for (TwoOfOne::One* o : {&t.plain, &t.wise}) ai::nav_update_max_visited(o->mind.nav, t.self);
    for (u32 i = 0; i < 80; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_GT(t.self.x, static_cast<double>(t.kHigh + 1));
}

// A block whose shape is its block entity's, and moves without a change of the block: nothing is remembered of what was asked
// where one is in the way. (The boxes are in the floor: on the ground they would be a step over the pen's wall.) And once the
// lids are up, there is no way over them.
TEST(Leash, NoWayIsRememberedOverAMovingShape) {
    TwoOfOne t;
    t.pen(state_of("minecraft:stone"));
    for (i32 z = t.kLow + 1; z < t.kHigh; ++z) t.dim.set_block(t.kHigh - 2, t.kY - 1, z, state_of("minecraft:shulker_box"));
    for (u32 i = 0; i < 40; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_EQ(t.self.x, t.kHigh - 0.5);  // (over them, and at the wall)
    EXPECT_EQ(t.asked.changes, 0u);
    EXPECT_EQ(t.spared, 0u);
    t.stands(12, t.kY, 15), t.lid = 2.5;
    for (u32 i = 0; i < 40; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_LT(t.self.x, t.kHigh - 2.0);
    EXPECT_EQ(t.asked.changes, 0u);
    t.lid = 1.0;
    for (u32 i = 0; i < 40; ++i) ASSERT_NO_FATAL_FAILURE(t.goes(true));
    EXPECT_EQ(t.self.x, t.kHigh - 0.5);
    EXPECT_EQ(t.spared, 0u);
}

// ...whatever is changed about it: the blocks about it, of every kind that a way is found by; where it is, and how high; how
// large it is, what it may do, how far it may fall and step; where it is to go; and the lids of shulker boxes, of which no chunk
// tells.
TEST(Leash, AWayThatIsRememberedIsTheOneThatWouldBeFound) {
    constexpr std::string_view kBlocks[] = {"minecraft:stone",
                                            "minecraft:oak_fence",
                                            "minecraft:stone_slab",
                                            "minecraft:oak_door[half=lower]",
                                            "minecraft:oak_fence_gate",
                                            "minecraft:cactus",
                                            "minecraft:water",
                                            "minecraft:lava",
                                            "minecraft:fire",
                                            "minecraft:white_carpet",
                                            "minecraft:powder_snow",
                                            "minecraft:honey_block",
                                            "minecraft:oak_trapdoor[open=true]",
                                            "minecraft:cauldron",
                                            "minecraft:shulker_box",
                                            "minecraft:rail"};
    constexpr u32 kTypes[] = {entity_type::kCow, entity_type::kChicken, entity_type::kIronGolem, entity_type::kCamel};
    u32 searched = 0, spared = 0;
    for (u32 seed = 1; seed <= 24; ++seed) {
        SCOPED_TRACE(seed);
        TwoOfOne t;
        t.entity = seed > 12;
        std::mt19937 rng{seed};
        const auto below = [&](u32 n) { return static_cast<i32>(rng() % n); };
        const auto in_pen = [&] { return t.kLow + below(static_cast<u32>(t.kHigh - t.kLow + 1)); };
        t.pen(state_of(seed % 3 == 0 ? "minecraft:oak_fence" : "minecraft:stone"));
        t.becomes(kTypes[seed % 4]);
        const u32 calm = seed % 2 ? 40 : 12;  // (one change in so many ticks: long enough to come to rest, or hardly)
        for (u32 i = 0; i < 2500; ++i) {
            if (below(calm) == 0) {
                switch (below(15)) {
                    case 0:
                    case 1:
                    case 2: {  // a block in the pen, or of it
                        const std::string_view what = kBlocks[static_cast<usize>(below(static_cast<u32>(std::size(kBlocks))))];
                        t.dim.set_block(in_pen(), t.kY + below(2), in_pen(), below(2) ? world::kAir : state_of(what));
                        break;
                    }
                    case 3:
                        t.dim.set_block(in_pen(), t.kY - 1, in_pen(), below(2) ? world::kAir : state_of("minecraft:stone"));
                        break;
                    case 4: t.dim.set_block(-40, t.kY, -40 + below(4), state_of("minecraft:stone")); break;
                    case 5: t.stands(in_pen(), t.kY + (below(3) == 0 ? 0.5 : 0.0), in_pen()); break;
                    case 6: t.to[0] = 6.5 + below(20), t.to[1] = t.kY + below(3), t.to[2] = 6.5 + below(20); break;
                    case 7: t.self.max_fall = 3 + below(3); break;
                    case 8: t.self.on_ground = !t.self.on_ground; break;
                    case 9: t.self.x = t.self.x + 0.0625 * (below(5) - 2); break;
                    case 10: {  // a FloatGoal, a door it may open
                        const bool floats = below(2), opens = below(2);
                        for (TwoOfOne::One* o : {&t.plain, &t.wise})
                            o->mind.nav.can_float = floats, o->mind.nav.can_open_doors = opens;
                        break;
                    }
                    case 11: t.lid = 1.0 + 0.25 * below(3); break;
                    case 12: t.self.max_up_step = below(2) ? 0.6f : 1.0f; break;
                    case 13: t.dim.set_block(in_pen(), t.kY - below(2), in_pen(), state_of("minecraft:shulker_box")); break;
                    default:  // its FOLLOW_RANGE: how long a way may be, and how many cells a search looks at
                        t.self.follow_range = static_cast<float>(16 * (1 + below(3)));
                        for (TwoOfOne::One* o : {&t.plain, &t.wise}) ai::nav_update_max_visited(o->mind.nav, t.self);
                        break;
                }
            }
            ASSERT_NO_FATAL_FAILURE(t.goes(below(3) != 0));
            if (i % 16 == 0) t.dim.update_light(), t.dim.end_tick();
        }
        searched += t.searched, spared += t.spared;
    }
    // (That it was tried at all: either comes about by the thousand.)
    EXPECT_GT(searched, 1000u);
    EXPECT_GT(spared, 1000u);
}

// What the store keeps of a lead is gone with who was on it, and the slot's next owner has none.
TEST(Leash, GoesWithTheEntity) {
    entity::Lead lead;
    EXPECT_TRUE(lead.held());
    lead.at = entity::Lead::kAway;
    EXPECT_TRUE(lead.held()) << "a holder in another dimension holds it";
    lead.at = entity::Lead::kSaid;
    EXPECT_FALSE(lead.held()) << "nobody holds what a tag has only named";
    entity::BySlot<entity::Lead> leads;
    EXPECT_TRUE(leads.none());
    leads.make(3).net_id = 7;
    leads.make(9).net_id = 8;
    EXPECT_EQ(leads.count(), 2u);
    leads.drop(3);
    EXPECT_EQ(leads.find(3), nullptr);
    EXPECT_EQ(leads.find(9)->net_id, 8);
    EXPECT_EQ(leads.make(3).net_id, 0);
}
