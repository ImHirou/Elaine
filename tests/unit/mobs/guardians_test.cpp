// SPDX-License-Identifier: GPL-3.0-or-later
// A guardian and an elder guardian, with no game: what the generated rows say of them, and how a guardian goes
// (GuardianMoveControl.tick). The numbers are worked by hand from the jar's code; what a vanilla server's guardian does is
// tools/vanilla/mob_steps/guardians.py's to say.
#include <gtest/gtest.h>

#include <algorithm>
#include <string_view>
#include <vector>

#include "server/mobs/guardians.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace mobs = proto::gen::mobs;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

const mobs::Mob& mob_of(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }

}  // namespace

// Guardian.registerGoals: "goal.setFlags(EnumSet.of(MOVE, LOOK))" of the two that go somewhere; ElderGuardian's constructor:
// "randomStrollGoal.setInterval(400)".
TEST(Guardians, TheirGoalsAreVanillas) {
    for (const u32 type : {entity_type::kGuardian, entity_type::kElderGuardian}) {
        ASSERT_NE(mobs::kMobOf[type], mobs::kNoMob);
        const mobs::Mob& mob = mob_of(type);
        const u8 both = mobs::kFlagMove | mobs::kFlagLook;
        struct Goal {
            std::string_view name;
            u8 priority, flags;
            bool operator==(const Goal&) const = default;
        };
        std::vector<Goal> goals;
        for (u32 i = 0; i < mob.goal_count; ++i) {
            const mobs::GoalRow& row = mobs::kRows[mob.goals + i];
            goals.push_back({row.name, row.priority, row.flags});
        }
        const std::vector<Goal> want = {{"GuardianAttackGoal", 4, both},
                                        {"MoveTowardsRestrictionGoal", 5, both},
                                        {"RandomStrollGoal", 7, both},
                                        {"LookAtPlayerGoal", 8, mobs::kFlagLook},
                                        {"LookAtPlayerGoal", 8, mobs::kFlagLook},
                                        {"RandomLookAroundGoal", 9, both}};
        EXPECT_TRUE(goals == want) << "of entity type " << type;
        EXPECT_EQ(mobs::kRows[mob.goals + 2].n, type == entity_type::kGuardian ? 80 : 400);
        // The second of the two looks at guardians, elders among them, twelve blocks off and half as often.
        const mobs::GoalRow& look = mobs::kRows[mob.goals + 4];
        EXPECT_EQ(look.f[0], 12.0f);
        EXPECT_EQ(look.f[1], 0.01f);
        ASSERT_EQ(look.type_count, 2);
        // GuardianAttackSelector: a player, a squid - and what is one, a glow squid -, an axolotl.
        ASSERT_EQ(mob.target_count, 1);
        const mobs::GoalRow& target = mobs::kRows[mob.targets];
        std::vector<u32> prey(mobs::kTypes + target.types, mobs::kTypes + target.types + target.type_count);
        std::vector<u32> whom = {entity_type::kPlayer, entity_type::kSquid, entity_type::kGlowSquid, entity_type::kAxolotl};
        std::sort(whom.begin(), whom.end());
        EXPECT_EQ(prey, whom);
        EXPECT_NE(target.select, 0);
        EXPECT_EQ(target.opts, mobs::kOptMustSee);
        // It swims, by a control of its own that never waits, and turns its head all the way up.
        EXPECT_EQ(mob.nav, mobs::kNavWaterBound);
        EXPECT_EQ(mob.move_control, mobs::kControlOwn);
        EXPECT_EQ(mob.max_head_x, 180);
        EXPECT_EQ(mob.ambient_interval, 160);
        EXPECT_FALSE(mob.in_part);
        EXPECT_EQ(gp::kEntity[type].mover, gp::kMoverLiving);
    }
}

