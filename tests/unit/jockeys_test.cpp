// SPDX-License-Identifier: GPL-3.0-or-later
// Who comes on whom, as far as it is arithmetic (server/mobs/jockeys.hpp): what is drawn for it, and which chicken a young zombie
// gets on, of several; what a mob that is steered may not do; and where what is shorn off a mob falls.
#include <gtest/gtest.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "phys/riding.hpp"
#include "server/mobs/jockeys.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

using namespace server::jockeys;
using server::SpawnReason;
namespace et = proto::gen::entity_type;

namespace {

// SectionPos.asLong(x, y, z), by its definition: "(x & 0x3FFFFF) << 42 | (z & 0x3FFFFF) << 20 | y & 0xFFFFF".
long long packed(const Section& s) {
    return static_cast<long long>((static_cast<unsigned long long>(s.x) & 0x3FFFFF) << 42 |
                                  (static_cast<unsigned long long>(s.z) & 0x3FFFFF) << 20 |
                                  (static_cast<unsigned long long>(s.y) & 0xFFFFF));
}

// A source that gives these, one after another, and counts them.
struct Draws {
    std::vector<float> given;
    std::size_t made = 0;
    float operator()() { return made < given.size() ? given[made++] : (ADD_FAILURE() << "a draw too many", 1.0f); }
};

}  // namespace

// Zombie.finalizeSpawn, of a baby: "if (zombieData.canSpawnJockey) { if (random.nextFloat() < 0.05) ... else if
// (random.nextFloat() < 0.05) ... }", as doubles: what a float says of a twentieth is a little over it. Who may ride none - the
// one that sits on a strider already (Strider.finalizeSpawn: "new Zombie.ZombieGroupData(getSpawnAsBabyOdds(random), false)") -
// draws nothing.
TEST(Jockeys, AYoungZombieDrawsForItsChicken) {
    const auto asked = [](bool may, std::vector<float> given) {
        Draws draws{std::move(given)};
        const Chicken which = chicken_of(may, draws);
        return std::pair{which, draws.made};
    };
    EXPECT_EQ(asked(false, {}), (std::pair<Chicken, std::size_t>{Chicken::kNone, 0}));
    EXPECT_EQ(asked(true, {0.0f}), (std::pair<Chicken, std::size_t>{Chicken::kNear, 1}));
    EXPECT_EQ(asked(true, {0.05f, 0.0f}), (std::pair<Chicken, std::size_t>{Chicken::kNew, 2}));
    EXPECT_EQ(asked(true, {0.5f, 0.05f}), (std::pair<Chicken, std::size_t>{Chicken::kNone, 2}));
}

// Drowned.finalizeSpawn: one draw of whoever holds a trident, and it is made of a young one, and where drowned are many, too.
TEST(Jockeys, ADrownedWithATridentDrawsForItsNautilus) {
    for (const bool trident : {false, true})
        for (const bool baby : {false, true})
            for (const bool many : {false, true})
                for (const float drawn : {0.0f, 0.49f, 0.5f}) {
                    Draws draws{{drawn}};
                    EXPECT_EQ(on_nautilus(trident, baby, many, draws), trident && drawn < 0.5f && !baby && !many);
                    EXPECT_EQ(draws.made, trident ? 1u : 0u);
                }
}

// ZombieHorse.finalizeSpawn: "if (spawnReason == EntitySpawnReason.NATURAL)", and nothing of the kind of any other horse.
TEST(Jockeys, AZombieHorseThatComesByItselfCarriesAZombie) {
    for (const SpawnReason reason :
         {SpawnReason::kNatural, SpawnReason::kChunkGeneration, SpawnReason::kSpawner, SpawnReason::kConversion,
          SpawnReason::kOther, SpawnReason::kReinforcement, SpawnReason::kStructure}) {
        EXPECT_EQ(carries_zombie(et::kZombieHorse, reason), reason == SpawnReason::kNatural);
        for (const u32 type : {et::kHorse, et::kSkeletonHorse, et::kDonkey, et::kCamelHusk, et::kZombie})
            EXPECT_FALSE(carries_zombie(type, reason)) << type;
    }
}

// Mob.updateControlFlags: "MOVE: noController; JUMP: noController && notInBoat; LOOK: noController" - and never whom it is after.
TEST(Jockeys, WhoIsSteeredDoesNothingAndWhoSitsInABoatDoesNotJump) {
    EXPECT_EQ(flags_denied(false, false), 0);
    EXPECT_EQ(flags_denied(false, true), ai::kFlagJump);
    EXPECT_EQ(flags_denied(true, false), ai::kFlagMove | ai::kFlagJump | ai::kFlagLook);
    EXPECT_EQ(flags_denied(true, true), ai::kFlagMove | ai::kFlagJump | ai::kFlagLook);
}

// EntitySectionStorage.forEachAccessibleNonEmptySection: "for (int x = minX; x <= maxX; ++x)", and of one x its sections in the
// order of a LongAVLTreeSet of their packed positions: signed longs, of which z and y are the lower bits - so what is below
// nought comes last.
TEST(Jockeys, SectionsAreLookedThroughByTheirPackedPosition) {
    std::vector<Section> all;
    for (int x = -2; x <= 2; ++x)
        for (int z = -2; z <= 2; ++z)
            for (int y = -4; y <= 4; ++y) all.push_back({x, y, z});
    std::vector<Section> ours = all, theirs = all;
    std::reverse(ours.begin(), ours.end());
    std::sort(ours.begin(), ours.end(), before);
    std::sort(theirs.begin(), theirs.end(),
              [](const Section& a, const Section& b) { return a.x != b.x ? a.x < b.x : packed(a) < packed(b); });
    for (std::size_t i = 0; i < all.size(); ++i)
        ASSERT_TRUE(ours[i].x == theirs[i].x && ours[i].y == theirs[i].y && ours[i].z == theirs[i].z) << i;
    EXPECT_TRUE(before({0, 3, 0}, {0, -4, 0})) << "under the world's nought behind what is over it";
    EXPECT_TRUE(before({0, 0, 1}, {0, 0, -1}));
    EXPECT_TRUE(before({-1, 0, 0}, {0, 0, 0}));
    EXPECT_FALSE(before({1, 2, 3}, {1, 2, 3}));
}

// EntityAttachments.getAverage(PASSENGER), from which Mob.shearItem drops what it took off: on a pig its one seat, on a happy
// ghast the middle of its four, which lie on its four sides.
TEST(Jockeys, WhatIsShornOffFallsFromTheMiddleOfTheSeats) {
    namespace gr = proto::gen::riding;
    double at[3];
    phys::mean_point(gr::kRows[et::kPig].grown, at);
    EXPECT_EQ(at[0], 0.0);
    EXPECT_EQ(at[1], static_cast<double>(0.86875f));  // (EntityTypes.PIG: "passengerAttachments(0.86875f)")
    EXPECT_EQ(at[2], 0.0);
    ASSERT_EQ(gr::kRows[et::kHappyGhast].grown.count, 4);
    phys::mean_point(gr::kRows[et::kHappyGhast].grown, at);
    EXPECT_NEAR(at[0], 0.0, 1e-12);
    EXPECT_EQ(at[1], 4.0);
    EXPECT_NEAR(at[2], 0.0, 1e-12);
}
