// SPDX-License-Identifier: GPL-3.0-or-later
// The table of dimensions (server/dimensions.hpp), what the server has one of and a game needs at
// once (server/shared.hpp), and a game's copy of the roster (server/everyone.hpp).
#include <gtest/gtest.h>

#include <algorithm>
#include <thread>

#include "server/dimensions.hpp"
#include "server/everyone.hpp"
#include "server/setting.hpp"
#include "server/shared.hpp"
#include "worldgen/random.hpp"

using namespace server;

namespace {

// What vanilla's three levels are, in the order it makes and ticks them (MinecraftServer.createLevels).
TEST(Dimensions, TheTable) {
    ASSERT_EQ(kDimensionCount, 3u);
    EXPECT_EQ(kDimensions[0].name, "minecraft:overworld");
    EXPECT_EQ(kDimensions[1].name, "minecraft:the_nether");
    EXPECT_EQ(kDimensions[2].name, "minecraft:the_end");
    EXPECT_EQ(kDimensions[kOverworldDimension].type, proto::reg::dimension_type::kOverworld);
    EXPECT_EQ(kDimensions[1].type, proto::reg::dimension_type::kTheNether);
    EXPECT_EQ(kDimensions[kEndDimension].type, proto::reg::dimension_type::kTheEnd);
    for (u32 d = 0; d < kDimensionCount; ++d) {
        EXPECT_EQ(dimension_named(kDimensions[d].name), d);
        EXPECT_EQ(dimension_of(owner_of_dimension(d)), d);
        EXPECT_LE(std::string_view(kDimensions[d].thread).size(), 15u) << kDimensions[d].thread;  // (base::set_thread_name)
        // (Its directory is the name without its namespace, as vanilla's is.)
        EXPECT_EQ(std::string("minecraft:") + std::string(kDimensions[d].path), kDimensions[d].name);
    }
    EXPECT_EQ(dimension_named("minecraft:overworld_caves"), kDimensionCount);
    EXPECT_EQ(kOwners, 4u);  // the hub, and a game each
}

// Level.canHaveWeather: a sky, no ceiling, and not the end - of vanilla's three, the overworld.
TEST(Dimensions, OnlyTheOverworldHasWeather) {
    EXPECT_TRUE(can_have_weather(0));
    EXPECT_FALSE(can_have_weather(1));  // a ceiling, and no sky's light
    EXPECT_FALSE(can_have_weather(2));  // a sky's light and no ceiling: the end all the same
    EXPECT_EQ(weather_owner(), kOverworldDimension);
    EXPECT_EQ(weathers(), 1u);
}

// EnvironmentAttributes.PIGLINS_ZOMBIFY ("gameplay/piglins_zombify"): everywhere, but where a type says no - the nether's does.
TEST(Dimensions, OnlyTheNetherKeepsAHoglinAsItIs) {
    EXPECT_TRUE(type_of(kDimensions[0]).piglins_zombify);
    EXPECT_FALSE(type_of(kDimensions[1]).piglins_zombify);
    EXPECT_TRUE(type_of(kDimensions[kEndDimension]).piglins_zombify);
}

// EnvironmentAttributes.NETHER_PORTAL_SPAWNS_PIGLINS ("gameplay/nether_portal_spawns_piglin"): nowhere, but where a type says
// so - the overworld's does.
TEST(Dimensions, APortalLetsPiglinsOutInTheOverworldAlone) {
    EXPECT_TRUE(type_of(kDimensions[0]).nether_portal_spawns_piglins);
    EXPECT_FALSE(type_of(kDimensions[1]).nether_portal_spawns_piglins);
    EXPECT_FALSE(type_of(kDimensions[kEndDimension]).nether_portal_spawns_piglins);
}

// DimensionType.defaultClock: the overworld's clock is the overworld's game's, the end's the end's -
// and the nether, which has none, owns none.
TEST(Dimensions, AClockIsTheGamesWhoseDefaultItIs) {
    EXPECT_EQ(clock_owner(find_clock("minecraft:overworld")), 0u);
    EXPECT_EQ(clock_owner(find_clock("minecraft:the_end")), 2u);
    EXPECT_EQ(default_clock(kDimensions[1].type), ~0u);
    for (u32 clock = 0; clock < clock_count(); ++clock) EXPECT_NE(clock_owner(clock), 1u);
}

// ---------------------------------------------------------------------------- server::Shared

// RandomSequences.get: a sequence begins from the world's seed and its name, and goes on from
// where it was left; the maps' numbers begin behind the last the world gave out.
TEST(Shared, SequencesAndMapsAreKeptWhereTheyWereLeft) {
    WorldKept kept;
    kept.sequences.push_back({"minecraft:chests/kept", 11, 22});
    kept.last_map = 4;
    kept.map_starts.push_back({"minecraft:village", 3, -2});
    Shared shared(1234, kept);
    {
        Shared::Held held(shared);
        const RandomSequence& was = held.sequence("minecraft:chests/kept");
        EXPECT_EQ(was.lo, 11u);
        EXPECT_EQ(was.hi, 22u);
        const worldgen::Seed128 fresh = worldgen::sequence_seed(1234, "minecraft:chests/new");
        EXPECT_EQ(held.peek_sequence("minecraft:chests/new").lo, fresh.lo);  // (looked at: not begun)
        Shared::Held again(shared);  // what holds it calls what holds it: one thread may take it twice
        RandomSequence& made = again.sequence("minecraft:chests/new");
        EXPECT_EQ(made.lo, fresh.lo);
        EXPECT_EQ(made.hi, fresh.hi);
        made.lo = 5, made.hi = 6;
        EXPECT_EQ(held.next_map(), 5u);
        EXPECT_EQ(held.last_map(), 5);
        held.map_starts().push_back({"minecraft:mansion", 9, 9});
    }
    WorldKept out;
    out.time.game_time = 77;  // (not Shared's: left as it is)
    shared.copy_to(out);
    EXPECT_EQ(out.time.game_time, 77);
    ASSERT_EQ(out.sequences.size(), 2u);
    EXPECT_EQ(out.sequences[1].name, "minecraft:chests/new");
    EXPECT_EQ(out.sequences[1].lo, 5u);
    EXPECT_EQ(out.last_map, 5);
    ASSERT_EQ(out.map_starts.size(), 2u);
    EXPECT_EQ(out.map_starts[1].structure, "minecraft:mansion");
}

// A table that is run as it is written holds nothing while it runs: it takes its sequence out. Whoever wants the same one
// meanwhile draws from another, and no two of them from one; with one at a time it is the one sequence vanilla has.
TEST(Shared, ASequenceThatIsOutIsNobodyElses) {
    Shared shared(1234, WorldKept{});
    const char* const name = "minecraft:chests/new";
    const worldgen::Seed128 fresh = worldgen::sequence_seed(1234, name);
    const auto take = [&] { return Shared::Held(shared).take_out(name); };
    const auto put = [&](const Shared::Taken& t) { Shared::Held(shared).put_back(t); };
    const auto now = [&] { return Shared::Held(shared).peek_sequence(name); };
    Shared::Taken a = take();
    EXPECT_EQ(a.its.name, name);
    EXPECT_EQ(a.its.lo, fresh.lo);
    EXPECT_EQ(a.its.hi, fresh.hi);
    std::vector<u64> all{a.its.lo};
    std::vector<Shared::Taken> others;
    for (int i = 0; i < 5; ++i) {  // (five more, as if there were as many dimensions)
        others.push_back(take());
        EXPECT_EQ(std::count(all.begin(), all.end(), others.back().its.lo), 0);
        all.push_back(others.back().its.lo);
    }
    for (const Shared::Taken& other : others) put(other);
    a.its.lo = 7, a.its.hi = 8;
    put(a);
    EXPECT_EQ(now().lo, 7u);
    EXPECT_EQ(now().hi, 8u);
    EXPECT_EQ(take().its.lo, 7u);
    // One that was begun anew while it was out stays as it was begun.
    put(a);
    const Shared::Taken out = take();
    Shared::Held(shared).reset_sequence(name);
    put(out);
    EXPECT_EQ(now().lo, fresh.lo);
    const Shared::Taken gone = take();
    EXPECT_EQ(Shared::Held(shared).clear_sequences(), 1u);
    put(gone);
    EXPECT_TRUE(Shared::Held(shared).sequences().empty());
}

// The last number is asked for by whoever wants to know whether one was ever given out: without holding what is shared.
// Behind the last there is comes no other - vanilla's count would go on below nought, and there is no such map.
TEST(Shared, TheLastMapsNumberIsReadWithoutHoldingIt) {
    WorldKept kept;
    EXPECT_EQ(Shared(0, kept).last_map(), -1);  // (none yet: no number names a map)
    kept.last_map = INT32_MAX - 1;
    Shared shared(0, kept);
    EXPECT_EQ(shared.last_map(), INT32_MAX - 1);
    EXPECT_EQ(Shared::Held(shared).next_map(), static_cast<u32>(INT32_MAX));
    EXPECT_EQ(shared.last_map(), INT32_MAX);
    EXPECT_EQ(Shared::Held(shared).next_map(), static_cast<u32>(INT32_MAX));
    EXPECT_EQ(shared.last_map(), INT32_MAX);
    WorldKept out;
    shared.copy_to(out);
    EXPECT_EQ(out.last_map, INT32_MAX);
}

// Two games that make maps in the same tick take their numbers in either order - and no number twice.
TEST(Shared, NoTwoThreadsTakeOneNumber) {
    Shared shared(0, WorldKept{});
    constexpr u32 kEach = 20000;
    std::vector<u32> a, b;
    const auto take = [&](std::vector<u32>& out) {
        for (u32 i = 0; i < kEach; ++i) out.push_back(Shared::Held(shared).next_map());
    };
    std::thread other(take, std::ref(b));
    take(a);
    other.join();
    std::vector<bool> seen(2 * kEach, false);
    for (const std::vector<u32>* of : {&a, &b}) {
        for (const u32 id : *of) {
            ASSERT_LT(id, 2 * kEach);
            EXPECT_FALSE(seen[id]) << id;
            seen[id] = true;
        }
    }
    EXPECT_EQ(Shared::Held(shared).last_map(), static_cast<i32>(2 * kEach - 1));
}

// ---------------------------------------------------------------------------- a game's copy of the roster

RosterWord word(RosterWord::What what, u32 seat, Uuid uuid, u8 mode = 0, u32 latency = 0) {
    RosterWord w{};
    w.what = what, w.seat = seat, w.mode = mode, w.latency_ms = latency;
    w.uuid_hi = uuid.hi, w.uuid_lo = uuid.lo;
    return w;
}

TEST(Roster, ARowIsKeptAsTheHubSaysIt) {
    Roster roster(4);
    const Uuid alice{1, 1}, bob{2, 2};
    const std::string tail = "alicePROFILE";
    RosterWord arrived = word(RosterWord::kArrived, 2, alice, 1, 40);
    arrived.dimension = 1;
    arrived.seen_credits = 1;
    arrived.name_len = 5;
    const Roster::Row* row = roster.hear(arrived, {reinterpret_cast<const u8*>(tail.data()), tail.size()});
    ASSERT_TRUE(row);
    EXPECT_EQ(row->name, "alice");
    EXPECT_EQ(std::string(row->profile.begin(), row->profile.end()), "PROFILE");
    EXPECT_EQ(row->dimension, 1);
    EXPECT_EQ(row->mode, 1);
    EXPECT_EQ(row->latency_ms, 40u);
    EXPECT_TRUE(row->seen_credits);
    EXPECT_EQ(roster.count(), 1u);
    // A word of a seat there is none of, of a seat nobody has, or of another's profile: nobody's.
    EXPECT_FALSE(roster.hear(word(RosterWord::kMode, 9, alice, 3), {}));
    EXPECT_FALSE(roster.hear(word(RosterWord::kMode, 1, alice, 3), {}));
    EXPECT_FALSE(roster.hear(word(RosterWord::kMode, 2, bob, 3), {}));
    EXPECT_FALSE(roster.hear(word(RosterWord::kGone, 2, bob), {}));
    arrived.name_len = 99;  // (a name longer than what came)
    EXPECT_FALSE(roster.hear(arrived, {reinterpret_cast<const u8*>(tail.data()), tail.size()}));
    ASSERT_TRUE(roster.hear(word(RosterWord::kMode, 2, alice, 3), {}));
    ASSERT_TRUE(roster.hear(word(RosterWord::kLatency, 2, alice, 0, 75), {}));
    // It goes to another dimension, and is put at the end of the list of who is online anew: the row follows,
    // and is nobody else's to change.
    RosterWord moved = word(RosterWord::kMoved, 2, alice);
    moved.dimension = 2;
    ASSERT_TRUE(roster.hear(moved, {}));
    RosterWord listed = word(RosterWord::kListed, 2, alice);
    listed.listed_ns = 77;
    ASSERT_TRUE(roster.hear(listed, {}));
    // Its chat session, for whoever joins later: it stays with the row wherever it goes, until there is another - or none.
    const std::vector<u8> session{1, 2, 3};
    EXPECT_TRUE(roster.row(2)->chat_session.empty());
    EXPECT_EQ(roster.seat_of(alice), 2u);
    EXPECT_EQ(roster.seat_of(bob), ~0u);
    ASSERT_TRUE(roster.hear(word(RosterWord::kChatSession, 2, alice), session));
    EXPECT_FALSE(roster.hear(word(RosterWord::kChatSession, 2, bob), {}));
    ASSERT_TRUE(roster.hear(moved, {}));
    EXPECT_EQ(roster.row(2)->chat_session, session);
    EXPECT_FALSE(roster.hear(word(RosterWord::kMoved, 2, bob), {}));
    EXPECT_FALSE(roster.hear(word(RosterWord::kListed, 2, bob), {}));
    u32 seen = 0;
    roster.each([&](const Roster::Row& r) {
        ++seen;
        EXPECT_EQ(r.mode, 3);
        EXPECT_EQ(r.latency_ms, 75u);
        EXPECT_EQ(r.name, "alice");
        EXPECT_EQ(r.dimension, 2);
        EXPECT_EQ(r.listed_ns, 77u);
        EXPECT_TRUE(r.seen_credits);  // (no word but the first says it)
    });
    EXPECT_EQ(seen, 1u);
    const Roster::Row* gone = roster.hear(word(RosterWord::kGone, 2, alice), {});
    ASSERT_TRUE(gone);
    EXPECT_EQ(gone->uuid, alice);  // (as it was: whom its players are told is gone)
    EXPECT_EQ(roster.count(), 0u);
    roster.each([&](const Roster::Row&) { ADD_FAILURE(); });
    // Who comes to a seat has no session of somebody's before.
    arrived.name_len = 5;
    ASSERT_TRUE(roster.hear(arrived, {reinterpret_cast<const u8*>(tail.data()), tail.size()}));
    EXPECT_TRUE(roster.row(2)->chat_session.empty());
}

// What was said to everybody is kept for who was on the way: a thousand of them at the most, and a megabyte - whatever is over
// that goes, the oldest first, and its memory.
TEST(SaidLog, IsAsLongAsWhatCanBeOnItsWay) {
    struct Word {
        u32 n = 0;
        std::vector<u8> bytes;
    };
    SaidLog<Word> log;
    const auto kept = [&](u32 first, u32 last) {
        std::vector<u32> out;
        log.each(first, last, [&](const Word& w, u32 number) {
            EXPECT_EQ(w.n, number);
            out.push_back(number);
        });
        return out;
    };
    EXPECT_TRUE(kept(0, 100).empty());
    u32 number = 0xFFFFFFF0u;  // (a count may run over)
    const auto put = [&](usize bytes) {
        ++number;
        log.put(number, {number, std::vector<u8>(bytes, 1)});
    };
    for (u32 i = 0; i < 20; ++i) put(10);
    EXPECT_EQ(kept(number - 2, number), (std::vector<u32>{number - 2, number - 1, number}));
    EXPECT_EQ(kept(number - 2, number - 1), (std::vector<u32>{number - 2, number - 1}));
    EXPECT_EQ(kept(number - 500, number + 7).size(), 20u);
    for (u32 i = 0; i < 3000; ++i) put(10);
    EXPECT_EQ(log.count(), 1024u);
    EXPECT_EQ(kept(number - 5000, number).front(), number - 1023);
    for (u32 i = 0; i < 300; ++i) put(6000);
    EXPECT_EQ(log.count(), (1u << 20) / 6000);
    EXPECT_EQ(kept(number - 5000, number).size(), (1u << 20) / 6000);
    put(3u << 20);  // (one is kept whatever it is: it was said a moment ago)
    EXPECT_EQ(kept(number - 5000, number), std::vector<u32>{number});
    put(1);
    EXPECT_EQ(kept(number - 5000, number), std::vector<u32>{number});
}

// A change of this game's own that is still on its way: what its owner says of that clock is not
// taken meanwhile (Game::hear_clocks).
TEST(Unheard, WhatIsOnTheWay) {
    Unheard unheard;
    EXPECT_FALSE(unheard.on_the_way(Setting::kClock, 0, 1));
    unheard.changed(Setting::kClock, 0, 1);
    EXPECT_TRUE(unheard.on_the_way(Setting::kClock, 0, 1));
    EXPECT_FALSE(unheard.on_the_way(Setting::kClock, 0, 0));
    EXPECT_FALSE(unheard.heard(Setting::kClock, 0, 1, true));  // its own, come back
    EXPECT_FALSE(unheard.on_the_way(Setting::kClock, 0, 1));
}

}  // namespace
