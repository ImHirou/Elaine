// SPDX-License-Identifier: GPL-3.0-or-later
// The table of dimensions (server/dimensions.hpp), what the server has one of and a game needs at
// once (server/shared.hpp), and a game's copy of the roster (server/everyone.hpp).
#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <thread>

#include "base/live.hpp"
#include "server/dimensions.hpp"
#include "server/everyone.hpp"
#include "server/setting.hpp"
#include "server/shared.hpp"
#include "worldgen/random.hpp"

using namespace server;

namespace {

// What vanilla's three levels are, in the order it makes and ticks them (MinecraftServer.createLevels).
TEST(Dimensions, TheTable) {
    ASSERT_EQ(dimension_count(), 3u);
    ASSERT_EQ(kDimensions.size(), 3u);
    EXPECT_EQ(kDimensions[0].name, "minecraft:overworld");
    EXPECT_EQ(kDimensions[1].name, "minecraft:the_nether");
    EXPECT_EQ(kDimensions[2].name, "minecraft:the_end");
    EXPECT_EQ(kDimensions[kOverworldDimension].type, proto::reg::dimension_type::kOverworld);
    EXPECT_EQ(kDimensions[1].type, proto::reg::dimension_type::kTheNether);
    EXPECT_EQ(kDimensions[kEndDimension].type, proto::reg::dimension_type::kTheEnd);
    for (u32 d = 0; d < dimension_count(); ++d) {
        EXPECT_EQ(dimension_named(kDimensions[d].name), d);
        EXPECT_EQ(dimension_of(owner_of_dimension(d)), d);
        EXPECT_LE(std::string_view(kDimensions[d].thread).size(), 15u) << kDimensions[d].thread;  // (base::set_thread_name)
        // (Its directory is its namespace, and in that its name, as vanilla's is.)
        EXPECT_EQ(kDimensions[d].path, "minecraft/" + std::string(kDimensions[d].name.substr(10)));
        // ...and its number in a file is its index.
        EXPECT_EQ(dimension_in_file(d), d);
        EXPECT_EQ(dimension_from_file(d), d);
    }
    EXPECT_EQ(dimension_named("minecraft:overworld_caves"), kNoDimension);
    EXPECT_EQ(dimension_from_file(3), kNoDimension);
    EXPECT_EQ(owner_count(), 4u);  // the hub, and a game each
}

namespace {

// The program's three, and those of data packs behind them.
std::vector<DimensionRow> with(std::initializer_list<std::string_view> added) {
    std::vector<DimensionRow> rows(kDimensions.begin(), kDimensions.begin() + 3);
    for (const std::string_view name : added) {
        DimensionRow& row = rows.emplace_back(kOwnDimensions[0]);
        row.name = name, row.generator = DimensionRow::kFlat, row.type = proto::reg::dimension_type::kOverworldCaves;
    }
    return rows;
}

// What the threads of all games are called: each otherwise.
std::set<std::string> listed_names() {
    std::set<std::string> out;
    for (const u32 d : DimensionSet()) {
        EXPECT_LE(std::string_view(kDimensions[d].thread).size(), 15u) << kDimensions[d].thread;
        out.insert(kDimensions[d].thread);
    }
    return out;
}

}  // namespace

// A world whose packs have brought four dimensions, of which one is gone: those that are there stand behind the three without a
// gap, the one that is gone behind them all, and each has in every file the number that the world gave it.
TEST(Dimensions, WhatPacksBringAndWhatIsGone) {
    const std::vector<std::string> kept = {"a:first", "a:gone", "b:deep/down", "a:second_of_them"};
    base::LiveTables tables;
    base::LiveRows made;
    std::string err;
    ASSERT_TRUE(lay_dimensions(with({"a:first", "b:deep/down", "a:second_of_them"}), kept, made, err)) << err;
    tables.apply(made.patches());
    ASSERT_EQ(dimension_count(), 6u);
    ASSERT_EQ(kDimensions.size(), 7u);
    EXPECT_EQ(kDimensions[0].generator, DimensionRow::kWorld);
    EXPECT_EQ(kDimensions[4].name, "b:deep/down");
    EXPECT_EQ(kDimensions[4].path, "b/deep/down");
    EXPECT_EQ(kDimensions[4].generator, DimensionRow::kFlat);
    EXPECT_EQ(std::string_view(kDimensions[4].thread), "tick-deep/down");
    EXPECT_EQ(std::string_view(kDimensions[5].thread), "tick-second_o~5");
    EXPECT_EQ(std::string_view(kDimensions[1].thread), "tick-the_nether");
    EXPECT_EQ(kDimensions[6].name, "a:gone");
    // By name all of them are found, and of a set those that are there.
    const DimensionSet there;
    EXPECT_EQ(dimension_named("a:gone"), 6u);
    EXPECT_EQ(there.named("a:gone"), kNoDimension);
    EXPECT_EQ(there.named("a:second_of_them"), 5u);
    EXPECT_FALSE(there.has(6));
    EXPECT_EQ(there.count(), 6u);
    EXPECT_EQ(there.owners(), 0b1111111u);
    EXPECT_EQ(owner_count(), 7u);
    // The numbers of the files are those of the names, whatever stands where.
    const u8 in_file[] = {0, 1, 2, 3, 5, 6, 4};
    for (u32 d = 0; d < kDimensions.size(); ++d) {
        EXPECT_EQ(dimension_in_file(d), in_file[d]) << d;
        EXPECT_EQ(dimension_from_file(in_file[d]), d);
    }
    EXPECT_EQ(dimension_from_file(7), kNoDimension);
    EXPECT_EQ(dimension_from_file(255), kNoDimension);
    // (An overworld of a type that has a sky is one that has weather.)
    EXPECT_TRUE(can_have_weather(kOverworldDimension));
    tables.undo();
    EXPECT_EQ(dimension_count(), 3u);
    EXPECT_EQ(kDimensions.size(), 3u);
}

// The folder of x:a/b lies in that of x:a, beside its regions, its points of interest and what is being written of them: whatever
// a dimension is called, its folder is in no file's place.
TEST(Dimensions, NoFolderIsCalledAsAFileOfAnothers) {
    const std::pair<const char*, const char*> all[] = {{"a:x", "a/x"},
                                                       {"a:x/y", "a/x/y"},
                                                       {"a:x/r.0.0.rgn", "a/x/r.0.0.rgn~"},
                                                       {"a:x/r.-1.2.rgn/y", "a/x/r.-1.2.rgn~/y"},
                                                       {"a:x/poi.bin", "a/x/poi.bin~"},
                                                       {"a:x/raids.bin.12.tmp", "a/x/raids.bin.12.tmp~"},
                                                       {"a:...", "a/...~"},
                                                       {"b.c:v1.2/y_z-", "b.c~/v1.2~/y_z-"}};
    std::vector<std::string> names;
    std::vector<DimensionRow> rows = with({});
    for (const auto& [name, folder] : all) names.emplace_back(name), rows.emplace_back(kOwnDimensions[0]).name = name;
    base::LiveTables tables;
    base::LiveRows made;
    std::string err;
    ASSERT_TRUE(lay_dimensions(std::move(rows), names, made, err)) << err;
    tables.apply(made.patches());
    ASSERT_EQ(dimension_count(), 3 + std::size(all));
    for (u32 i = 0; i < std::size(all); ++i) EXPECT_EQ(kDimensions[3 + i].path, all[i].second) << all[i].first;
}

// Of two whose threads would be called the same each has its number; one that no folder can be called, and more than there may
// be, are refused.
TEST(Dimensions, WhatTheTableRefuses) {
    const auto why = [](std::vector<DimensionRow> rows, const std::vector<std::string>& kept) {
        base::LiveRows made;
        std::string err;
        return lay_dimensions(std::move(rows), kept, made, err) ? "none" : err;
    };
    for (const char* name : {"a:../../etc", "a:x/../y", "a:", "a:x//y", "a:/x", "a:x/", ".:x", "a:."})
        EXPECT_NE(why(with({name}), {name}).find("there is no folder of that name"), std::string::npos) << name;
    for (const std::string& name :
         {"a:" + std::string(201, 'x'), "a:" + std::string(1000, '/')})  // (what no system has a name for)
        EXPECT_NE(why(with({name}), {name}).find("there is no folder of that name"), std::string::npos) << name;
    for (const std::string& name : {std::string("a:x.bin"), "a:" + std::string(200, 'x'), std::string("a:x/y.z")})
        EXPECT_EQ(why(with({name}), {name}), "none") << name;
    // (One that is gone may be called anything: a world goes on that knows a name which this server has no folder for.)
    EXPECT_EQ(why(with({}), {"a:../x"}), "none");
    std::vector<std::string> many;
    for (u32 i = 0; i < kMostDimensions - 3; ++i) many.push_back("a:arena_number_" + std::to_string(i));
    const auto rows_of = [](const std::vector<std::string>& names) {
        std::vector<DimensionRow> rows = with({});
        for (const std::string& name : names) rows.emplace_back(kOwnDimensions[0]).name = name;
        return rows;
    };
    {
        base::LiveTables tables;
        base::LiveRows made;
        std::string err;
        ASSERT_TRUE(lay_dimensions(rows_of(many), many, made, err)) << err;
        tables.apply(made.patches());
        EXPECT_EQ(dimension_count(), kMostDimensions);
        EXPECT_EQ(DimensionSet().bits(), 0x7FFFFFFFu);
        EXPECT_EQ(DimensionSet().owners(), 0xFFFFFFFFu);
        EXPECT_EQ(listed_names().size(), usize{kMostDimensions});
    }
    many.push_back("a:one_too_many");
    EXPECT_NE(why(rows_of(many), many).find("runs no more than 31"), std::string::npos);
    for (u32 i = 0; i < 300; ++i) many.push_back("b:" + std::to_string(i));
    EXPECT_NE(why(with({}), many).find("no more than 247 apart"), std::string::npos);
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
