// SPDX-License-Identifier: GPL-3.0-or-later
// Raids (server/mobs/raids.hpp): how many of whom a wave has, what a raid says of itself, and the file they are kept in. The
// numbers are Raid$RaiderType's and Raid's, read from the 26.3 jar and written out here by hand.
#include <gtest/gtest.h>

#include <cmath>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>

#include "nbt_bytes.hpp"
#include "server/mobs/raids.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

using namespace server;
namespace type = proto::gen::entity_type;
namespace raids = proto::gen::raids;

namespace {
enum Kind : u32 { kVindicator, kEvoker, kPillager, kWitch, kRavager };
}

TEST(Raids, AWaveHasSoManyOfEach) {
    ASSERT_EQ(std::size(raids::kWaveRows), 5u);
    const u32 types[] = {type::kVindicator, type::kEvoker, type::kPillager, type::kWitch, type::kRavager};
    for (u32 k = 0; k < 5; ++k) EXPECT_EQ(raids::kWaveRows[k].type, types[k]);
    // spawnsPerWaveBeforeBonus, by the number of the wave (there is no wave nought)
    const i32 of[5][8] = {{0, 0, 2, 0, 1, 4, 2, 5},
                          {0, 0, 0, 0, 0, 1, 1, 2},
                          {0, 4, 3, 3, 4, 4, 4, 2},
                          {0, 0, 0, 0, 3, 0, 0, 1},
                          {0, 0, 0, 1, 0, 1, 0, 2}};
    for (u32 k = 0; k < 5; ++k)
        for (i32 wave = 1; wave < 8; ++wave) EXPECT_EQ(raid_default_spawns(k, wave, 7, false), of[k][wave]) << k << ' ' << wave;
    // Easy has three waves, normal five, hard seven; and the wave that an omen of more than one brings beside is as large as the
    // last.
    EXPECT_EQ(raids::kGroups[0], 0);
    EXPECT_EQ(raids::kGroups[1], 3);
    EXPECT_EQ(raids::kGroups[2], 5);
    EXPECT_EQ(raids::kGroups[3], 7);
    EXPECT_EQ(raid_default_spawns(kVindicator, 8, 7, true), 5);
    EXPECT_EQ(raid_default_spawns(kPillager, 4, 3, true), 3);
    EXPECT_EQ(raid_default_spawns(kRavager, 6, 5, true), 1);
}

// getPotentialBonusSpawns: the draws it makes - on easy a vindicator's and a pillager's are two -, and what each may come to.
TEST(Raids, AWaveMayHaveMoreOfThem) {
    std::vector<u32> asked;
    const auto most = [&](u32 bound) {
        asked.push_back(bound);
        return bound - 1;
    };
    constexpr u32 kEasy = 1, kNormal = 2, kHard = 3;
    for (const u32 k : {u32{kVindicator}, u32{kPillager}}) {
        asked.clear();
        EXPECT_EQ(raid_bonus_spawns(k, 1, kEasy, false, most), 1);
        EXPECT_EQ(asked, (std::vector<u32>{2, 2}));
        asked.clear();
        EXPECT_EQ(raid_bonus_spawns(k, 1, kEasy, false, [&](u32 bound) { return asked.push_back(bound), 0u; }), 0);
        EXPECT_EQ(asked, (std::vector<u32>{2}));  // (nought of nought is not drawn)
        asked.clear();
        EXPECT_EQ(raid_bonus_spawns(k, 1, kNormal, false, most), 1);
        EXPECT_EQ(asked, (std::vector<u32>{2}));
        asked.clear();
        EXPECT_EQ(raid_bonus_spawns(k, 1, kHard, false, most), 2);
        EXPECT_EQ(asked, (std::vector<u32>{3}));
    }
    asked.clear();
    EXPECT_EQ(raid_bonus_spawns(kEvoker, 7, kHard, true, most), 0);
    EXPECT_EQ(raid_bonus_spawns(kWitch, 5, kEasy, false, most), 0);
    EXPECT_EQ(raid_bonus_spawns(kWitch, 2, kHard, false, most), 0);
    EXPECT_EQ(raid_bonus_spawns(kWitch, 4, kHard, false, most), 0);
    EXPECT_EQ(raid_bonus_spawns(kRavager, 7, kHard, false, most), 0);
    EXPECT_EQ(raid_bonus_spawns(kRavager, 4, kEasy, true, most), 0);
    EXPECT_TRUE(asked.empty());
    EXPECT_EQ(raid_bonus_spawns(kWitch, 3, kNormal, false, most), 1);
    EXPECT_EQ(raid_bonus_spawns(kRavager, 6, kNormal, true, most), 1);
}

