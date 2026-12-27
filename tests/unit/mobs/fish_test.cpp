// SPDX-License-Identifier: GPL-3.0-or-later
// The fish, of what asks no game: their rows against what the 26.3 jar says (net.minecraft.world.entity.animal.fish:
// registerGoals, createNavigation, the sounds; tags/entity_type/not_scary_for_pufferfish.json) - read there by hand, not by the
// generator -, and that each class's code is behind its hooks.
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../members.hpp"
#include "entity/bucketed.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/spawning.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;

const mobs::Mob& mob(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }

// The priorities of its goals, by the order they are added in.
std::vector<int> priorities(u32 type) {
    std::vector<int> of;
    const mobs::Mob& m = mob(type);
    for (u32 i = 0; i < m.goal_count; ++i) of.push_back(mobs::kRows[m.goals + i].priority);
    return of;
}

TEST(Fish, HaveTheGoalsOfTheirClasses) {
    // AbstractFish.registerGoals: 0 PanicGoal, 2 AvoidEntityGoal, 4 FishSwimGoal; AbstractSchoolingFish: "super", 5
    // FollowFlockLeaderGoal; Pufferfish: "super", 1 PufferfishPuffGoal.
    for (const u32 type : {et::kCod, et::kSalmon, et::kTropicalFish})
        EXPECT_EQ(priorities(type), (std::vector<int>{0, 2, 4, 5})) << type;
    EXPECT_EQ(priorities(et::kPufferfish), (std::vector<int>{0, 2, 4, 1}));
    for (const u32 type : {et::kCod, et::kSalmon, et::kTropicalFish, et::kPufferfish}) {
        const mobs::GoalRow& avoid = mobs::kRows[mob(type).goals + 1];
        EXPECT_EQ(avoid.f[0], 8.0f);
        EXPECT_EQ(avoid.speed, 1.6);
        EXPECT_EQ(avoid.speed2, 1.4);
        ASSERT_EQ(avoid.type_count, 1);
        EXPECT_EQ(mobs::kTypes[avoid.types], et::kPlayer);
        const mobs::GoalRow& swim = mobs::kRows[mob(type).goals + 2];
        EXPECT_EQ(swim.speed, 1.0);
        EXPECT_EQ(swim.n, 40);
        EXPECT_EQ(mob(type).ambient_interval, 120);  // WaterAnimal.getAmbientSoundInterval
    }
    EXPECT_EQ(mob(et::kPufferfish).ambient_sound, mobs::kNoSound);  // (it has none: Mob.getAmbientSound)
    EXPECT_NE(mob(et::kCod).ambient_sound, mobs::kNoSound);
}

TEST(Fish, ScareNoPufferfish) {
    const std::vector<u32> all = members_of(mobs::fish::kNotScaryForPufferfish);
    const std::set<u32> of(all.begin(), all.end());
    EXPECT_EQ(of, (std::set<u32>{et::kTurtle, et::kGuardian, et::kElderGuardian, et::kCod, et::kPufferfish, et::kSalmon,
                                 et::kTropicalFish, et::kDolphin, et::kSquid, et::kGlowSquid, et::kTadpole, et::kNautilus,
                                 et::kZombieNautilus, et::kSulfurCube}));
}

// AbstractSchoolingFish.finalizeSpawn: "if (groupData == null) groupData = new SchoolSpawnGroupData(this); else startFollowing(
// ((SchoolSpawnGroupData) groupData).leader)".
TEST(Fish, OfAGroupFollowItsFirst) {
    server::SpawnGroup group;
    EXPECT_EQ(server::school_joins(group, 11), 0u);
    EXPECT_EQ(server::school_joins(group, 12), 11u);
    EXPECT_EQ(server::school_joins(group, 13), 11u);
    EXPECT_FALSE(group.full);
}