// From (0.5, 10, 0.5) to (3.5, 11, 4.5): the way is the square root of 26 long. "yRot" goes to atan2(4, 3) - 90 = -36.87, which
// is 323.13; the speed, from nought, to an eighth of 0.5. The sway is sin((tickCount + id) / 2) / 20 along (cos, sin) of that
// yaw; up it goes by sin(three quarters of the count) / 20 of (sin + cos), a quarter of it, and a tenth of the speed times the
// rise.
TEST(Guardians, OneSwaysAsItGoes) {
    ai::Self self{};
    self.x = 0.5, self.y = 10.0, self.z = 0.5;
    self.eye_height = 0.425f, self.movement_speed = 0.5;
    ai::PathPool pool;
    ai::Mind mind;
    mind.nav.path = pool.make(1);
    mind.nav.path->next = 0;
    double vel[3] = {0.0, 0.0, 0.0};

    // Nobody has sent it anywhere yet, path or not: it does not move.
    mind.steer.speed = 0.3f;
    EXPECT_FALSE(server::guardians::move_control(mind, self, mind.nav, 7, vel));
    EXPECT_EQ(mind.steer.speed, 0.0f);
    EXPECT_EQ(mind.steer.zza, 0.0f);
    EXPECT_EQ(vel[1], 0.0);

    ai::set_wanted_position(mind, 3.5, 11.0, 4.5, 1.0);
    EXPECT_TRUE(server::guardians::move_control(mind, self, mind.nav, 7, vel));
    EXPECT_NEAR(self.yaw, 323.1301f, 2e-3f);
    EXPECT_EQ(mind.body_yaw, self.yaw);
    EXPECT_FLOAT_EQ(mind.steer.speed, 0.0625f);
    EXPECT_FLOAT_EQ(mind.steer.zza, 0.0625f);
    EXPECT_NEAR(vel[0], -0.01403132410958946, 1e-6);
    EXPECT_NEAR(vel[1], -0.0009216032500126729, 1e-6);
    EXPECT_NEAR(vel[2], 0.01052350349467908, 1e-6);
    // With nothing to look at it looks two blocks ahead - and up by the rise over the length of the way once more.
    EXPECT_NEAR(mind.look[0], 1.6766968108291043, 1e-9);
    EXPECT_NEAR(mind.look[1], 10.463461550382467, 1e-6);
    EXPECT_NEAR(mind.look[2], 2.0689290811054724, 1e-9);
    EXPECT_EQ(mind.look_yaw_speed, 10.0f);
    EXPECT_EQ(mind.look_pitch_max, 40.0f);
    EXPECT_EQ(mind.move_op, ai::kMoveTo);  // (it never goes back to waiting)

    // What it looks at it goes on looking at, an eighth of the way from there to straight ahead.
    ai::set_look_at(mind, 8.5, 10.0, 0.5, 90.0f, 90.0f);
    self.yaw = 0.0f;
    vel[0] = vel[1] = vel[2] = 0.0;
    EXPECT_TRUE(server::guardians::move_control(mind, self, mind.nav, 8, vel));
    EXPECT_FLOAT_EQ(mind.steer.speed, 0.1171875f);
    EXPECT_NEAR(vel[0], -0.03027208902931771, 1e-6);
    EXPECT_NEAR(vel[1], 0.0015996995354846514, 1e-6);
    EXPECT_NEAR(vel[2], 0.0227040892365633, 1e-6);
    EXPECT_NEAR(mind.look[0], 7.647087101353638, 1e-9);
    EXPECT_NEAR(mind.look[1], 10.057932693797808, 1e-6);
    EXPECT_NEAR(mind.look[2], 0.696116135138184, 1e-9);

    // Where it was sent to the last bit there is no way: the velocity it has stays.
    ai::set_wanted_position(mind, self.x, self.y, self.z, 1.0);
    const double had = vel[0];
    EXPECT_TRUE(server::guardians::move_control(mind, self, mind.nav, 9, vel));
    EXPECT_EQ(vel[0], had);

    // Its path over, it stands.
    mind.nav.path->next = 1;
    EXPECT_FALSE(server::guardians::move_control(mind, self, mind.nav, 10, vel));
    EXPECT_EQ(mind.steer.speed, 0.0f);
    pool.drop(mind.nav.path);
    mind.nav.path = nullptr;
}
