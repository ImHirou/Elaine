// SPDX-License-Identifier: GPL-3.0-or-later
// A player's statistics (server/records/stats.hpp): the store against a map that does what vanilla's does (StatsCounter,
// ServerStatsCounter), what a client is told of them, how they are kept - bytes written out by hand from the layout in the header
// - and the numbers a way is counted by. Read from the 26.3 jar.
#include "server/records/stats.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string_view>

#include "proto/packets.hpp"
#include "proto/wire.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

using server::Stats;
namespace st = server::stat;  // (`stat` is a function of the system's)
namespace gen = server::stat::gen;
namespace cb = proto::cb;
namespace entity_type = proto::gen::entity_type;

namespace {

using Bytes = std::vector<u8>;
constexpr i32 kMost = std::numeric_limits<i32>::max(), kLeast = std::numeric_limits<i32>::min();

Bytes kept(const Stats& s) {
    base::ByteBuf out;
    s.save(out);
    return {out.data, out.data + out.len};
}

std::map<u32, i32> changed(Stats& s) {
    std::vector<cb::AwardStats::Count> told;
    s.take_changed(told);
    std::map<u32, i32> out;
    for (const auto& c : told) {
        EXPECT_LT(c.type, gen::kTypeCount);
        EXPECT_TRUE(out.emplace(st::of(static_cast<gen::Type>(c.type), c.value), c.count).second) << "one told twice";
    }
    return out;
}

// Every statistic there is.
std::vector<st::Id> all_of_them() {
    std::vector<st::Id> out;
    for (u32 type = 0; type < gen::kTypeCount; ++type)
        for (u32 value = 0; value < gen::kTypeValues[type]; ++value) out.push_back(st::of(static_cast<gen::Type>(type), value));
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------- the store

TEST(Stats, AreAMapThatRemembersWhatChanged) {
    std::mt19937 rng(26301);
    const std::vector<st::Id> all = all_of_them();
    Stats s;
    std::map<u32, i32> has;      // Object2IntMap<Stat<?>>
    std::set<u32> told_nothing;  // ServerStatsCounter.dirty
    for (u32 step = 0; step < 60000; ++step) {
        // (A few that come again and again, and any of the ten thousand; more of those of nothing in particular.)
        const u32 how = rng() % 8;
        const st::Id id = how < 3   ? st::of(gen::kCustom, rng() % gen::kCustomCount)
                          : how < 6 ? all[(rng() % 60) * 163]
                                    : all[rng() % all.size()];
        ASSERT_TRUE(st::valid(id));
        switch (rng() % 16) {
            case 0: {  // setValue
                const i32 value = rng() % 3 == 0 ? 0 : static_cast<i32>(rng());
                s.set(id, value);
                has[id] = value;
                told_nothing.insert(id);
                break;
            }
            case 1:  // sendStats
                if (rng() % 40 == 0) {
                    std::map<u32, i32> expected;
                    for (const u32 what : told_nothing) expected[what] = has[what];
                    ASSERT_EQ(changed(s), expected) << step;
                    ASSERT_TRUE(changed(s).empty()) << "what was told is not news";
                    told_nothing.clear();
                }
                break;
            case 2:  // it moves with its player's row
                if (rng() % 40 == 0) {
                    Stats other = std::move(s);
                    s = Stats{};
                    ASSERT_EQ(s.size(), 0u);
                    s = std::move(other);
                }
                break;
            case 3: ASSERT_EQ(s.get(id), has.contains(id) ? has[id] : 0) << step; break;
            default: {  // increment
                const i32 n = rng() % 50 == 0 ? static_cast<i32>(rng()) : static_cast<i32>(rng() % 4);
                const i32 now = static_cast<i32>(std::min<i64>(static_cast<i64>(has[id]) + n, kMost));
                has[id] = now;
                told_nothing.insert(id);
                ASSERT_EQ(s.add(id, n), now) << step;
            }
        }
    }
    ASSERT_EQ(s.size(), has.size());
    for (const st::Id id : all) ASSERT_EQ(s.get(id), has.contains(id) ? has[id] : 0);
    // ...and as it is read again.
    Stats back;
    ASSERT_TRUE(back.load(kept(s)));
    EXPECT_EQ(changed(back), has);
}

TEST(Stats, GoUpToTheMostAnIntIs) {
    for (const st::Id id : {st::custom(gen::kPlayTime), st::mined(1)}) {
        Stats s;
        s.set(id, kMost - 1);
        EXPECT_EQ(s.add(id, 1), kMost);
        EXPECT_EQ(s.add(id, 1), kMost);
        EXPECT_EQ(s.add(id, kMost), kMost);
        // "(int) Math.min((long) value + (long) count, 2147483647L)": there is no least.
        s.set(id, -5);
        EXPECT_EQ(s.add(id, kLeast), kMost - 4);
    }
}

// One that was set to nought, or awarded nothing, is one that it has: its client is told of it (Object2IntMap.put).
TEST(Stats, NoughtIsNotNone) {
    Stats s;
    EXPECT_TRUE(changed(s).empty());
    s.set(st::custom(gen::kTimeSinceDeath), 0);
    s.add(st::custom(gen::kAviateOneCm), 0);
    s.set(st::killed(3), 0);
    EXPECT_EQ(s.size(), 3u);
    EXPECT_EQ(changed(s), (std::map<u32, i32>{
                              {st::custom(gen::kTimeSinceDeath), 0}, {st::custom(gen::kAviateOneCm), 0}, {st::killed(3), 0}}));
}

TEST(Stats, WhatIsNoStatisticIsNotCounted) {
    Stats s;
    for (const st::Id id :
         {st::of(gen::kCustom, gen::kCustomCount), st::of(gen::kKilled, gen::kTypeValues[gen::kKilled]),
          st::of(gen::kMined, 0xFFFF), u32{gen::kTypeCount} << 16, u32{0x00FF0000}, ~0u, 1u << 31, 1u << 31 | 5}) {
        EXPECT_FALSE(st::valid(id));
        s.set(id, 7);
        EXPECT_EQ(s.add(id, 7), 0);
        EXPECT_EQ(s.get(id), 0);
    }
    EXPECT_EQ(s.size(), 0u);
    EXPECT_TRUE(changed(s).empty());
}

// ---------------------------------------------------------------------------- what a client is told

// ClientboundAwardStatsPacket: "map(Object2IntOpenHashMap::new, Stat.STREAM_CODEC, VAR_INT)"; a Stat: "registry(STAT_TYPE)
// .dispatch(Stat::getType, StatType::streamCodec)", which is "registry(registry.key())" of its values.
TEST(Stats, ThePacketIsAMapOfThem) {
    const cb::AwardStats::Count counts[] = {{gen::kCustom, gen::kJump, 3},
                                            {gen::kMined, gen::kTypeValues[gen::kMined] - 1u, 300},
                                            {gen::kKilledBy, 0, 0},
                                            {gen::kUsed, 7, -2}};
    const cb::AwardStats packet{counts};
    u8 buf[128];
    const u8* end = packet.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), packet.bound());
    proto::Reader r(buf, static_cast<usize>(end - buf));
    ASSERT_EQ(r.varint(), 4u);
    EXPECT_EQ(r.varint(), 8u);  // minecraft:custom
    EXPECT_EQ(r.varint(), 23u);
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_EQ(r.varint(), 0u);  // minecraft:mined
    EXPECT_EQ(r.varint(), 1310u);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.varint(), 7u);  // minecraft:killed_by
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 2u);  // minecraft:used
    EXPECT_EQ(r.varint(), 7u);
    EXPECT_EQ(static_cast<i32>(r.varint()), -2);
    EXPECT_TRUE(r.done());

    const cb::AwardStats none{};
    EXPECT_EQ(none.encode(buf), buf + 1);
    EXPECT_EQ(buf[0], 0);
}