// canBeLeader and getCelebrateSound of the six, and getEnchantOdds.
TEST(Raids, WhoLeadsAndHowTheyAreArmed) {
    for (const u32 t : {u32{type::kVindicator}, u32{type::kEvoker}, u32{type::kPillager}, u32{type::kIllusioner}}) {
        ASSERT_NE(raider_row(t), nullptr);
        EXPECT_TRUE(raider_row(t)->may_lead);
    }
    for (const u32 t : {u32{type::kWitch}, u32{type::kRavager}}) {
        ASSERT_NE(raider_row(t), nullptr);
        EXPECT_FALSE(raider_row(t)->may_lead);
    }
    EXPECT_EQ(raider_row(type::kVex), nullptr);
    EXPECT_EQ(raider_row(type::kZombie), nullptr);
    const float odds[] = {0.0f, 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.0f};
    for (i32 level = 0; level < 7; ++level) EXPECT_EQ(raid_enchant_odds(level), odds[level]) << level;
}

// Every one of them thinks, and first of all what Raider.registerGoals has it think, behind PatrollingMonster's: whom a wave
// sends comes for somebody. What the game does for who is of a raid it asks by the class, which nobody else has.
TEST(Raids, EveryOneOfThemThinks) {
    namespace mobs = proto::gen::mobs;
    const std::pair<u32, std::string_view> first[] = {{4, "LongDistancePatrolGoal"},
                                                      {1, "ObtainRaidLeaderBannerGoal"},
                                                      {3, "PathfindToRaidGoal"},
                                                      {4, "RaiderMoveThroughVillageGoal"},
                                                      {5, "RaiderCelebration"}};
    for (const raids::RaiderRow& r : raids::kRaiderRows) {
        ASSERT_NE(mobs::kMobOf[r.type], mobs::kNoMob) << r.type;
        const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[r.type]];
        EXPECT_TRUE(mob.classes & mobs::kClassRaider) << r.type;
        ASSERT_GE(mob.goal_count, std::size(first)) << r.type;
        for (u32 i = 0; i < std::size(first); ++i) {
            const mobs::GoalRow& goal = mobs::kRows[mob.goals + i];
            EXPECT_TRUE(goal.priority == first[i].first && goal.name == first[i].second) << r.type << ' ' << goal.name;
        }
    }
    u32 raiders = 0;
    for (const mobs::Mob& mob : mobs::kMobs) raiders += mob.classes & mobs::kClassRaider ? 1 : 0;
    EXPECT_EQ(raiders, std::size(raids::kRaiderRows));
}

// The questions of Raid that hang on counts: when a wave comes, and when none does any more.
TEST(Raids, WhenAWaveIsDue) {
    Raid r;
    r.groups = 3;
    EXPECT_TRUE(r.has_more_waves());
    EXPECT_FALSE(r.should_spawn_group());  // (its three hundred ticks run)
    EXPECT_FALSE(r.between_waves());       // (none has come yet)
    r.cooldown = 0;
    EXPECT_TRUE(r.should_spawn_group());
    r.members.push_back({1, {}, 1, 24.0f, false});
    r.groups_spawned = 1;
    EXPECT_FALSE(r.should_spawn_group());
    r.members.clear();
    r.cooldown = 300;
    EXPECT_TRUE(r.between_waves());
    r.cooldown = 0, r.groups_spawned = 3;
    EXPECT_FALSE(r.has_more_waves());
    EXPECT_FALSE(r.should_spawn_group());
    r.omen_level = 1;
    EXPECT_FALSE(r.has_more_waves());
    r.omen_level = 2;  // one more, and no more than one
    EXPECT_TRUE(r.has_more_waves());
    EXPECT_TRUE(r.should_spawn_bonus_group());
    EXPECT_TRUE(r.should_spawn_group());
    r.groups_spawned = 4;
    EXPECT_FALSE(r.has_more_waves());
    EXPECT_FALSE(r.should_spawn_group());
    r.leaders = {{1, 7}, {4, 9}};
    EXPECT_EQ(r.leader_of(4), 9u);
    EXPECT_EQ(r.leader_of(2), 0u);
}

// The name of its bar, a component as a tag: the raid's - and, of one of whom no more than two are left, how many: a number, as
// Component.translatable is given an Integer, and not a text that says one.
TEST(Raids, TheBarSaysHowManyAreLeft) {
    using namespace nbt_bytes;
    EXPECT_EQ(raid_name(), root(10, compound({s("translate", "event.minecraft.raid")})));
    const Bytes two = compound({l("with", 3, {be32(2)}), s("translate", "event.minecraft.raid.raiders_remaining")});
    EXPECT_EQ(raid_name(2),
              root(10, compound({l("extra", 10, {compound({s("", " - ")}), two}), s("translate", "event.minecraft.raid")})));
}

// Where a raid may begin and a patrol come: not in the nether (its dimension type says so), and on the mushrooms' fields no
// patrol.
TEST(Raids, WhereTheyMayBe) {
    namespace reg = proto::gen::reg;
    ASSERT_EQ(std::size(raids::kCanStart), std::size(proto::gen::dimension::kTypes));
    for (u32 t = 0; t < std::size(raids::kCanStart); ++t)
        EXPECT_EQ(raids::kCanStart[t], t != reg::dimension_type::kTheNether) << "dimension type " << t;
    namespace environment = proto::gen::environment;
    for (u32 b = 0; b < reg::worldgen_biome::kCount; ++b)
        EXPECT_EQ(environment::says(b, environment::kAsksCanPillagerPatrolSpawn, true),
                  b != reg::worldgen_biome::kMushroomFields);
    EXPECT_EQ(raids::kPatrolsFrom, 5 * 24000);  // the first five days
    // #raiders, which a bell asks for: whoever is a Raider.
    EXPECT_EQ(std::size(proto::gen::mobs::kRaiders), std::size(raids::kRaiderRows));
    for (const u32 t : proto::gen::mobs::kRaiders) EXPECT_NE(raider_row(t), nullptr) << t;
}