// TropicalFish.finalizeSpawn: "if (groupData instanceof TropicalFishGroupData tropical) variant = tropical.variant; else if
// (random.nextFloat() < 0.9d) { variant = Util.getRandom(COMMON_VARIANTS, random); groupData = new TropicalFishGroupData(this,
// variant); } else { isSchool = false; ... }", and isMaxGroupSizeReached: "!isSchool".
TEST(Fish, OfATropicalGroupLookAlikeOnceOneIsOfACommonKind) {
    int draws = 0;
    const auto join = [&](server::SpawnGroup& group, u64 self, float drawn, u32 which) {
        const u64 leads = server::school_joins(group, self);
        const i32 fish = server::tropical_fish_joins(
            group, self, [&] { return ++draws, drawn; }, [&](u32 bound) { return ++draws, which % bound; });
        return std::pair{leads, fish};
    };
    using Joined = std::pair<u64, i32>;
    const auto packed = [](const entity::TropicalFish& f) {
        return entity::pack_tropical_fish(proto::gen::variant::kTropicalFishPattern[f.pattern].id, f.base, f.colour);
    };
    const i32 fifth = packed(entity::kCommonTropicalFish[4]);
    {  // A common one first: the rest are as it is, follow it, and draw nothing.
        server::SpawnGroup group;
        EXPECT_EQ(join(group, 11, 0.5f, 4), (Joined{0, fifth}));
        EXPECT_FALSE(group.full);
        draws = 0;
        EXPECT_EQ(join(group, 12, 0.95f, 9), (Joined{11, fifth}));
        EXPECT_EQ(join(group, 13, 0.5f, 9), (Joined{11, fifth}));
        EXPECT_EQ(draws, 0);
        EXPECT_FALSE(group.full);
    }
    {  // ("nextFloat() < 0.9d", of a double: the float that is written 0.9 is under it.)
        server::SpawnGroup group;
        EXPECT_EQ(join(group, 11, 0.9f, 4), (Joined{0, fifth}));
        EXPECT_FALSE(group.full);
    }
    {  // Another first: it ends its group, which has no colours of it.
        server::SpawnGroup group;
        draws = 0;
        const Joined first = join(group, 11, 0.95f, 3);
        EXPECT_EQ(first, (Joined{0, packed({3, 3, 3})}));
        EXPECT_EQ(draws, 4);
        EXPECT_TRUE(group.full);
        EXPECT_EQ(group.kind, server::SpawnGroup::kSchool);
        // Who is made with it all the same follows it, and is of its own kind; the first common one leads from there.
        EXPECT_EQ(join(group, 12, 0.95f, 5), (Joined{11, packed({5, 5, 5})}));
        EXPECT_TRUE(group.full);
        EXPECT_EQ(join(group, 13, 0.5f, 4), (Joined{11, fifth}));
        EXPECT_FALSE(group.full);
        EXPECT_EQ(join(group, 14, 0.95f, 0), (Joined{13, fifth}));
    }
}

TEST(Fish, HaveTheirCodeBehindTheirHooks) {
    for (const u32 type : {et::kCod, et::kSalmon, et::kTropicalFish, et::kPufferfish}) {
        const server::ClassHooks& h = server::hooks_of(type);
        EXPECT_TRUE(h.acts && h.stays && h.persists && h.interact) << type;
        EXPECT_EQ(h.touched != nullptr, type == et::kPufferfish) << type;
        EXPECT_EQ(h.before != nullptr, type == et::kPufferfish) << type;
        EXPECT_EQ(h.size != nullptr, type == et::kPufferfish) << type;  // (its tick changes how large it is)
        EXPECT_EQ(h.finalize != nullptr, type != et::kPufferfish) << type;
        EXPECT_EQ(h.made != nullptr, type != et::kPufferfish) << type;
        EXPECT_NE(h.after, nullptr) << type;
    }
    // (A salmon's size and a tropical fish's colours are drawn by their own.)
    EXPECT_NE(server::hooks_of(et::kSalmon).finalize, server::hooks_of(et::kCod).finalize);
    EXPECT_NE(server::hooks_of(et::kTropicalFish).finalize, server::hooks_of(et::kCod).finalize);
    EXPECT_EQ(server::hooks_of(et::kPig).acts, nullptr);
}

}  // namespace