// ---------------------------------------------------------------------------- how they are kept

TEST(Stats, AreKeptAsTheLayoutSays) {
    Stats s;
    s.set(st::custom(gen::kTimeSinceRest), 0);
    s.set(st::mined(5), 300);
    s.set(st::custom(gen::kLeaveGame), 2);
    s.set(st::mined(1), 10);
    s.set(st::killed(160), kMost);
    s.set(st::killed_by(0), -1);
    constexpr u8 kHigh = proto::gen::kWorldVersion >> 8, kLow = proto::gen::kWorldVersion & 0xFF;
    const Bytes expected = {2, kHigh, kLow,                                // the version, and whose numbers they are
                            2, 1,     10,   3,    0xAC, 0x02,              // mined: the second there is, the third behind that
                            0, 0,     0,    0,    0,                       // crafted, used, broken, picked_up, dropped
                            1, 0xA0,  0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x07,  // killed: 160
                            1, 0,     0xFF, 0xFF, 0xFF, 0xFF, 0x0F,        // killed_by: the first
                            2, 0,     2,    3,    0};                      // custom: leave_game, time_since_rest
    EXPECT_EQ(kept(s), expected);
    Stats back;
    back.set(st::used(9), 9);  // (of what it had before nothing stays)
    ASSERT_TRUE(back.load(expected));
    EXPECT_EQ(back.size(), 6u);
    EXPECT_EQ(back.get(st::mined(1)), 10);
    EXPECT_EQ(back.get(st::mined(5)), 300);
    EXPECT_EQ(back.get(st::killed(160)), kMost);
    EXPECT_EQ(back.get(st::killed_by(0)), -1);
    EXPECT_EQ(back.get(gen::kLeaveGame), 2);
    EXPECT_EQ(back.get(st::used(9)), 0);
    // "player.getStats().markAllDirty()": who is back is told everything, whatever it was told before it left.
    changed(s);
    EXPECT_EQ(changed(back).size(), 6u);
    EXPECT_EQ(kept(back), expected) << "and what a client has been told is not kept";

    // Nobody's: none of any kind.
    EXPECT_EQ(kept(Stats{}), (Bytes{2, kHigh, kLow, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    ASSERT_TRUE(back.load({}));
    EXPECT_EQ(back.size(), 0u);
}

// Version 1 did not say whose its numbers are, for they were 26.3's: what a player did with a thing is what it did with that
// thing, wherever it stands now.
TEST(Stats, ThoseOfTwentySixThreeAreOfTheSameThings) {
    // mined: a jukebox (332). crafted: a chest (404). used, broken, picked_up: nothing. dropped: a diamond sword (1050). killed:
    // a pig (101), a zombie (154). killed_by: a zombie. custom: leave_game (0), the last there is (77).
    const Bytes then = {1, 1, 0xCC, 0x02, 7,  1,  0x94, 0x03, 8,    0,  0, 0, 1, 0x9A, 0x08,
                        9, 2, 101,  10,   52, 11, 1,    0x9A, 0x01, 12, 2, 0, 1, 76,   2};
    Stats s;
    ASSERT_TRUE(s.load(then));
    EXPECT_EQ(s.size(), 8u);
    EXPECT_EQ(s.get(st::mined(world::block_of(proto::gen::block::kJukebox))), 7);
    EXPECT_EQ(s.get(st::crafted(proto::gen::item::kChest)), 8);
    EXPECT_EQ(s.get(st::dropped(proto::gen::item::kDiamondSword)), 9);
    EXPECT_EQ(s.get(st::killed(proto::gen::entity_type::kPig)), 10);
    EXPECT_EQ(s.get(st::killed(proto::gen::entity_type::kZombie)), 11);
    EXPECT_EQ(s.get(st::killed_by(proto::gen::entity_type::kZombie)), 12);
    EXPECT_EQ(s.get(gen::kLeaveGame), 1);
    EXPECT_EQ(s.get(gen::kInteractWithSmithingTable), 2);
    // ...and are written as this version has them.
    Stats again;
    ASSERT_TRUE(again.load(kept(s)));
    EXPECT_EQ(kept(again), kept(s));
    EXPECT_EQ(again.get(st::mined(world::block_of(proto::gen::block::kJukebox))), 7);
}

TEST(Stats, WhatIsNoFileOfTheirsIsRefusedAndChangesNothing) {
    Stats s;
    s.set(st::mined(3), 4);
    const Bytes good = {1, 1, 0, 9, 0, 0, 0, 0, 0, 0, 0, 1, 77, 5};  // a block of the first kind, and the last custom one
    const auto refused = [&](const Bytes& bytes) {
        const bool read = s.load(bytes);
        EXPECT_EQ(s.get(st::mined(3)), 4);
        EXPECT_EQ(s.size(), 1u);
        return !read;
    };
    for (usize n = 1; n < good.size(); ++n) EXPECT_TRUE(refused({good.begin(), good.begin() + static_cast<isize>(n)})) << n;
    const auto with = [&](usize at, Bytes instead) {
        Bytes out(good.begin(), good.begin() + static_cast<isize>(at));
        out.insert(out.end(), instead.begin(), instead.end());
        out.insert(out.end(), good.begin() + static_cast<isize>(at) + 1, good.end());
        return out;
    };
    EXPECT_TRUE(refused(with(0, {0}))) << "no version";
    EXPECT_TRUE(refused(with(0, {3}))) << "a version that is to come";
    EXPECT_TRUE(refused(with(0, {2, 0x7F, 0xFF}))) << "...of the game";
    EXPECT_TRUE(refused(with(0, {2, 0, 0}))) << "...and one there never was";
    EXPECT_TRUE(refused(with(13, {5, 0}))) << "something behind the last";
    EXPECT_TRUE(refused(with(12, {78}))) << "a custom statistic there is none of";
    EXPECT_TRUE(refused(with(2, {0x9F, 0x0A}))) << "a block there is none of: 1311";
    EXPECT_TRUE(refused(with(2, {0xFF, 0xFF, 0xFF, 0xFF, 0x0F}))) << "...nor of this one";
    EXPECT_TRUE(refused(with(1, {0xA0, 0x0A}))) << "more blocks than there are: 1312";
    EXPECT_TRUE(refused(with(1, {0xFF, 0xFF, 0xFF, 0xFF, 0x0F})));
    EXPECT_TRUE(refused(with(3, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F}))) << "a number of six bytes";
    // Two of a kind, the second past the last.
    EXPECT_TRUE(refused({1, 0, 0, 0, 0, 0, 0, 0, 0, 2, 77, 5, 0, 5}));
    ASSERT_TRUE(s.load(good));
    EXPECT_EQ(s.get(st::mined(0)), 9);
    EXPECT_EQ(s.get(gen::kInteractWithSmithingTable), 5);
}

TEST(Stats, AllThereAreFitAFileAndAPacket) {
    Stats s;
    const std::vector<st::Id> all = all_of_them();
    for (const st::Id id : all) s.set(id, static_cast<i32>(id) - 70000);
    EXPECT_EQ(s.size(), all.size());
    Stats back;
    ASSERT_TRUE(back.load(kept(s)));
    for (const st::Id id : all) ASSERT_EQ(back.get(id), static_cast<i32>(id) - 70000);
    std::vector<cb::AwardStats::Count> told;
    back.take_changed(told);
    ASSERT_EQ(told.size(), all.size());
    const cb::AwardStats packet{told};
    std::vector<u8> buf(packet.bound() + base::ByteBuf::kSlack);
    const u8* end = packet.encode(buf.data());
    ASSERT_LE(static_cast<usize>(end - buf.data()), packet.bound());
}

// ---------------------------------------------------------------------------- by what a way is counted

TEST(Stats, AWayIsCountedInHundredthsOfABlock) {
    EXPECT_EQ(st::centimetres(0.0), 0);
    EXPECT_EQ(st::centimetres(0.0049 * 0.0049), 0);
    EXPECT_EQ(st::centimetres(0.0051 * 0.0051), 1);
    EXPECT_EQ(st::centimetres(9.0), 300);
    EXPECT_EQ(st::centimetres(3.0 * 3.0 + 4.0 * 4.0), 500);
    EXPECT_EQ(st::centimetres(1e30), kMost);  // Math.round(float) ends where an int does

    EXPECT_EQ(st::hundredths(0.0), 0);
    EXPECT_EQ(st::hundredths(1.17), 117);
    EXPECT_EQ(st::hundredths(0.125), 13);  // a half goes up
    EXPECT_EQ(st::hundredths(-0.125), -12);
    EXPECT_EQ(st::hundredths(23.456), 2346);
    // (int) of a long that is none: forty million blocks up.
    EXPECT_EQ(st::hundredths(4.0e7), static_cast<i32>(4000000000 - 4294967296));
    EXPECT_EQ(st::hundredths(1e300), -1);
    EXPECT_EQ(st::hundredths(-1e300), 0);
    EXPECT_EQ(st::hundredths(std::numeric_limits<double>::infinity()), -1);
    EXPECT_EQ(st::hundredths(std::numeric_limits<double>::quiet_NaN()), 0);
}

// ServerPlayer.checkRidingStatistics asks for the class: by the jar's classes, whose names say which they are.
TEST(Stats, WhatARideCountsForIsWhatIsRidden) {
    const auto expected = [](std::string_view name) -> u32 {
        const auto one_of = [name](std::initializer_list<std::string_view> of) {
            return std::find(of.begin(), of.end(), name) != of.end();
        };
        if (name.ends_with("minecart")) return gen::kMinecartOneCm;
        if (name.ends_with("_boat") || name.ends_with("_raft")) return gen::kBoatOneCm;
        if (name == "pig") return gen::kPigOneCm;
        if (one_of({"horse", "donkey", "mule", "llama", "trader_llama", "skeleton_horse", "zombie_horse", "camel", "camel_husk"}))
            return gen::kHorseOneCm;
        if (name == "strider") return gen::kStriderOneCm;
        if (name == "happy_ghast") return gen::kHappyGhastOneCm;
        if (one_of({"nautilus", "zombie_nautilus"})) return gen::kNautilusOneCm;
        return gen::kCustomCount;
    };
    u32 counted = 0;
    for (u32 type = 0; type < entity_type::kCount; ++type) {
        std::string_view name = entity_type::kNames[type];
        if (const usize colon = name.find(':'); colon != name.npos) name.remove_prefix(colon + 1);
        EXPECT_EQ(st::ridden(type), expected(name)) << name;
        counted += st::ridden(type) != gen::kCustomCount;
    }
    EXPECT_EQ(counted, 43u);
}
