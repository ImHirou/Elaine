// SPDX-License-Identifier: GPL-3.0-or-later
// The drowned and the zombie villager, of what asks no game: their rows against what the 26.3 jar says
// (net.minecraft.world.entity.monster.zombie: Zombie.registerGoals, Drowned.addBehaviourGoals), how a drowned's move control
// pushes it (DrownedMoveControl.tick, worked out by hand), what it would rather hold, how fast a zombie villager is cured
// (ZombieVillager.getConversionProgress), and what a villager has heard once it is (GossipContainer.CODEC, GossipContainer.add,
// Villager.onReputationEventFrom). NBT is written out by hand (nbt_bytes.hpp).
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

#include "../nbt_bytes.hpp"
#include "ai/control.hpp"
#include "server/mobs/drowned.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/pickup.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace et = proto::gen::entity_type;
namespace it = proto::gen::item;
namespace mobs = proto::gen::mobs;
namespace path = proto::gen::path;

const mobs::Mob& mob(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }

struct Goal {
    int priority, kind;
    bool operator==(const Goal&) const = default;
};
std::vector<Goal> rows(u32 first, u32 count) {
    std::vector<Goal> of;
    for (u32 i = 0; i < count; ++i) of.push_back({mobs::kRows[first + i].priority, mobs::kRows[first + i].kind});
    return of;
}
std::vector<Goal> goals(u32 type) { return rows(mob(type).goals, mob(type).goal_count); }

}  // namespace

TEST(Drowned, HasTheGoalsOfItsClass) {
    // Zombie.registerGoals' three, then addBehaviourGoals: a zombie's spear, its way through a village and its fear of water are
    // not among them. (The last is the one it has while it may break doors.)
    EXPECT_EQ(goals(et::kDrowned), (std::vector<Goal>{{4, mobs::kGoalZombieAttackTurtleEgg},
                                                      {8, mobs::kGoalLookAtPlayer},
                                                      {8, mobs::kGoalRandomLookAround},
                                                      {1, mobs::kGoalDrownedGoToWater},
                                                      {2, mobs::kGoalDrownedTridentAttack},
                                                      {2, mobs::kGoalDrownedAttack},
                                                      {5, mobs::kGoalDrownedGoToBeach},
                                                      {6, mobs::kGoalDrownedSwimUp},
                                                      {7, mobs::kGoalRandomStroll},
                                                      {1, mobs::kGoalBreakDoor}}));
    EXPECT_EQ(mob(et::kDrowned).late, 1);
    // "new DrownedTridentAttackGoal(this, 1.0, 40, 10.0f)"; "super(drowned, speedModifier, 8, 2)": two levels up and down.
    const mobs::GoalRow* const row = mobs::kRows + mob(et::kDrowned).goals;
    EXPECT_EQ(row[4].n, 40);
    EXPECT_EQ(row[4].f[0], 10.0f);
    EXPECT_EQ(row[6].n, 2);
    // Its target rows are behind those: who hit it, then players - by okTarget, and nobody else is -, villagers, golems,
    // axolotls, young turtles.
    const mobs::GoalRow* const targets = mobs::kRows + mob(et::kDrowned).targets;
    EXPECT_EQ(targets[0].kind, mobs::kGoalHurtByTarget);
    std::vector<std::tuple<int, bool, bool>> of;  // (its priority, does it have to be seen, does a word of the class's choose)
    for (u32 i = 1; i < 6; ++i) {
        EXPECT_EQ(targets[i].kind, mobs::kGoalNearestAttackableTarget) << i;
        of.emplace_back(targets[i].priority, (targets[i].opts & mobs::kOptMustSee) != 0, targets[i].select != 0);
    }
    EXPECT_EQ(of, (std::vector<std::tuple<int, bool, bool>>{
                      {2, true, true}, {3, false, false}, {3, true, false}, {3, true, false}, {5, true, false}}));
    // It walks and swims, and water costs it nothing (setPathfindingMalus(PathType.WATER, 0.0f)); to a zombie it is dear.
    EXPECT_EQ(mob(et::kDrowned).nav, mobs::kNavAmphibious);
    EXPECT_EQ(mobs::kMalus[mobs::kMalusRow[et::kDrowned]][path::kWater], 0.0f);
    EXPECT_EQ(mobs::kMalus[mobs::kMalusRow[et::kZombie]][path::kWater], 8.0f);
}

TEST(Drowned, AZombieVillagerThinksAsAZombieDoes) {
    // It has no registerGoals of its own.
    EXPECT_EQ(goals(et::kZombieVillager), goals(et::kZombie));
    EXPECT_EQ(rows(mob(et::kZombieVillager).targets, 5), rows(mob(et::kZombie).targets, 5));
    for (const u32 type : {et::kZombieVillager, et::kDrowned}) {
        EXPECT_TRUE(mob(type).classes & mobs::kClassZombie) << type;
        EXPECT_TRUE(mob(type).burns) << type;  // #burn_in_daylight
    }
}