namespace {
KeptRaids some() {
    KeptRaids k;
    k.next_id = 5, k.tick = 123456;
    KeptRaid r;
    r.id = 3, r.started = true, r.active = false, r.status = RaidStatus::kLoss;
    r.ticks_active = 0x0123, r.omen_level = 5, r.groups = 7, r.groups_spawned = 8, r.cooldown = 299, r.post_raid_ticks = 40;
    r.total_health = 124.5f, r.center = {-100, 64, 3000};
    r.heroes = {{1, 2}, {0xFFFFFFFFFFFFFFFFull, 0x8000000000000000ull}};
    k.raids = {r};
    r.id = 5, r.started = false, r.active = true, r.status = RaidStatus::kOngoing, r.heroes.clear();
    k.raids.push_back(r);
    return k;
}
std::vector<u8> bytes_of(const KeptRaids& k) {
    base::ByteBuf out;
    write_raids(k, out);
    return {out.data, out.data + out.len};
}
}  // namespace

TEST(Raids, AreKeptAsTheyWere) {
    const KeptRaids k = some();
    const std::vector<u8> bytes = bytes_of(k);
    // The head, and the first of them, byte by byte.
    const std::vector<u8> head = {1, 0, 0, 0, 5, 0, 1, 0xE2, 0x40, 2, 0, 0, 0, 3, 1, 2, 0, 0, 0, 0, 0, 0, 1, 0x23, 5, 7};
    ASSERT_GE(bytes.size(), head.size());
    EXPECT_EQ(std::vector<u8>(bytes.begin(), bytes.begin() + static_cast<isize>(head.size())), head);
    KeptRaids back;
    ASSERT_TRUE(read_raids(bytes, -64, 319, back));
    EXPECT_EQ(back.next_id, 5);
    EXPECT_EQ(back.tick, 123456);
    ASSERT_EQ(back.raids.size(), 2u);
    const KeptRaid &r = back.raids[0], &was = k.raids[0];
    EXPECT_EQ(r.id, 3);
    EXPECT_TRUE(r.started);
    EXPECT_FALSE(r.active);
    EXPECT_EQ(r.status, RaidStatus::kLoss);
    EXPECT_EQ(r.ticks_active, 0x0123);
    EXPECT_EQ(r.omen_level, 5);
    EXPECT_EQ(r.groups, 7);
    EXPECT_EQ(r.groups_spawned, 8);
    EXPECT_EQ(r.cooldown, 299);
    EXPECT_EQ(r.post_raid_ticks, 40);
    EXPECT_EQ(r.total_health, 124.5f);
    EXPECT_EQ(r.center.x, -100);
    EXPECT_EQ(r.center.y, 64);
    EXPECT_EQ(r.center.z, 3000);
    EXPECT_EQ(r.heroes, was.heroes);
    EXPECT_TRUE(back.raids[1].active);
    EXPECT_FALSE(back.raids[1].started);
}

// A file that is cut off, is of another version, or has a number no raid has is refused, and not half read.
TEST(Raids, AFileThatIsNoneIsRefused) {
    const std::vector<u8> bytes = bytes_of(some());
    KeptRaids back;
    for (usize n = 0; n < bytes.size(); ++n) EXPECT_FALSE(read_raids({bytes.data(), n}, -64, 319, back)) << n;
    std::vector<u8> other = bytes;
    other[0] = 2;
    EXPECT_FALSE(read_raids(other, -64, 319, back));
    const auto refused = [&](auto&& change) {
        KeptRaids k = some();
        change(k);
        return !read_raids(bytes_of(k), -64, 319, back);
    };
    EXPECT_FALSE(refused([](KeptRaids&) {}));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.next_id = 4; }));  // (one of them has an id that was not given yet)
    EXPECT_TRUE(refused([](KeptRaids& k) { k.next_id = std::numeric_limits<i32>::max(); }));  // (there is no next one)
    EXPECT_FALSE(
        refused([](KeptRaids& k) { k.tick = std::numeric_limits<i32>::max(); }));  // (Raids.tick: an int that goes round)
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[1].id = 3; }));                 // two of one id
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].id = 0; }));                 // (nought is "none")
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].groups = 8; }));             // Raid$RaiderType has no such wave
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].groups_spawned = 9; }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].groups_spawned = -1; }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].omen_level = 6; }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].cooldown = 301; }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].status = static_cast<RaidStatus>(4); }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].total_health = std::numeric_limits<float>::quiet_NaN(); }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].center.x = std::numeric_limits<i32>::min(); }));
    EXPECT_TRUE(refused([](KeptRaids& k) { k.raids[0].center.y = 5000; }));
}
