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
// (ai::nav_move_to_again). Two of one mob, in a pen with its holder outside it: one makes every search, and is what vanilla has;
// whatever changes about them - a block of the pen, one far off, the place they are in, where they are to go, how far they may
// fall -, the other's navigation is the same, field for field, after every tick.
TEST(Leash, AWayIsLookedForOnceAndTheSame) {
    world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
    world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -3; cx <= 3; ++cx)
        for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
    constexpr i32 kY = -60, kLow = 10, kHigh = 20;  // (over the edge of a chunk, on either axis)
    const world::BlockState stone = state_of("minecraft:stone");
    const auto wall = [&](i32 x, i32 z, world::BlockState s) { dim.set_block(x, kY, z, s), dim.set_block(x, kY + 1, z, s); };
    for (i32 i = kLow; i <= kHigh; ++i) wall(i, kLow, stone), wall(i, kHigh, stone), wall(kLow, i, stone), wall(kHigh, i, stone);
    dim.update_light();
    dim.end_tick();

    struct One {
        ai::Mind mind;
        ai::PathScratch scratch;
        ai::PathPool pool;
    } plain, wise;
    ai::NavAsked asked{};
    for (One* o : {&plain, &wise}) ai::nav_init(o->mind.nav, 16.0);
    ai::Self self{};
    self.width = 0.9f, self.height = 1.4f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.on_ground = true, self.max_fall = 3;
    self.malus = proto::gen::mobs::kMalus[proto::gen::mobs::kMalusRow[entity_type::kCow]];
    self.who.somebody = true;
    self.x = 15.5, self.y = kY, self.z = 15.5;
    self.who.bottom = self.y;
    double to[3] = {24.5, kY, 15.5};
    std::mt19937 rng{26};
    const auto below = [&](u32 n) { return static_cast<i32>(rng() % n); };
    u32 searched = 0, spared = 0, missed = 0;
    for (i64 tick = 1; tick <= 20000; ++tick) {
        switch (below(64)) {
            case 0:
            case 1: {  // a block in the pen or of its wall
                const i32 x = kLow + below(kHigh - kLow + 1), z = kLow + below(kHigh - kLow + 1);
                if (x != static_cast<i32>(self.x) || z != static_cast<i32>(self.z)) wall(x, z, below(3) ? world::kAir : stone);
                break;
            }
            case 2: dim.set_block(-40, kY, -40, below(2) ? stone : world::kAir); break;  // one that no search comes near
            case 3: {                                                                    // it is somewhere else
                const i32 x = kLow + 1 + below(kHigh - kLow - 1), z = kLow + 1 + below(kHigh - kLow - 1);
                if (world::is_air(dim.block(x, kY, z))) self.x = x + 0.5, self.z = z + 0.5;
                break;
            }
            case 4: to[0] = 6.5 + below(20), to[2] = 6.5 + below(20); break;
            case 5: self.max_fall = 3 + below(2); break;
            case 6: self.on_ground = !self.on_ground; break;
            case 7: self.x = self.x + 0.0625 * (below(3) - 1); break;
            case 8:  // the wall whole again
                for (i32 i = kLow; i <= kHigh; ++i)
                    wall(i, kLow, stone), wall(i, kHigh, stone), wall(kLow, i, stone), wall(kHigh, i, stone);
                break;
            default: self.on_ground = true; break;
        }
        ai::NavEnv a{dim, plain.scratch, plain.pool, tick}, b{dim, wise.scratch, wise.pool, tick};
        const bool could = self.on_ground;
        const bool went = ai::nav_move_to(plain.mind, self, a, to[0], to[1], to[2], 1, 1.0);
        wise.scratch.nodes.clear();
        ASSERT_EQ(ai::nav_move_to_again(asked, wise.mind, self, b, to[0], to[1], to[2], 1, 1.0), went) << tick;
        if (could && !went) (wise.scratch.nodes.empty() ? spared : searched) += 1;
        if (went && wise.scratch.nodes.empty()) ++missed;  // (the way it is on: nobody searches)
        for (int again = 0; again < 2; ++again) {
            const ai::Nav &p = plain.mind.nav, &w = wise.mind.nav;
            ASSERT_EQ(p.path == nullptr, w.path == nullptr) << tick;
            if (p.path) {
                ASSERT_TRUE(p.path->same_as(w.path)) << tick;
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
            if (again == 0) ai::nav_tick(plain.mind, self, a), ai::nav_tick(wise.mind, self, b);
        }
        // It walks: at the end of its way it is there, once in a while.
        if (const ai::Path* p = plain.mind.nav.path; p && !p->done() && below(4) == 0) {
            const ai::PathNode& n = p->nodes()[p->count - 1];
            self.x = n.x + 0.5, self.z = n.z + 0.5;
        }
        if (tick % 16 == 0) dim.update_light(), dim.end_tick();
    }
    EXPECT_GT(searched, 1000u);
    EXPECT_GT(spared, 2000u);
    EXPECT_GT(missed, 0u);

    // A block whose shape is its block entity's, and moves without a change of the block: nothing is remembered of what was asked
    // beside one.
    for (i32 i = kLow; i <= kHigh; ++i) wall(i, kLow, stone), wall(i, kHigh, stone), wall(kLow, i, stone), wall(kHigh, i, stone);
    for (i32 x = kLow + 1; x < kHigh; ++x)
        for (i32 z = kLow + 1; z < kHigh; ++z) wall(x, z, world::kAir);
    self.x = 15.5, self.z = 15.5, self.on_ground = true, to[0] = 24.5, to[2] = 15.5;
    const auto settles = [&] {
        for (i64 tick = 1; tick <= 200; ++tick) {
            ai::NavEnv b{dim, wise.scratch, wise.pool, 20000 + tick};
            ai::nav_move_to_again(asked, wise.mind, self, b, to[0], to[1], to[2], 1, 1.0);
            if (const ai::Path* p = wise.mind.nav.path; p && !p->done())
                self.x = p->nodes()[p->count - 1].x + 0.5, self.z = p->nodes()[p->count - 1].z + 0.5;
            ai::nav_tick(wise.mind, self, b);
        }
    };
    settles();
    EXPECT_NE(asked.changes, 0u);
    for (i32 z = kLow + 1; z < kHigh; ++z) dim.set_block(kHigh - 2, kY, z, state_of("minecraft:shulker_box"));
    settles();
    EXPECT_EQ(asked.changes, 0u);
    for (One* o : {&plain, &wise}) ai::nav_stop(o->mind.nav, o->pool);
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