TEST(Drowned, SwimsMostlyByHowFarUpItHasToGo) {
    // At (0, 10, 0), to (3, 14, 0): five blocks, of which 4/5 are up. Its speed comes up by an eighth of the way to 0.23 a tick:
    // 0.02875, then 0.05390625. It is pushed by speed * 3 * 0.005 along x, speed * 0.8 * 0.1 up.
    ai::Mind m;
    ai::Self self{};
    self.y = 10.0, self.movement_speed = 0.23, self.in_water = true;
    ai::set_wanted_position(m, 3.0, 14.0, 0.0, 1.0);
    double vel[3] = {0.0, 0.0, 0.0};
    server::drowned::swim(m, self, vel, false, false);
    EXPECT_NEAR(m.steer.speed, 0.02875, 1e-7);
    EXPECT_EQ(m.steer.zza, m.steer.speed);  // (Mob.setSpeed: and ahead by it)
    EXPECT_NEAR(vel[0], 0.02875 * 3 * 0.005, 1e-9);
    EXPECT_NEAR(vel[1], 0.02875 * 0.8 * 0.1, 1e-9);
    EXPECT_EQ(vel[2], 0.0);
    // It has turned to where it goes - "atan2(zd, xd) * 57.29 - 90", kept between 0 and 360 -, its body with it.
    EXPECT_NEAR(self.yaw, 270.0f, 1e-3);
    EXPECT_EQ(m.body_yaw, self.yaw);
    EXPECT_EQ(m.move_op, ai::kMoveTo);  // (it does not go back to waiting, as MoveControl does)
    // After somebody who is higher up, or on its way to land: two thousandths more.
    double again[3] = {0.0, 0.0, 0.0};
    server::drowned::swim(m, self, again, true, false);
    EXPECT_NEAR(m.steer.speed, 0.05390625, 1e-7);
    EXPECT_NEAR(again[1], 0.002 + 0.05390625 * 0.8 * 0.1, 1e-9);
}

TEST(Drowned, WantsNothingWithoutAWay) {
    ai::Mind m;
    ai::Self self{};
    self.movement_speed = 0.23;
    m.steer.speed = m.steer.zza = 0.2f;
    double vel[3] = {0.1, -0.1, 0.1};
    server::drowned::swim(m, self, vel, true, false);  // (its operation is WAIT)
    EXPECT_EQ(m.steer.speed, 0.0f);
    EXPECT_EQ(m.steer.zza, 0.0f);
    EXPECT_EQ(vel[0], 0.1);
    EXPECT_EQ(vel[1], -0.1 + 0.002);
    ai::set_wanted_position(m, 3.0, 0.0, 0.0, 1.0);
    m.steer.speed = 0.2f;
    server::drowned::swim(m, self, vel, false, true);  // (its path is done)
    EXPECT_EQ(m.steer.speed, 0.0f);
    EXPECT_EQ(vel[1], -0.1 + 0.002);
    // Right where it wants to be the way up is nought by nought: a vector with no number in it is not taken (Entity.
    // setDeltaMovement), and its velocity stays - while its speed comes up all the same.
    ai::set_wanted_position(m, 0.0, 0.0, 0.0, 1.0);
    server::drowned::swim(m, self, vel, false, false);
    EXPECT_GT(m.steer.speed, 0.0f);
    EXPECT_EQ(vel[0], 0.1);
    EXPECT_EQ(vel[1], -0.1 + 0.002);
    // Where it does not swim it is pulled down, unless it stands.
    server::drowned::sink(self, vel);
    EXPECT_EQ(vel[1], -0.1 + 0.002 - 0.008);
    self.on_ground = true;
    server::drowned::sink(self, vel);
    EXPECT_EQ(vel[1], -0.1 + 0.002 - 0.008);
}

TEST(Drowned, WouldRatherHaveATrident) {
    // Drowned.getPreferredWeaponType: #drowned_preferred_weapons, which is a trident. Of two of which one is of them that one is
    // the better, whatever they do (Mob.compareWeapons) - a netherite sword hits as hard as a trident does.
    using item::ItemStack;
    const auto& preferred = mobs::drowned::kPreferredWeapons;
    ASSERT_EQ(std::size(preferred), 1u);
    EXPECT_EQ(preferred[0], it::kTrident);
    const server::pickup::Bases bases{.attack = 3.0};
    const ItemStack trident(it::kTrident, 1), axe(it::kNetheriteAxe, 1);
    EXPECT_TRUE(server::pickup::can_replace(trident, axe, item::equip::kMainhand, bases, preferred));
    EXPECT_FALSE(server::pickup::can_replace(axe, trident, item::equip::kMainhand, bases, preferred));
    EXPECT_TRUE(server::pickup::can_replace(axe, trident, item::equip::kMainhand, bases, {}));
}

// ---------------------------------------------------------------------------- what is heard of whom

namespace {

using namespace nbt_bytes;

struct Gossip {
    u32 of;  // (the last of the UUID's four ints; the others are nought)
    std::string type;
    i32 value;
    bool operator==(const Gossip&) const = default;
};
Bytes target(u32 of) { return entry(11, "Target", be32(4) + be32(0) + be32(0) + be32(0) + be32(of)); }
Bytes said(u32 of, std::string_view type, u32 value) { return compound({target(of), s("Type", type), i("Value", value)}); }

// What is written of a list of these entries, `cured_by` somebody (0: nobody).
std::vector<Gossip> heard(const Bytes& gossips, u32 cured_by) {
    const Bytes in = root(10, compound({gossips}));
    nbt::Doc doc;
    EXPECT_EQ(doc.parse(in, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    base::ByteBuf out;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    const Uuid who{0, cured_by};
    server::zombie_villager::put_gossips(doc.root().get("Gossips"), cured_by ? &who : nullptr, w);
    w.end_compound();
    nbt::Doc again;
    EXPECT_EQ(again.parse({out.data, out.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::vector<Gossip> all;
    const nbt::Tag list = again.root().get("Gossips");
    EXPECT_EQ(list.type, nbt::kList);
    for (const nbt::Tag e : list.elements()) {
        Uuid of;
        EXPECT_TRUE(server::uuid_of(e.get("Target"), of));
        all.push_back({static_cast<u32>(of.lo), std::string(e.get("Type").str()), e.get("Value").int_value()});
    }
    return all;
}

}  // namespace

TEST(ZombieVillager, KeepsWhatIsAGossipAndLeavesOutWhatIsNone) {
    EXPECT_EQ(heard(l("Gossips", 0, {}), 0), std::vector<Gossip>{});
    EXPECT_EQ(heard(l("Gossips", 10,
                      {said(1, "trading", 9), said(1, "slander", 9), said(2, "minor_negative", 0),
                       said(2, "minor_negative", 0xFFFFFFFFu), compound({s("Type", "trading"), i("Value", 3)}),
                       compound({target(3), i("Value", 3)}), compound({target(3), s("Type", "trading")}),
                       said(4, "major_negative", 2147483647)}),
                    0),
              (std::vector<Gossip>{{1, "trading", 9}, {4, "major_negative", 2147483647}}));
}

TEST(ZombieVillager, ThinksTheMostOfWhoeverCuredIt) {
    // Twenty and twenty-five are the most there is of either: what it had heard of them before is no more than that.
    EXPECT_EQ(heard(l("Gossips", 0, {}), 7), (std::vector<Gossip>{{7, "major_positive", 20}, {7, "minor_positive", 25}}));
    EXPECT_EQ(heard(l("Gossips", 10,
                      {said(7, "major_positive", 20), said(7, "minor_negative", 50), said(8, "major_positive", 5),
                       said(7, "minor_positive", 1)}),
                    7),
              (std::vector<Gossip>{
                  {7, "minor_negative", 50}, {8, "major_positive", 5}, {7, "major_positive", 20}, {7, "minor_positive", 25}}));
}

TEST(ZombieVillager, IsCuredFasterAmongBedsAndIronBars) {
    // What a tick is worth, of these draws, with so many blocks that help in the first rows of the eight by eight by eight.
    const auto worth = [](std::vector<float> draws, i32 helpers, usize& used) {
        used = 0;
        i32 asked = 0;
        const i32 amount = server::zombie_villager::conversion_progress(
            [&](i32 x, i32 y, i32 z) {
                EXPECT_TRUE(x >= 0 && x < 8 && y >= 0 && y < 8 && z >= 0 && z < 8);
                EXPECT_EQ(asked++, x * 64 + y * 8 + z);  // (x outermost, z innermost)
                return x * 64 + y * 8 + z < helpers;
            },
            [&] { return used < draws.size() ? draws[used++] : (ADD_FAILURE() << "a draw too many", 1.0f); });
        return std::pair{amount, asked};
    };
    usize used = 0;
    EXPECT_EQ(worth({0.01f}, 512, used), (std::pair{1, 0}));  // ninety-nine ticks in a hundred look at nothing
    EXPECT_EQ(worth({0.0f}, 0, used), (std::pair{1, 512}));
    EXPECT_EQ(worth({0.009f, 0.29f, 0.3f, 0.0f}, 3, used), (std::pair{3, 512}));
    // No more than fourteen are found, whatever there is, and the look ends with the last of them.
    std::vector<float> all(15, 0.0f);
    EXPECT_EQ(worth(all, 512, used), (std::pair{15, 14}));
    EXPECT_EQ(used, 15u);
}
