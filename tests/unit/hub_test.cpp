// SPDX-License-Identifier: GPL-3.0-or-later
// The hub (server/hub.hpp) with games that the test plays, and the reactor's ports (net/reactor.hpp)
// with a connection that is a socket of the test's own: who is told what, in which order, when a
// connection is handed from one owner to the next - and how a server that stands begins its loops.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "cfb8_ref.hpp"
#include "net/reactor.hpp"
#include "server/everyone.hpp"
#include "server/hub.hpp"
#include "server/login/prelogin.hpp"
#include "server/mail.hpp"
#include "server/note.hpp"
#include "server/save/files.hpp"
#include "server/save/player_data.hpp"
#include "server/save/world_info.hpp"
#include "server/setting.hpp"
#include "server/shared.hpp"
#include "server/travel.hpp"
#include "temp_dir.hpp"

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace server;

namespace {

struct Got {
    MailKind kind;
    std::vector<u8> bytes;
    std::unique_ptr<Parcel> parcel;
};

std::vector<Got> read_mail(Mail::Box& box, u32 before = Mail::kEverything) {
    std::vector<Got> out;
    box.read(kHub, before, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
        out.push_back({kind, std::vector<u8>(bytes.begin(), bytes.end()), std::move(parcel)});
    });
    return out;
}

template <class T>
std::vector<u8> setting(Setting which, u32 from, const T& value, Uuid key = {}, std::string_view tail = {}) {
    SetHeader h{};
    h.setting = which;
    h.from = static_cast<u8>(from);
    h.key_hi = key.hi, h.key_lo = key.lo;
    std::vector<u8> out(sizeof h + sizeof value + tail.size());
    std::memcpy(out.data(), &h, sizeof h);
    std::memcpy(out.data() + sizeof h, &value, sizeof value);
    if (!tail.empty()) std::memcpy(out.data() + sizeof h + sizeof value, tail.data(), tail.size());
    return out;
}

// What a game hears of a setting that is a number.
struct Word {
    Setting setting;
    u32 from;
    i64 value;
};
std::vector<Word> words(std::vector<Got>& got) {
    std::vector<Word> out;
    for (const Got& g : got) {
        if (g.kind != MailKind::kSet || g.bytes.size() != sizeof(SetHeader) + sizeof(i64)) continue;
        SetHeader h;
        i64 value;
        std::memcpy(&h, g.bytes.data(), sizeof h);
        std::memcpy(&value, g.bytes.data() + sizeof h, sizeof value);
        out.push_back({h.setting, h.from, value});
    }
    return out;
}

Pace standing() {
    Pace pace{};
    pace.frozen = 1;
    pace.told = Pace::kState;
    return pace;
}

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// A hub and two games, which are the test's: it mails as they would, and reads what they are mailed.
struct Rig {
    TempDir tmp;
    Settings s;
    WorldInfo info;
    std::vector<std::unique_ptr<net::Reactor>> reactors;  // none
    Mail mail{3};
    std::atomic<u32> online{0};
    base::Workers io{1, &mail.bell(kHub), "hub-io"};  // the hub's port of the workers: here a pool of its own
    Shared shared{0, info.kept};
    std::unique_ptr<Hub> hub;
    Mail::Box& one = mail.box(1);
    Mail::Box& two = mail.box(2);

    explicit Rig(bool kept = false, bool asked = false) {
        s.ops_file = tmp.path + "/ops.json";
        s.tick_on_ping = asked;
        if (kept) info.dir = tmp.path;
        hub = std::make_unique<Hub>(s, reactors, mail, online, nullptr, info, io, shared, std::vector<Op>{});
    }
    void pass(u64 now = 1) {
        one.flush();
        two.flush();
        hub->pass(now);
    }
};

}  // namespace

// ---------------------------------------------------------------------------- what the server is set to

TEST(Hub, ASettingGoesToEveryGameInTheOrderTheHubHeardIt) {
    Rig rig;
    rig.two.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 2, i64{1}));
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{3}));
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kRandomTickSpeed, 1, i64{0}));
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        std::vector<Got> got = read_mail(*game);
        const std::vector<Word> heard = words(got);
        ASSERT_EQ(heard.size(), 3u);
        // (One pass reads game 1's mail, then game 2's: that is the order, for every game.)
        EXPECT_EQ(heard[0].setting, Setting::kDifficulty);
        EXPECT_EQ(heard[0].from, 1u);
        EXPECT_EQ(heard[0].value, 3);
        EXPECT_EQ(heard[1].setting, Setting::kRandomTickSpeed);
        EXPECT_EQ(heard[1].from, 1u);
        EXPECT_EQ(heard[2].setting, Setting::kDifficulty);
        EXPECT_EQ(heard[2].from, 2u);
        EXPECT_EQ(heard[2].value, 1);
    }
}

// The hub says who changed it, whatever the sender wrote.
TEST(Hub, TheHubSaysWhoseChangeItIs) {
    Rig rig;
    rig.two.send(kHub, MailKind::kSet, setting(Setting::kIdleTimeout, 1 /* not so */, i64{5}));
    rig.pass();
    std::vector<Got> got = read_mail(rig.one);
    const std::vector<Word> heard = words(got);
    ASSERT_EQ(heard.size(), 1u);
    EXPECT_EQ(heard[0].from, 2u);
}

TEST(Hub, AnOperatorIsTheHubsToWrite) {
    Rig rig;
    const Uuid alice{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    OpValue op{};
    op.op = 1, op.level = 3;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kOperator, 1, op, alice, "alice"));
    rig.pass();
    std::vector<Op> ops;
    rig.io.drain();  // (a worker writes it)
    load_ops(rig.s.ops_file, ops);
    ASSERT_EQ(ops.size(), 1u);
    EXPECT_EQ(ops[0].uuid, alice);
    EXPECT_EQ(ops[0].name, "alice");
    EXPECT_EQ(ops[0].level, 3);
    EXPECT_EQ(read_mail(rig.two).size(), 1u);  // the other game hears it
    EXPECT_EQ(read_mail(rig.one).size(), 1u);  // ...and the one that said it, that the hub has
    op = {};
    rig.two.send(kHub, MailKind::kSet, setting(Setting::kOperator, 2, op, alice, "alice"));
    rig.pass();
    rig.io.drain();
    load_ops(rig.s.ops_file, ops);
    EXPECT_TRUE(ops.empty());
}

TEST(Hub, WorldJsonIsTheHubsToWrite) {
    Rig rig(true);
    WorldSpawn spawn{};
    spawn.has = true;
    spawn.pos[0] = 1, spawn.pos[1] = 2, spawn.pos[2] = 3;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kWorldSpawn, 1, spawn));
    // Each game hands over what it keeps there: its own count of ticks, the clocks it owns, and -
    // the overworld's - the weather. What is the server's own (the maps' count) is read where it is.
    auto state = std::make_unique<WorldState>();
    state->dimension = 0;
    state->game_time = 4321;
    state->clocks[0].total_ticks = 111;  // (its own - and the end's, which has no game here: clock_owner)
    state->clocks[1].total_ticks = 222;
    state->weather.raining = true;
    rig.one.send(kHub, MailKind::kWorld, {}, std::move(state));
    state = std::make_unique<WorldState>();
    state->dimension = 1;
    state->game_time = 1234;
    state->clocks[0].total_ticks = 333;
    state->weather.thundering = true;  // (the nether has no weather: nothing of this is kept)
    rig.two.send(kHub, MailKind::kWorld, {}, std::move(state));
    for (u32 i = 0; i < 7; ++i) Shared::Held(rig.shared).next_map();
    rig.one.send(kHub, MailKind::kStopped);
    rig.two.send(kHub, MailKind::kStopped);
    rig.one.flush();
    rig.two.flush();
    const std::atomic<bool> stop{false};
    rig.hub->run(stop);  // every game has stopped: until what they handed over is written
    std::string json = slurp(rig.tmp.path + "/world.json");
    std::erase_if(json, [](char c) { return c == ' ' || c == '\n'; });
    EXPECT_NE(json.find("\"spawn\":[1,2,3]"), std::string::npos) << json;
    EXPECT_NE(json.find("\"spawn_dimension\":\"minecraft:overworld\""), std::string::npos) << json;
    EXPECT_NE(json.find("\"game\":4321"), std::string::npos) << json;
    EXPECT_NE(json.find("\"minecraft:the_nether\":1234"), std::string::npos) << json;
    EXPECT_NE(json.find("\"games\":{\"minecraft:the_nether\":1234}"), std::string::npos) << json;  // (the end has none yet)
    EXPECT_NE(json.find("\"minecraft:overworld\":{\"total_ticks\":111"), std::string::npos) << json;
    EXPECT_NE(json.find("\"minecraft:the_end\":{\"total_ticks\":222"), std::string::npos) << json;
    EXPECT_NE(json.find("\"raining\":true,\"thundering\":false"), std::string::npos) << json;
    EXPECT_NE(json.find("\"last_map\":6"), std::string::npos) << json;
}

// A word of a bar goes to every game, the one that said it too, and is none of what is kept for who is on its way (Travel counts
// what is told and set alone); and the hub's copy is in world.json.
TEST(Hub, ABarGoesToEveryGameAndIsKept) {
    Rig rig(true);
    CustomBar bar;
    bar.id = "a:b", bar.uuid = {1, 2}, bar.name = {8, 0, 1, 'x'};
    SetHeader h{};
    h.setting = Setting::kBossBar;
    rig.one.send(kHub, MailKind::kBar, word_with(h, CustomBars::made(bar)));
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        const std::vector<Got> got = read_mail(*game);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0].kind, MailKind::kBar);
        std::memcpy(&h, got[0].bytes.data(), sizeof h);
        EXPECT_EQ(h.from, 1u);
    }
    rig.one.send(kHub, MailKind::kWorld, {}, std::make_unique<WorldState>());
    rig.one.send(kHub, MailKind::kStopped);
    rig.two.send(kHub, MailKind::kStopped);
    rig.one.flush();
    rig.two.flush();
    const std::atomic<bool> stop{false};
    rig.hub->run(stop);
    EXPECT_NE(slurp(rig.tmp.path + "/world.json").find("\"a:b\": \"{"), std::string::npos);
}

// What cannot be written as text - here the id of a bar that is no id - is not written over what is there.
TEST(Hub, AWorldThatCannotBeWrittenLeavesTheFileThatIsThere) {
    Rig rig(true);
    const std::string path = rig.tmp.path + "/world.json";
    FILE* f = std::fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::fputs("what it was", f);
    std::fclose(f);
    CustomBar bar;
    bar.id = "a:\xFF", bar.uuid = {1, 2}, bar.name = {8, 0, 1, 'x'};
    SetHeader h{};
    h.setting = Setting::kBossBar;
    rig.one.send(kHub, MailKind::kBar, word_with(h, CustomBars::made(bar)));
    rig.one.send(kHub, MailKind::kWorld, {}, std::make_unique<WorldState>());
    rig.one.send(kHub, MailKind::kStopped);
    rig.two.send(kHub, MailKind::kStopped);
    rig.one.flush();
    rig.two.flush();
    const std::atomic<bool> stop{false};
    rig.hub->run(stop);
    EXPECT_EQ(slurp(path), "what it was");
}

// `/save-all flush`: the word goes from the game it was typed in to every game, and who asked hears that it is done when each has
// said so and what they handed over is on the disk - each line by itself. What cannot be written is said at once, for that save
// and for no later one; a game that stands is not waited for, and what is its own was not saved.
TEST(Hub, ASaveIsDoneWhenEveryGameHasHandedOverAndTheDiskHasIt) {
    constexpr u64 kSecond = 1'000'000'000ull;
    Rig rig(true);
    const std::string file = rig.tmp.path + "/world.json";
    u64 now = kSecond;
    // The words of that kind in a game's mail.
    const auto words_of = [](Mail::Box& game, MailKind kind) {
        std::vector<SaveWord> out;
        for (const Got& g : read_mail(game))
            if (g.kind == kind && g.bytes.size() == sizeof(SaveWord))
                std::memcpy(static_cast<void*>(&out.emplace_back()), g.bytes.data(), sizeof(SaveWord));
        return out;
    };
    const auto answer = [&] {  // ...of who asked: the disk is another thread's
        std::vector<SaveWord> got;
        for (u32 i = 0; i < 1'000'000 && got.empty(); ++i) {
            rig.pass(now);
            got = words_of(rig.one, MailKind::kSavedAll);
            if (got.empty()) std::this_thread::yield();
        }
        return got;
    };
    const auto done = [](Mail::Box& game, SaveWord word) {
        game.send(kHub, MailKind::kWorld, {}, std::make_unique<WorldState>());
        word.ok = 1;
        game.send_as(kHub, MailKind::kSavedAll, word);
    };
    rig.one.looped(), rig.two.looped();
    // Two lines, one behind the other.
    rig.one.send_as(kHub, MailKind::kSaveAll, SaveWord{7, 0, 1, 1});
    rig.one.send_as(kHub, MailKind::kSaveAll, SaveWord{8, 0, 1, 1});
    rig.pass(now);
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        const std::vector<SaveWord> asked = words_of(*game, MailKind::kSaveAll);
        ASSERT_EQ(asked.size(), 2u);
        EXPECT_EQ(asked[0].id, 7u);
        EXPECT_EQ(asked[1].id, 8u);
        EXPECT_EQ(asked[0].from, 1u);
        EXPECT_EQ(asked[0].flush, 1u);
    }
    done(rig.one, {7, 1, 1, 1});
    for (u32 i = 0; i < 50; ++i) rig.pass(now);
    EXPECT_TRUE(words_of(rig.one, MailKind::kSavedAll).empty());  // (the other game has not)
    done(rig.two, {7, 1, 1, 1});
    std::vector<SaveWord> got = answer();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].id, 7u);
    EXPECT_EQ(got[0].ok, 1u);
    EXPECT_FALSE(slurp(file).empty());
    done(rig.one, {8, 1, 1, 1});
    done(rig.two, {8, 1, 1, 1});
    got = answer();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].id, 8u);
    EXPECT_EQ(got[0].ok, 1u);

    // A disk that takes nothing: what the file is written into is a directory.
    std::filesystem::create_directory(temporary_name(file));
    rig.one.send_as(kHub, MailKind::kSaveAll, SaveWord{9, 0, 1, 1});
    rig.pass(now);
    done(rig.one, {9, 1, 1, 1});  // (the other says nothing yet: it is said all the same)
    got = answer();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].id, 9u);
    EXPECT_EQ(got[0].ok, 0u);
    std::filesystem::remove(temporary_name(file));
    rig.one.send_as(kHub, MailKind::kSaveAll, SaveWord{10, 0, 1, 1});
    rig.pass(now);
    done(rig.one, {10, 1, 1, 1});
    done(rig.two, {10, 1, 1, 1});
    got = answer();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].id, 10u);
    EXPECT_EQ(got[0].ok, 1u);

    // One that has not looped for more than ten seconds.
    rig.one.send_as(kHub, MailKind::kSaveAll, SaveWord{11, 0, 0, 1});
    rig.pass(now);
    done(rig.one, {11, 1, 0, 1});
    now += 11 * kSecond;
    rig.one.looped();
    got = answer();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].id, 11u);
    EXPECT_EQ(got[0].ok, 0u);
    // ...and one that has left its loop is not asked at all.
    std::vector<SaveWord> before = words_of(rig.two, MailKind::kSaveAll);  // (which it was until now: nobody has read that)
    ASSERT_EQ(before.size(), 3u);
    EXPECT_EQ(before.back().id, 11u);
    rig.two.send(kHub, MailKind::kStopped);
    rig.pass(now);
    rig.one.send_as(kHub, MailKind::kSaveAll, SaveWord{12, 0, 0, 1});
    rig.pass(now);
    EXPECT_TRUE(words_of(rig.two, MailKind::kSaveAll).empty());
    done(rig.one, {12, 1, 0, 1});
    got = answer();
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].id, 12u);
    EXPECT_EQ(got[0].ok, 1u);
}

// ---------------------------------------------------------------------------- what everyone hears

// What a game tells the whole server goes to every other game - not back to the one that said it -
// in the order the hub heard it.
TEST(Hub, WhatAGameTellsEveryoneGoesToTheOthers) {
    Rig rig;
    const std::string_view frame = "a framed packet", tail = "what a player said";
    rig.one.send_as(kHub, MailKind::kTell, Tell{Tell::kChatShown}, {reinterpret_cast<const u8*>(frame.data()), frame.size()});
    rig.one.send(kHub, MailKind::kChat, {reinterpret_cast<const u8*>(tail.data()), tail.size()});
    rig.pass();
    EXPECT_TRUE(read_mail(rig.one).empty());
    const std::vector<Got> got = read_mail(rig.two);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].kind, MailKind::kTell);
    ASSERT_EQ(got[0].bytes.size(), sizeof(Tell) + frame.size());
    EXPECT_EQ(got[0].bytes[0], Tell::kChatShown);
    EXPECT_EQ(std::string(got[0].bytes.begin() + sizeof(Tell), got[0].bytes.end()), frame);
    EXPECT_EQ(got[1].kind, MailKind::kChat);
    EXPECT_EQ(std::string(got[1].bytes.begin(), got[1].bytes.end()), tail);
}

// A word of one game for another is passed on whatever its length: three rings' worth here, and what is said behind it
// follows it.
TEST(Hub, AWordForAnotherGameIsPassedOnHoweverLongItIs) {
    Rig rig;
    Note note;
    note.kind = Note::kMapPart;
    note.from = 0;
    note.to = 1;  // (a dimension's index: game 2)
    note.map = 7;
    const std::vector<u8> tail(3u << 20, 0x5A);
    rig.one.send_as(kHub, MailKind::kNote, note, tail);
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{2}));
    rig.pass();
    std::vector<Got> got = read_mail(rig.two);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].kind, MailKind::kNote);
    ASSERT_EQ(got[0].bytes.size(), sizeof note + tail.size());
    Note heard;
    std::memcpy(&heard, got[0].bytes.data(), sizeof heard);
    EXPECT_EQ(heard.map, 7u);
    EXPECT_TRUE(std::equal(tail.begin(), tail.end(), got[0].bytes.begin() + sizeof note));
    EXPECT_EQ(got[1].kind, MailKind::kSet);
    EXPECT_EQ(words(got).size(), 1u);
    EXPECT_TRUE(rig.one.settled());
    got = read_mail(rig.one);  // (the note names one game: only the setting comes back)
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].kind, MailKind::kSet);
}

// A game that has stopped is told nothing more.
TEST(Hub, AGameThatHasStoppedHearsNothingMore) {
    Rig rig;
    rig.two.send(kHub, MailKind::kStopped);
    rig.pass();
    rig.one.send_as(kHub, MailKind::kTell, Tell{Tell::kEveryone}, {reinterpret_cast<const u8*>("x"), 1});
    rig.pass();
    EXPECT_TRUE(read_mail(rig.two).empty());
}

// A game that has not looped for ten seconds stands. What the others say meanwhile is not kept for
// it - nobody reads it there - but who is here is: it is what the game knows the server by when it
// ticks again. And a setting is never dropped.
TEST(Hub, AGameThatStandsIsNotKeptABacklog) {
    Rig rig;
    const u64 second = 1'000'000'000ull;
    const auto tell = [&] {
        rig.one.send_as(kHub, MailKind::kTell, Tell{Tell::kEveryone}, {reinterpret_cast<const u8*>("x"), 1});
    };
    rig.one.looped(), rig.two.looped();
    rig.pass(1 * second);
    rig.one.looped();
    tell();
    rig.pass(9 * second);
    EXPECT_EQ(read_mail(rig.two).size(), 1u);  // (nine seconds are a long tick, not a game that stands)
    rig.one.looped();
    rig.pass(12 * second);  // game 2 has not looped since the first second
    tell();
    RosterWord w{};
    w.what = RosterWord::kLatency;
    rig.one.send_as(kHub, MailKind::kRoster, w);  // (of nobody: not passed on to anyone)
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{2}));
    rig.pass(13 * second);
    std::vector<Got> got = read_mail(rig.two);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].kind, MailKind::kSet);
    // It ticks again: it is told as the others are.
    rig.two.looped();
    rig.pass(14 * second);
    tell();
    rig.pass(15 * second);
    got = read_mail(rig.two);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].kind, MailKind::kTell);
    // (A game that has not begun its first loop opens its world, however long that takes.)
    Rig other;
    other.one.looped();
    other.pass(1 * second);
    other.one.send_as(kHub, MailKind::kTell, Tell{Tell::kEveryone}, {reinterpret_cast<const u8*>("x"), 1});
    other.pass(60 * second);
    EXPECT_EQ(read_mail(other.two).size(), 1u);
}

// ---------------------------------------------------------------------------- the first loop

// Every game begins its first loop when all have opened their worlds: none before the last is ready.
TEST(Hub, EveryGameBeginsItsFirstLoopTogether) {
    Rig rig;
    rig.one.send(kHub, MailKind::kReady);
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.two.begun(), 0u);
    rig.two.send(kHub, MailKind::kReady);
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
}

// ...but a server that is to stop: each is begun, to read that it stops.
TEST(Hub, AServerThatStopsBeforeItBeganBeginsEveryGame) {
    Rig rig;
    rig.one.send(kHub, MailKind::kReady);
    rig.one.send(kHub, MailKind::kStopAsked);
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
    const std::vector<Got> got = read_mail(rig.two);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].kind, MailKind::kStop);
}

// ---------------------------------------------------------------------------- conducting

// A server that stands: every game's loop begins when every game has ended the one before -
// and what the hub mails during a loop is read by the next.
TEST(Hub, AFrozenServerBeginsEveryLoopTogether) {
    Rig rig;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 0u);  // game 2 is still in its loop
    EXPECT_EQ(rig.two.begun(), 0u);
    // Game 2 paces itself yet: it reads everything, hears that the server stands, and ends its loop.
    EXPECT_EQ(read_mail(rig.two).size(), 1u);
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
    EXPECT_EQ(read_mail(rig.one, rig.one.begun()).size(), 1u);  // (its own change, come back)
    // In loop 1 game 1 changes the rate. Game 2 may look as often as it likes: that is loop 2's.
    rig.one.set_loop(1), rig.two.set_loop(1);
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kTickRate, 1, i64{7}));
    rig.pass();
    EXPECT_TRUE(read_mail(rig.two, rig.two.begun()).empty());
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.two.begun(), 1u);  // game 1 has not ended
    EXPECT_TRUE(read_mail(rig.two, rig.two.begun()).empty());
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 2u);
    EXPECT_EQ(rig.two.begun(), 2u);
    std::vector<Got> got = read_mail(rig.two, rig.two.begun());
    const std::vector<Word> heard = words(got);
    ASSERT_EQ(heard.size(), 1u);
    EXPECT_EQ(heard[0].setting, Setting::kTickRate);
    EXPECT_EQ(heard[0].value, 7);
}

// ...and not before the slowest of them is due.
TEST(Hub, ALoopBeginsWhenTheLastOfThemIsDue) {
    Rig rig;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{1000});
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{1500});
    rig.pass(900);
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.hub->next_begin(), 1500u);
    rig.pass(1200);
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.two.begun(), 0u);
    rig.pass(1500);
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
    EXPECT_EQ(rig.hub->next_begin(), 0u);
}

// Nobody leads - the hub has not heard that the server stands, or it runs again: a game that
// waits all the same is begun by itself, when it is due.
TEST(Hub, AGameThatWaitsIsBegunByItselfWhenNobodyLeads) {
    Rig rig;
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{2000});
    rig.pass(1000);
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.hub->next_begin(), 2000u);
    rig.pass(2000);
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 0u);
    // The server stood, and runs again: the hub hears it from game 1, and game 2 - which ended a
    // loop as one that stands - is not held for game 1, which waits no more.
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.pass(2100);
    Pace running{};
    running.told = Pace::kState;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, running));
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass(2200);
    EXPECT_NE(rig.two.begun(), 0u);
    // What it reads then is that the server runs.
    std::vector<Got> got = read_mail(rig.two, rig.two.begun());
    ASSERT_EQ(got.size(), 2u);
    Pace last;
    std::memcpy(&last, got[1].bytes.data() + sizeof(SetHeader), sizeof last);
    EXPECT_EQ(last.frozen, 0);
}

// A sprint is led as a game that stands is: its ticks are every game's, one after the other.
TEST(Hub, ASprintIsLed) {
    Rig rig;
    Pace sprint{};
    sprint.scheduled_sprint_ticks = sprint.remaining_sprint_ticks = 3;
    sprint.sprint_by = 1;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, sprint));
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 0u);
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
}

// The tests' own servers (Settings::tick_on_ping): a loop begins when somebody asks for it and all has come that was on its way.
TEST(Hub, AServerThatIsAskedTicksWhenItIsAsked) {
    constexpr u64 kMs = base::kNsPerMs;
    constexpr u32 kPing = AskedTicks::kPing, kWord = AskedTicks::kWord, kTime = AskedTicks::kTime;
    Rig rig(false, true);
    rig.online = 1;
    u64 t = 10'000 * kMs;
    // Both end their loops, and are due in ten milliseconds.
    const auto ended = [&] {
        for (Mail::Box* game : {&rig.one, &rig.two}) game->send_as(kHub, MailKind::kLoopEnded, LoopEnded{t + 10 * kMs});
        rig.pass(t);
    };
    // How many loops have begun so many milliseconds later.
    const auto begun = [&](u64 later) {
        rig.pass(t += later * kMs);
        EXPECT_EQ(rig.one.begun(), rig.two.begun());
        return rig.one.begun();
    };
    // What a client puts behind what it said: in this round, and if it ends it, how many there are in it.
    u32 round = 0xFFFE;  // (it goes round)
    const auto say = [&](u32 what, u32 all = 0) { rig.mail.ask_tick((round & 0xFFFF) << 16 | all << 3 | what); };
    // Nobody has asked for anything yet: the clock has it.
    ended();
    EXPECT_EQ(begun(9), 0u);
    EXPECT_EQ(begun(1), 1u);
    // A ping, and the word that all is said: at once - when every game has ended its loop.
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{t + 10 * kMs});
    say(kPing | kWord, 1), ++round;
    EXPECT_EQ(begun(0), 1u);
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{t + 10 * kMs});
    EXPECT_EQ(begun(0), 2u);
    // Whoever has asked finds it where they left it, for as long as 0.4 s.
    ended();
    EXPECT_EQ(begun(399), 2u);
    EXPECT_EQ(begun(1), 3u);
    // Of two that ping each may have something to say in that tick: it waits for the word, and one is enough for both.
    ended();
    say(kPing);
    EXPECT_EQ(begun(1), 3u);
    say(kPing);
    EXPECT_EQ(begun(1), 3u);
    say(kWord, 3), ++round;
    EXPECT_EQ(begun(0), 4u);
    // The word overtakes what somebody had said before it on another connection: it is none until that is here.
    ended();
    say(kPing);
    say(kWord, 3);
    EXPECT_EQ(begun(1), 4u);
    say(0), ++round;
    EXPECT_EQ(begun(0), 5u);
    // ...and not for ever, if it never comes. Nor does what comes when its tick is over begin another.
    ended();
    say(kPing);
    say(kWord, 3);
    EXPECT_EQ(begun(0), 5u);
    EXPECT_EQ(begun(99), 5u);
    EXPECT_EQ(begun(1), 6u);
    ended();
    say(0), ++round;
    EXPECT_EQ(begun(1), 6u);
    // Who waits without a ping asks for time - and so does the hub, for a line that was typed.
    say(kTime, 2);
    EXPECT_EQ(begun(0), 6u);
    say(0), ++round;
    EXPECT_EQ(begun(0), 7u);
    ended();
    rig.mail.box(kHub).asked_ticks().wait();
    EXPECT_EQ(begun(0), 8u);
    // While a worker has something in hand - a chunk, as a rule - it goes no faster than twenty a second, whoever asks.
    std::atomic<bool> go{false};
    base::Task task;
    task.ctx = &go;
    task.work = [](base::Task& of) { static_cast<std::atomic<bool>*>(of.ctx)->wait(false); };
    task.done = [](base::Task&) {};
    rig.io.submit(task);
    rig.io.kick();
    ended();
    say(kPing | kWord, 1), ++round;
    EXPECT_EQ(begun(1), 8u);
    EXPECT_EQ(rig.hub->next_begin(), t - 1 * kMs + 50 * kMs);
    EXPECT_EQ(begun(49), 9u);
    ended();
    say(kPing | kWord, 1), ++round;
    EXPECT_EQ(begun(1), 9u);
    go = true;
    go.notify_all();
    while (rig.io.in_flight() != 0) rig.io.poll();
    EXPECT_EQ(begun(0), 10u);
    // Nobody plays: the clock's again.
    rig.online = 0;
    ended();
    EXPECT_EQ(begun(10), 11u);
}

// ---------------------------------------------------------------------------- stopping

TEST(Hub, StopIsToldToEveryGameAndTheHubIsDoneWhenAllHaveStopped) {
    Rig rig;
    rig.one.send(kHub, MailKind::kStopAsked);  // `/stop`, in game 1
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        const std::vector<Got> got = read_mail(*game);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0].kind, MailKind::kStop);
    }
    EXPECT_FALSE(rig.hub->done());
    rig.one.send(kHub, MailKind::kStopped);
    rig.pass();
    EXPECT_FALSE(rig.hub->done());
    rig.two.send(kHub, MailKind::kStopped);
    rig.pass();
    EXPECT_TRUE(rig.hub->done());
}

// The server stops in two steps. Every game leaves its loop and says so - behind whoever it was sending
// on to another dimension - and only when all have does the hub say its last word: no traveller is
// handed to a game behind that, so a game that has read it knows of everyone who was ever on its way.
TEST(Hub, TheLastWordFollowsWhenEveryGameHasLeftItsLoop) {
    Rig rig;
    rig.one.send(kHub, MailKind::kStopAsked);
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        const std::vector<Got> got = read_mail(*game);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0].kind, MailKind::kStop);
    }
    rig.one.send(kHub, MailKind::kQuiet);
    rig.pass();
    EXPECT_TRUE(read_mail(rig.one).empty());  // (the other still ticks: it may yet send somebody here)
    EXPECT_TRUE(read_mail(rig.two).empty());
    rig.two.send(kHub, MailKind::kQuiet);
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        const std::vector<Got> got = read_mail(*game);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0].kind, MailKind::kLast);
    }
    rig.pass();
    EXPECT_TRUE(read_mail(rig.one).empty());  // said once
    EXPECT_FALSE(rig.hub->done());
    rig.one.send(kHub, MailKind::kStopped);
    rig.two.send(kHub, MailKind::kStopped);
    rig.pass();
    EXPECT_TRUE(rig.hub->done());
}

// A game that waits to be led reads that the server stops: it is begun for it, due or not.
TEST(Hub, AGameThatWaitsIsBegunToReadThatTheServerStops) {
    Rig rig;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{1u << 30});
    rig.pass(1);
    EXPECT_EQ(rig.two.begun(), 0u);
    rig.one.send(kHub, MailKind::kStopAsked);
    rig.pass(2);
    ASSERT_NE(rig.two.begun(), 0u);
    const std::vector<Got> got = read_mail(rig.two, rig.two.begun());
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[1].kind, MailKind::kStop);
}

#if !defined(_WIN32)

// ---------------------------------------------------------------------------- a connection of the test's own

namespace {

std::vector<u8> frame(std::span<const u8> body) {  // a packet as it is on the wire, uncompressed: varint length, body
    std::vector<u8> out;
    u32 n = static_cast<u32>(body.size());
    do {
        u8 b = n & 0x7F;
        n >>= 7;
        out.push_back(static_cast<u8>(b | (n ? 0x80 : 0)));
    } while (n);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
std::vector<u8> frame(std::string_view body) { return frame({reinterpret_cast<const u8*>(body.data()), body.size()}); }

// The keys of whoever logs in with a "cipher" (Sink): of what it sends, and of what it is sent.
constexpr crypto::StreamKey kToServer{{7, 1, 8, 2, 8, 1, 8, 2, 8, 4, 5, 9, 0, 4, 5, 2},
                                      {3, 5, 3, 6, 0, 2, 8, 7, 4, 7, 1, 3, 5, 2, 6, 6}};
constexpr crypto::StreamKey kToClient{{1, 6, 1, 8, 0, 3, 3, 9, 8, 8, 7, 4, 9, 8, 9, 4},
                                      {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3}};

struct Client {
    int fd = -1;
    std::unique_ptr<Cfb8Ref> enc, dec;  // of what it sends and reads from here on (encipher)
    // `takes`: how much the system keeps for it that it has not read (SO_RCVBUF); 0: as much as it likes.
    explicit Client(u16 port, int takes = 0) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (takes) ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &takes, sizeof takes);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(fd, reinterpret_cast<const sockaddr*>(&to), sizeof to) != 0) hang_up();
        const timeval five{5, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &five, sizeof five);
        const int on = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    ~Client() { hang_up(); }
    void hang_up() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    void encipher() {
        enc = std::make_unique<Cfb8Ref>(kToServer, true);
        dec = std::make_unique<Cfb8Ref>(kToClient, false);
    }
    void send(std::vector<u8> bytes) const {
        if (enc) enc->run(bytes.data(), bytes.size());
        ASSERT_EQ(::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL), static_cast<ssize_t>(bytes.size()));
    }
    // As much of it as is taken: the server may hang up over it.
    void try_to_send(const std::vector<u8>& bytes) const {
        for (usize sent = 0; sent < bytes.size();) {
            const ssize_t n = ::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
            if (n <= 0) return;
            sent += static_cast<usize>(n);
        }
    }
    // The server hangs up, whatever it says first - and whether or not it has read all it was sent.
    bool is_hung_up() const {
        char buf[4096];
        for (;;) {
            const ssize_t r = ::recv(fd, buf, sizeof buf, 0);
            if (r <= 0) return r == 0 || errno == ECONNRESET;
        }
    }
    // The next `n` bytes; fewer: the server hung up, or said nothing for five seconds.
    std::string read(usize n) const {
        std::string out(n, '\0');
        usize got = 0;
        while (got < n) {
            const ssize_t r = ::recv(fd, out.data() + got, n - got, 0);
            // (One that has a time to wait ends so when its process was stopped and goes on, handler or none: signal(7).)
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += static_cast<usize>(r);
        }
        out.resize(got);
        if (dec) dec->run(reinterpret_cast<u8*>(out.data()), got);
        return out;
    }
    // Everything the server sends until it hangs up.
    bool read_to_the_end(std::string& out) const {
        char buf[512];
        for (;;) {
            const ssize_t r = ::recv(fd, buf, sizeof buf, 0);
            if (r == 0) return true;
            if (r < 0) return false;
            out.append(buf, static_cast<usize>(r));
        }
    }
};

// Whoever sends a frame is in play, and the frame is what its login said - but one that says "wait" waits, one that says
// "config" waits in the configuration state, one that says "hello" is told so, one that says "deflate" is in play with
// compression, and with one that says "cipher" both sides encipher from there on.
struct Sink final : net::PreSink {
    static constexpr i32 kThreshold = 256;
    void on_open(net::Reactor&, net::Conn&) override {}
    void on_frame(net::Reactor& r, net::Conn& c, std::span<const u8> body) override {
        const std::string_view said(reinterpret_cast<const char*>(body.data()), body.size());
        if (said.starts_with("wait")) return;
        if (said == "config") return r.set_phase(c, net::Phase::Config);
        if (said == "hello") {
            r.set_phase(c, net::Phase::Login);
            return r.send_raw_frames(c, body);
        }
        if (said == "deflate") r.set_compression(c, kThreshold);
        if (said == "cipher") r.enable_encryption(c, kToServer, kToClient);
        EXPECT_TRUE(r.promote_to_play(c, body));
    }
    void on_close(net::Reactor&, net::Conn&) override {}
};

struct Record {
    net::InHeader h{};
    std::vector<u8> payload;
    std::string text() const { return {reinterpret_cast<const char*>(payload.data()), payload.size()}; }
};

// A reactor on a thread, listening on a port of the system's choosing.
struct Net {
    Sink sink;
    std::vector<std::unique_ptr<net::Reactor>> reactors;
    std::thread thread;

    explicit Net(u32 owners, base::Bell* hub_bell = nullptr, net::ReactorConfig rc = {}) {
        rc.bind_ip = "127.0.0.1";
        rc.port = 0;
        rc.max_conns = 16;
        rc.recv_bufs = 64;
        rc.owners = owners;
        reactors.push_back(std::make_unique<net::Reactor>(rc, sink, 0));
        std::string err;
        if (!reactors[0]->listen(err)) ADD_FAILURE() << err;
        if (hub_bell) reactors[0]->set_bell(net::kHubOwner, hub_bell);
        thread = std::thread([this] { reactors[0]->run(); });
    }
    ~Net() {
        reactors[0]->stop();
        thread.join();
    }
    net::Reactor& r() { return *reactors[0]; }

    // The next record of an owner's port, waited for (five seconds at most). Not `drained`: the ring does not get its room
    // back, as from an owner that stands.
    bool next(u32 owner, Record& out, bool drained = true, u64 patience_ns = 5 * base::kNsPerSec) {
        const u64 until = base::now_ns() + patience_ns;
        base::SpscBytes& in = r().inbound(owner);
        for (;;) {
            const u8* rec;
            u32 n;
            if (in.front(rec, n)) {
                std::memcpy(&out.h, rec, sizeof out.h);
                out.payload.assign(rec + sizeof out.h, rec + n);
                in.pop(n);
                if (drained) in.release();
                return true;
            }
            if (base::now_ns() > until) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
    bool nothing(u32 owner) {
        const u8* rec;
        u32 n;
        return !r().inbound(owner).front(rec, n);
    }
    void post(u32 owner, const net::OutMsg& m) {
        ASSERT_TRUE(r().post(owner, m));
        r().wake();
    }
};

constexpr u32 kGame = 1;

base::ByteBuf* some_bytes(u32 n) {
    auto* b = new base::ByteBuf(n);
    std::memset(b->reserve(n), 's', n);
    b->len = n;
    b->tag = net::buf_tag(kGame);
    return b;
}

// A client that has logged in, whose connection is the game's - and to which the game has said something: it has its player.
struct Played {
    Client client;
    u32 slot = 0, gen = 0;
    explicit Played(Net& net, std::string_view login = "login", int takes = 0) : client(net.r().port(), takes) {
        client.send(frame(login));
        if (login == "cipher") client.encipher();
        Record rec;
        EXPECT_TRUE(net.next(net::kHubOwner, rec));
        EXPECT_EQ(rec.h.kind, net::InKind::Join);
        slot = rec.h.slot, gen = rec.h.gen;
        net.post(net::kHubOwner, {slot, gen, net::OutKind::Route, kGame, nullptr});
        EXPECT_TRUE(net.next(net::kHubOwner, rec));
        EXPECT_EQ(rec.h.kind, net::InKind::Routed);
        EXPECT_TRUE(net.next(kGame, rec));
        EXPECT_EQ(rec.h.kind, net::InKind::Routed);
        net.post(kGame, {slot, gen, net::OutKind::Send, 0, some_bytes(1)});
        EXPECT_EQ(client.read(1), "s");
    }
};

// `n` packets in one piece, of 1000 bytes each, that say who sent them and which they are.
std::vector<u8> many(char who, u32 n) {
    std::vector<u8> out;
    for (u32 i = 0; i < n; ++i) {
        std::string body = who + std::to_string(i);
        body.resize(1000, ' ');
        const std::vector<u8> one = frame(body);
        out.insert(out.end(), one.begin(), one.end());
    }
    return out;
}
// ...and `n` of a byte each.
std::vector<u8> tiny(char who, u32 n) {
    std::vector<u8> out;
    for (u32 i = 0; i < n; ++i) out.insert(out.end(), {1, static_cast<u8>(who)});
    return out;
}
// Once this returns the reactor has read what was sent to it, and heard who had hung up, before it was called.
void seen(Net& net) {
    const Client after(net.r().port());
    after.send(frame("hello"));
    EXPECT_EQ(after.read(5), "hello");
}
std::string words(const Record& rec) {
    const std::string s = rec.text();
    return s.substr(0, s.find(' '));
}

}  // namespace

// ---------------------------------------------------------------------------- the reactor's ports

TEST(ReactorPorts, AConnectionIsTheHubsFirstAndItsRecordsFollowItsOwner) {
    Net net(2);
    ASSERT_NE(net.r().port(), 0);
    Client client(net.r().port());
    client.send(frame("login"));
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Join);
    ASSERT_EQ(rec.payload.size(), sizeof(net::JoinTransport) + 5);
    EXPECT_EQ(rec.text().substr(sizeof(net::JoinTransport)), "login");
    const u32 slot = rec.h.slot, gen = rec.h.gen;

    client.send(frame("to the hub"));
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Packet);
    EXPECT_EQ(rec.text(), "to the hub");
    EXPECT_TRUE(net.nothing(kGame));

    // The hub gives it to the game: each is told, and what the connection sends is the game's.
    net.post(net::kHubOwner, {slot, gen, net::OutKind::Route, kGame, nullptr});
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_EQ(rec.h.slot, slot);
    EXPECT_EQ(rec.h.gen, gen);
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_EQ(rec.h.slot, slot);
    EXPECT_EQ(rec.h.gen, gen);
    client.send(frame("to the game"));
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Packet);
    EXPECT_EQ(rec.text(), "to the game");
    EXPECT_TRUE(net.nothing(net::kHubOwner));

    // The game writes to it, and its buffer comes back by the game's port.
    auto* buf = new base::ByteBuf;
    buf->append(reinterpret_cast<const u8*>("hello"), 5);
    buf->tag = net::buf_tag(kGame);
    net.post(kGame, {slot, gen, net::OutKind::Send, 0, buf});
    EXPECT_EQ(client.read(5), "hello");
    base::ByteBuf* back = nullptr;
    for (u32 tries = 0; tries < 5000 && !net.r().recycled(kGame).pop(back); ++tries)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(back, buf);
    delete buf;
    base::ByteBuf* none = nullptr;
    EXPECT_FALSE(net.r().recycled(net::kHubOwner).pop(none));

    // It closes: its owner is told, and no other.
    client.hang_up();
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    EXPECT_EQ(rec.h.slot, slot);
    EXPECT_TRUE(net.nothing(net::kHubOwner));
    net.post(kGame, {slot, gen, net::OutKind::Release, 0, nullptr});
}

// What a connection sends in one piece with its login is in play behind it: the hub's, until the
// hub gives the connection away - and the order of it all is the order it was sent in.
TEST(ReactorPorts, WhatFollowsTheLoginInOnePieceIsTheHubs) {
    Net net(2);
    Client client(net.r().port());
    std::vector<u8> bytes = frame("login");
    for (const std::string_view packet : {"one", "two", "three"}) {
        const std::vector<u8> more = frame(packet);
        bytes.insert(bytes.end(), more.begin(), more.end());
    }
    client.send(bytes);
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Join);
    for (const std::string_view packet : {"one", "two", "three"}) {
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        EXPECT_EQ(rec.h.kind, net::InKind::Packet);
        EXPECT_EQ(rec.text(), packet);
    }
}

// ...and what comes in one piece with the frame that has both sides encipher, behind it, is deciphered; what comes later goes on
// where that ended.
TEST(ReactorPorts, WhatIsBehindTheKeyInOnePieceIsDeciphered) {
    Net net(2);
    Client client(net.r().port());
    std::vector<u8> bytes = frame("cipher"), behind = frame("one");
    const std::vector<u8> two = frame("two");
    behind.insert(behind.end(), two.begin(), two.end());
    client.encipher();
    client.enc->run(behind.data(), behind.size());
    bytes.insert(bytes.end(), behind.begin(), behind.end());
    client.try_to_send(bytes);  // (as it stands)
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Join);
    for (const std::string_view packet : {"one", "two"}) {
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        EXPECT_EQ(rec.h.kind, net::InKind::Packet);
        EXPECT_EQ(rec.text(), packet);
    }
    client.send(frame("three"));
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.text(), "three");
}

// A connection that has closed is routed like any other: the hub read that it left, the game is
// told that it is the game's - and gives the slot back, which only its owner can.
TEST(ReactorPorts, AConnectionThatClosedIsRoutedAllTheSame) {
    Net net(2);
    Record rec;
    u32 slot, gen;
    {
        Client client(net.r().port());
        client.send(frame("login"));
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Join);
        slot = rec.h.slot, gen = rec.h.gen;
    }
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    net.post(net::kHubOwner, {slot, gen, net::OutKind::Route, kGame, nullptr});
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    net.post(kGame, {slot, gen, net::OutKind::Release, 0, nullptr});
    // The slot is free again: sixteen more connections find room (max_conns), each with a
    // generation of its own.
    std::vector<std::unique_ptr<Client>> more;
    bool reused = false;
    for (u32 i = 0; i < 16; ++i) {
        more.push_back(std::make_unique<Client>(net.r().port()));
        more.back()->send(frame("login"));
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Join);
        if (rec.h.slot == slot) {
            EXPECT_NE(rec.h.gen, gen);
            reused = true;
        }
    }
    EXPECT_TRUE(reused);
}

// ---------------------------------------------------------------------------- what waits, and who is closed for it
//
// The game's ring here holds 64 packets of many(): half of that is what one connection may have at a time, and what all of them
// together may have beside the first 512 bytes of each. The last quarter is for those that sent no more than that. A server's
// is 128 times as large.

namespace {
net::ReactorConfig small_ring() {
    net::ReactorConfig rc;
    rc.inbound_ring_bytes = 64u << 10;
    return rc;
}
}  // namespace

// One connection sends more than its share, and the game stands. Another's packet finds room all the same; and when the game
// drains, everything the first has sent is there, in its order.
TEST(ReactorPorts, NobodyPaysForWhatAnotherSends) {
    Net net(2, nullptr, small_ring());
    Played loud(net), quiet(net);
    loud.client.send(many('l', 63));
    Record rec;
    for (u32 i = 0; i < 32; ++i) {
        ASSERT_TRUE(net.next(kGame, rec, false));
        ASSERT_EQ(words(rec), "l" + std::to_string(i));
    }
    quiet.client.send(frame(std::string(500, 'q')));
    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.h.kind, net::InKind::Packet);
    EXPECT_EQ(rec.h.slot, quiet.slot);
    EXPECT_EQ(rec.payload.size(), 500u);

    net.r().inbound(kGame).release();
    for (u32 i = 32; i < 63; ++i) {
        ASSERT_TRUE(net.next(kGame, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Packet);
        ASSERT_EQ(rec.h.slot, loud.slot);
        ASSERT_EQ(words(rec), "l" + std::to_string(i));
    }
}

// Five that send much at once share what there is for them; who sends little goes on finding room, and nobody is closed.
TEST(ReactorPorts, FiveThatSendMuchTakeTurns) {
    Net net(2, nullptr, small_ring());
    std::vector<std::unique_ptr<Played>> loud;
    for (u32 i = 0; i < 5; ++i) loud.push_back(std::make_unique<Played>(net));
    Played quiet(net);
    for (u32 i = 0; i < 5; ++i) loud[i]->client.send(many(static_cast<char>('a' + i), 30));
    seen(net);
    quiet.client.send(frame("I am here"));

    std::string got[5];  // by who sent it: which of its packets have come
    const auto take = [&](const Record& rec) {
        const std::string said = words(rec);
        got[said[0] - 'a'] += said.substr(1) + " ";
    };
    Record rec;
    u32 came = 0;
    for (;; ++came) {
        ASSERT_TRUE(net.next(kGame, rec, false));
        if (rec.h.slot == quiet.slot) break;
        take(rec);
    }
    EXPECT_EQ(rec.text(), "I am here");
    EXPECT_EQ(came, 32u);
    net.r().inbound(kGame).release();
    for (; came < 5 * 30; ++came) {
        ASSERT_TRUE(net.next(kGame, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Packet);
        take(rec);
    }
    std::string all;
    for (u32 i = 0; i < 30; ++i) all += std::to_string(i) + " ";
    for (const std::string& of_one : got) EXPECT_EQ(of_one, all);
}

// However small they are: 256 packets of one connection between two drains.
TEST(ReactorPorts, APacketIsCountedHoweverSmall) {
    Net net(2);
    Played loud(net), quiet(net);
    loud.client.send(tiny('l', 300));
    seen(net);
    quiet.client.send(frame("I am here"));
    Record rec;
    for (u32 i = 0; i < 256; ++i) {
        ASSERT_TRUE(net.next(kGame, rec, false));
        ASSERT_EQ(rec.h.slot, loud.slot) << i;
    }
    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.h.slot, quiet.slot);
    net.r().inbound(kGame).release();
    for (u32 i = 256; i < 300; ++i) {
        ASSERT_TRUE(net.next(kGame, rec));
        ASSERT_EQ(rec.h.slot, loud.slot) << i;
    }
}

// The ring is full to the last record. Somebody hangs up, which waits; somebody else's packet waits. When the game has
// drained both go in, in this order, before anything that comes then - in the pass that sees the drain, and not a drain later.
TEST(ReactorPorts, WhatWaitedGoesBeforeWhatComes) {
    net::ReactorConfig rc;
    rc.inbound_ring_bytes = 8u << 10;
    Net net(2, nullptr, rc);
    Played loud(net), small(net), smaller(net), waits(net), leaves(net), late(net);
    loud.client.send(many('l', 4));  // half of the ring, which is all it may have; and the rest packets of a byte
    small.client.send(tiny('s', 64));
    smaller.client.send(tiny('t', 64));
    seen(net);
    waits.client.send(frame("I waited"));
    leaves.client.hang_up();
    seen(net);
    Record rec;
    u32 came = 0;
    for (; net.next(kGame, rec, false, 0); ++came) ASSERT_EQ(rec.h.kind, net::InKind::Packet);
    ASSERT_GE(came, 4u + 64 + 60);
    net.r().inbound(kGame).release();

    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    EXPECT_EQ(rec.h.slot, leaves.slot);
    late.client.send(frame("I did not"));
    for (;;) {
        ASSERT_TRUE(net.next(kGame, rec, false));
        if (rec.h.slot != smaller.slot) break;  // (what of its 64 had found no room)
    }
    EXPECT_EQ(rec.text(), "I waited");
    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.text(), "I did not");
}

// Of one that sends without end, and whose game does not read, no more is received than fits: it is held up, as by a slow
// line - and closed for nothing. When the game reads again everything comes, in its order.
TEST(ReactorPorts, WhoSendsMoreThanIsReadIsHeldUp) {
    Net net(2);
    Played loud(net);
    // 48 MB: more than the systems of both ends keep between them (tcp_rmem and tcp_wmem: 32 and 4 at the most, where this was
    // written), and the four in the ring.
    constexpr u32 kPackets = 3000, kEach = 16000;
    std::atomic<u32> sent{0};
    std::thread sender([&] {
        for (u32 i = 0; i < kPackets; ++i) {
            std::string body = std::to_string(i);
            body.resize(kEach, ' ');
            loud.client.try_to_send(frame(body));
            sent.store(i + 1);
        }
    });
    Record rec;
    bool in_order = net.next(kGame, rec, false) && words(rec) == "0";
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_LT(sent.load(), kPackets);
    net.r().inbound(kGame).release();
    for (u32 i = 1; i < kPackets && in_order; ++i) in_order = net.next(kGame, rec) && words(rec) == std::to_string(i);
    EXPECT_TRUE(in_order) << words(rec);
    if (!in_order) ::shutdown(loud.client.fd, SHUT_RDWR);  // (its thread stands in send)
    sender.join();
    EXPECT_TRUE(net.nothing(kGame));  // it has not left
}

// An owner that has no player of a connection yet only keeps what it reads. It is given little of it, and that once: the rest
// waits, goes to the next owner behind its Routed, and all of it when that owner says something to it - a packet too that is
// larger than anything that is kept.
TEST(ReactorPorts, WhatWaitsForAPlayerWaitsHere) {
    net::ReactorConfig rc = small_ring();
    rc.most_awaited = 4096;  // four packets
    Net net(2, nullptr, rc);
    Client client(net.r().port());
    std::vector<u8> bytes = frame("login");
    const std::vector<u8> before = many('m', 6), large = frame(std::string(5000, 'x')), after = many('n', 2);
    for (const auto& part : {before, large, after}) bytes.insert(bytes.end(), part.begin(), part.end());
    client.send(bytes);
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    ASSERT_EQ(rec.h.kind, net::InKind::Join);
    const u32 slot = rec.h.slot, gen = rec.h.gen;
    for (u32 i = 0; i < 4; ++i) {
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        ASSERT_EQ(words(rec), "m" + std::to_string(i));
    }
    EXPECT_FALSE(net.next(net::kHubOwner, rec, true, 120 * base::kNsPerMs));  // (however often the hub drains, and for how long)
    net.post(net::kHubOwner, {slot, gen, net::OutKind::Route, kGame, nullptr});
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    for (const std::string_view want : {"m4", "m5"}) {
        ASSERT_TRUE(net.next(kGame, rec));
        EXPECT_EQ(words(rec), want);
    }
    EXPECT_FALSE(net.next(kGame, rec, true, 120 * base::kNsPerMs));
    net.post(kGame, {slot, gen, net::OutKind::Send, 0, some_bytes(1)});
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.payload.size(), 5000u);
    for (const std::string_view want : {"n0", "n1"}) {
        ASSERT_TRUE(net.next(kGame, rec));
        EXPECT_EQ(words(rec), want);
    }
}

// A login is not turned away because the hub's ring is full just now. (Sink holds promote_to_play to its word.)
TEST(ReactorPorts, AJoinWaitsForRoom) {
    net::ReactorConfig rc;
    rc.hub_ring_bytes = 4096;  // three of these at the most
    Net net(2, nullptr, rc);
    std::vector<std::unique_ptr<Client>> clients;
    for (char who = 'a'; who < 'i'; ++who) {
        clients.push_back(std::make_unique<Client>(net.r().port()));
        clients.back()->send(frame(std::string(900, who)));
    }
    seen(net);  // (all of them have logged in before one is read)
    std::string came;
    for (u32 i = 0; i < 8; ++i) {
        Record rec;
        ASSERT_TRUE(net.next(net::kHubOwner, rec)) << came;
        ASSERT_EQ(rec.h.kind, net::InKind::Join);
        came += rec.text().back();
    }
    std::sort(came.begin(), came.end());
    EXPECT_EQ(came, "abcdefgh");
}

// What a packet inflates to is what counts, and it is counted before it is inflated.
TEST(ReactorPorts, ADeflatedPacketTakesTheRoomOfWhatItHolds) {
    Net net(2, nullptr, small_ring());
    Played player(net, "deflate");
    const std::vector<u8> body(20000, 7);
    base::ByteBuf out;
    for (u32 i = 0; i < 4; ++i) proto::frame_raw(out, Sink::kThreshold, body);
    ASSERT_LT(out.len, 400u);
    player.client.send({out.data, out.data + out.len});  // (one segment: read in one pass)
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.payload, body);
    EXPECT_TRUE(net.nothing(kGame));
    net.r().inbound(kGame).release();
    for (u32 i = 0; i < 3; ++i) {
        ASSERT_TRUE(net.next(kGame, rec));
        EXPECT_EQ(rec.payload, body);
    }
}

// An id's packet can be so long and no longer: of one that says it is, the owner is handed a byte more than that - too much for
// whoever decodes it -, and of an id there is not, the id. What nobody reads does not come.
TEST(ReactorPorts, APacketLongerThanItsIdCanBeIsCut) {
    static constexpr proto::BodyLimit kLimits[] = {{4, true}, {4, false}, {proto::kMaxInflated, true}};
    net::ReactorConfig rc = small_ring();
    rc.play_limits = kLimits;
    Net net(2, nullptr, rc);
    Played player(net);
    const auto send = [&](std::vector<u8> head, usize payload) {
        head.resize(head.size() + payload, 9);
        player.client.send(frame(head));
    };
    send({0}, 4);
    send({0}, 1000);
    send({1}, 4);
    send({1}, 1000);
    send({3}, 100);
    send({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 1}, 100);  // no VarInt
    send({2}, 3000);
    Record rec;
    std::vector<std::pair<u32, usize>> came;  // the first byte, and how many there are
    for (u32 i = 0; i < 6; ++i) {
        ASSERT_TRUE(net.next(kGame, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Packet);
        came.emplace_back(rec.payload[0], rec.payload.size());
    }
    EXPECT_EQ(came, (std::vector<std::pair<u32, usize>>{{0, 5}, {0, 6}, {1, 1}, {3, 1}, {0xFF, 5}, {2, 3001}}));
}

// A packet as large as a vanilla client may send it, which is more than is handed on of any: it is cut, and nobody is closed.
TEST(ReactorPorts, TheLargestPacketIsCutAndTaken) {
    static constexpr proto::BodyLimit kLimits[] = {{proto::kMaxInflated, true}};
    net::ReactorConfig rc;
    rc.play_limits = kLimits;
    Net net(2, nullptr, rc);
    Played player(net, "deflate");
    constexpr u32 kSize = 5u << 20;
    base::ByteBuf out;
    u8* const raw = out.reserve(4 + kSize);  // (what proto::frame_compress deflates: the frame's head, and the body)
    std::memset(raw, 0, 4 + kSize);
    out.commit(raw + 4 + kSize);
    proto::frame_compress(out, 0, kSize);
    ASSERT_LT(out.len, 64u << 10);
    player.client.send({out.data, out.data + out.len});
    const u8 behind[] = {3, 0, 0, 7};  // (stored: the id, and a byte)
    player.client.send({behind, behind + 4});
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec));
    ASSERT_EQ(rec.h.kind, net::InKind::Packet);
    EXPECT_EQ(rec.payload.size(), 1 + proto::kMaxInflated + 1);
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.payload, (std::vector<u8>{0, 7}));
}

// What nobody reads costs what it cost to inflate. Of that there is so much for all connections between two drains - or, where
// nothing is left to drain, in a twentieth of a second.
TEST(ReactorPorts, WhatNobodyReadsIsPaidForTogether) {
    static constexpr proto::BodyLimit kLimits[] = {{8, true}, {proto::kMaxBody, false}};
    net::ReactorConfig rc = small_ring();
    rc.play_limits = kLimits;
    Net net(2, nullptr, rc);
    Played one(net, "deflate"), other(net, "deflate"), quiet(net);
    std::vector<u8> unread(20000, 1);
    const u8 read[] = {3, 0, 0, 7};  // (stored: the id, and a byte)
    for (Played* p : {&one, &other}) {
        base::ByteBuf out;
        proto::frame_raw(out, Sink::kThreshold, unread);
        out.append(read, sizeof read);
        p->client.send({out.data, out.data + out.len});
        seen(net);
    }
    quiet.client.send({2, 0, 9});
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.h.slot, one.slot);
    ASSERT_TRUE(net.next(kGame, rec, false));
    EXPECT_EQ(rec.h.slot, quiet.slot);  // (the other's waits behind its twenty thousand bytes)
    EXPECT_TRUE(net.nothing(kGame));
    net.r().inbound(kGame).release();
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.slot, other.slot);
}

// A packet that nobody reads and somebody waits for (ReactorConfig::asking_id, the tests' servers): when it is told of, what came
// before it - of whoever, in the same piece - can be read.
TEST(ReactorPorts, WhoAsksIsHeardBehindAllThatCameBefore) {
    static constexpr proto::BodyLimit kLimits[] = {{8, true}, {8, false}, {8, false}};
    std::atomic<u32> asked{0};
    net::ReactorConfig rc = small_ring();
    rc.play_limits = kLimits;
    rc.asking_id = 1;
    rc.ask = [&](u32 how) { asked.store(how); };
    Net net(2, nullptr, rc);
    Played one(net), other(net);
    one.client.send({2, 0, 'a', 2, 2, 7});  // (the second is one that nobody reads and nobody waits for)
    seen(net);
    EXPECT_EQ(asked.load(), 0u);
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec));
    for (const u8 how : {1, 2, 6}) {
        other.client.send({2, 0, 'b', 2, 0, 'c', 5, 1, how, 0, 0, how});
        const u64 until = base::now_ns() + 5 * base::kNsPerSec;
        while (asked.load() == 0 && base::now_ns() < until) std::this_thread::yield();
        EXPECT_EQ(asked.exchange(0), u32{how} << 24 | how);
        EXPECT_FALSE(net.nothing(kGame));  // (at once: not when the reactor comes to the end of what it has read)
        for (const char what : {'b', 'c'}) {
            ASSERT_TRUE(net.next(kGame, rec));
            EXPECT_EQ(rec.h.slot, other.slot);
            EXPECT_EQ(rec.payload.back(), what);
        }
        EXPECT_TRUE(net.nothing(kGame));  // (nor is the asking itself anybody's to read)
    }
}

TEST(ReactorPorts, AnEpochOfAnEmptyRingEndsByTheClock) {
    static constexpr proto::BodyLimit kLimits[] = {{8, true}, {8, false}};
    net::ReactorConfig rc;
    rc.play_limits = kLimits;
    Net net(2, nullptr, rc);
    Played player(net);
    std::vector<u8> bytes;
    for (u32 i = 0; i < 1100; ++i) bytes.insert(bytes.end(), {1, 1});  // (the id nobody reads: nothing for the game to drain)
    bytes.insert(bytes.end(), {2, 0, 7});
    player.client.send(bytes);
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.payload, (std::vector<u8>{0, 7}));
}

TEST(ReactorPorts, WhoSendsMuchBeforeItHasJoinedIsClosed) {
    net::ReactorConfig rc;
    rc.most_before_play = 32u << 10;
    Net net(2, nullptr, rc);
    Client client(net.r().port());
    std::vector<u8> bytes;
    for (u32 i = 0; i < 64; ++i) {
        const std::vector<u8> one = frame("wait" + std::string(996, '.'));
        bytes.insert(bytes.end(), one.begin(), one.end());
    }
    client.try_to_send(bytes);
    EXPECT_TRUE(client.is_hung_up());
}

// The system keeps this much for a client of the test that has not read it, and before it is sent four megabytes at the most
// (tcp_wmem): whatever more is posted waits in the reactor.
constexpr int kKeptForIt = 64 << 10;

// Of one that takes nothing no more is kept than most_unsent - and what a game posts in the time that decides it.
TEST(ReactorPorts, WhoTakesNothingOfWhatItIsSentIsClosed) {
    net::ReactorConfig rc;
    rc.most_unsent = 1u << 20;
    rc.no_progress_ns = 50 * base::kNsPerMs;
    Net net(2, nullptr, rc);
    Played player(net, "login", kKeptForIt);
    Record rec;
    bool left = false;
    for (u32 i = 0; i < 1000 && !left; ++i) {
        // (More than the server's socket keeps, then a tick's little for as long as it takes.)
        net.post(kGame, {player.slot, player.gen, net::OutKind::Send, 0, some_bytes(i < 16 ? 1u << 20 : 1)});
        left = net.next(kGame, rec, true, 5 * base::kNsPerMs);
    }
    ASSERT_TRUE(left);
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    EXPECT_EQ(net.r().unsent(player.slot), 0u);
}

// ...and one that takes it slowly gets it all, however much waits.
TEST(ReactorPorts, WhoTakesItSlowlyIsNot) {
    net::ReactorConfig rc;
    rc.most_unsent = 1u << 20;
    rc.no_progress_ns = 5 * base::kNsPerSec;
    Net net(2, nullptr, rc);
    Played player(net, "login", kKeptForIt);
    constexpr u32 kPieces = 12;
    for (u32 i = 0; i < kPieces; ++i) net.post(kGame, {player.slot, player.gen, net::OutKind::Send, 0, some_bytes(1u << 20)});
    for (u32 tries = 0; tries < 5000 && net.r().unsent(player.slot) <= rc.most_unsent; ++tries)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_GT(net.r().unsent(player.slot), rc.most_unsent);
    net.post(kGame, {player.slot, player.gen, net::OutKind::Send, 0, some_bytes(1)});  // (looked at whenever more is sent)
    EXPECT_EQ(player.client.read((kPieces << 20) + 1).size(), (kPieces << 20) + 1);
    for (u32 tries = 0; tries < 5000 && net.r().unsent(player.slot) != 0; ++tries)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(net.r().unsent(player.slot), 0u);
    EXPECT_TRUE(net.nothing(kGame));  // it has not left
}

// Who is told to go reads why, behind all that waited for it - though its line takes longer for that than it is given to hang
// up once it has it all. (The reactor looks once a second whose time is up.)
TEST(ReactorPorts, WhoIsToldToGoHasTheTimeToReadWhy) {
    net::ReactorConfig rc;
    rc.linger_ns = 100 * base::kNsPerMs;
    Net net(2, nullptr, rc);
    Played player(net, "login", kKeptForIt);
    constexpr u32 kPieces = 14;
    for (u32 i = 0; i < kPieces; ++i) net.post(kGame, {player.slot, player.gen, net::OutKind::Send, 0, some_bytes(1u << 20)});
    base::ByteBuf* why = some_bytes(3);
    std::memcpy(why->data, "why", 3);
    net.post(kGame, {player.slot, player.gen, net::OutKind::SendClose, 0, why});
    usize came = 0;
    for (u32 i = 0; i < kPieces; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        came += player.client.read(1u << 20).size();
    }
    EXPECT_EQ(came, kPieces << 20);
    EXPECT_EQ(player.client.read(3), "why");
}

// What the hub and then a game post for a connection is one stream of its cipher, which neither of them knows of: a client with
// the other half of the key reads all of it in its order, through the change of hands and up to the last word - while it says
// something itself, which is read meanwhile.
TEST(ReactorPorts, WhatItsOwnersSendIsOneStreamOfItsCipher) {
    Net net(3);
    constexpr u32 kOther = 2;
    Played player(net, "cipher", kKeptForIt);
    std::string said;
    const auto send = [&](u32 owner, u32 n, net::OutKind kind) {
        auto* b = new base::ByteBuf(n);
        u8* p = b->reserve(n);
        for (u32 i = 0; i < n; ++i) p[i] = static_cast<u8>(((said.size() + i) * 2654435761u) >> 24);
        b->len = n;
        b->tag = net::buf_tag(owner);
        said.append(reinterpret_cast<const char*>(p), n);
        net.post(owner, {player.slot, player.gen, kind, 0, b});
    };
    for (const u32 n : {1u, 70u, 5u << 20, 5u, 16384u, 16385u, 65536u, 65537u}) send(kGame, n, net::OutKind::Send);
    net.post(kGame, {player.slot, player.gen, net::OutKind::Route, kOther, nullptr});
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    ASSERT_TRUE(net.next(kOther, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_NE(net.r().unsent(player.slot), 0u);  // (it has read none of it: some of the five megabytes waits yet)
    player.client.send(frame("I am here"));
    ASSERT_TRUE(net.next(kOther, rec));
    EXPECT_EQ(rec.text(), "I am here");
    for (const u32 n : {900u, 1u << 20, 2u}) send(kOther, n, net::OutKind::Send);
    send(kOther, 40, net::OutKind::SendClose);
    const std::string came = player.client.read(said.size() + 1);  // (...and there is no byte behind them: it hangs up)
    EXPECT_EQ(came.size(), said.size());
    EXPECT_TRUE(came == said);
    player.client.hang_up();
    ASSERT_TRUE(net.next(kOther, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    net.post(kOther, {player.slot, player.gen, net::OutKind::Release, 0, nullptr});
}

// What waits for all connections together has a bound too: the one with the most of it goes, and no other.
TEST(ReactorPorts, OfAllThatTakeNothingWhoHasMostIsClosed) {
    net::ReactorConfig rc;
    rc.most_unsent_in_all = 20u << 20;
    Net net(2, nullptr, rc);
    Played most(net, "login", kKeptForIt), less(net, "login", kKeptForIt);
    const auto post = [&](const Played& to, u32 megabytes) {
        for (u32 i = 0; i < megabytes; ++i) net.post(kGame, {to.slot, to.gen, net::OutKind::Send, 0, some_bytes(1u << 20)});
    };
    post(most, 20);
    post(less, 12);
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    EXPECT_EQ(rec.h.slot, most.slot);
    EXPECT_EQ(less.client.read(12u << 20).size(), 12u << 20);
    EXPECT_TRUE(net.nothing(kGame));
}

// Connections that say nothing hold every slot, and have half a minute left: the oldest make way for who logs in.
TEST(ReactorPorts, WhoSaysNothingMakesWayForWhoLogsIn) {
    Net net(2);
    std::vector<std::unique_ptr<Client>> silent;
    for (u32 i = 0; i < 16; ++i) silent.push_back(std::make_unique<Client>(net.r().port()));
    bool in = false;
    std::vector<std::unique_ptr<Client>> tries;  // (one that comes in the pass of the sixteen finds no slot yet)
    while (!in && tries.size() < 40) {
        tries.push_back(std::make_unique<Client>(net.r().port()));
        tries.back()->try_to_send(frame("login"));
        Record rec;
        in = net.next(net::kHubOwner, rec, true, 100 * base::kNsPerMs);
    }
    EXPECT_TRUE(in);
}

// ...and so do those that have come as far as the configuration state and stay there, before a login that is on its way: one
// goes for each that comes, whoever has let us wait longest.
TEST(ReactorPorts, WhoStaysInTheConfigurationStateMakesWayFirst) {
    Net net(2);
    std::vector<std::unique_ptr<Client>> staying;
    for (u32 i = 0; i < 13; ++i) {
        staying.push_back(std::make_unique<Client>(net.r().port()));
        staying.back()->send(frame("config"));
    }
    seen(net);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    Client honest(net.r().port());
    honest.send(frame("hello"));
    ASSERT_EQ(honest.read(5), "hello");     // its login has begun, and it is its turn
    for (u32 i = 0; i < 3; ++i) seen(net);  // others come and go
    honest.send(frame("login"));
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Join);
}

// Who was told to go and has not gone is the first of all.
TEST(ReactorPorts, WhoWasToldToGoMakesWayBeforeAllOthers) {
    Net net(2);
    Played told(net);
    std::vector<std::unique_ptr<Client>> silent;
    for (u32 i = 0; i < 13; ++i) silent.push_back(std::make_unique<Client>(net.r().port()));
    net.post(kGame, {told.slot, told.gen, net::OutKind::SendClose, 0, nullptr});
    EXPECT_EQ(told.client.read(1), "");  // the server's side has ended: it was told, and has five seconds to hang up
    Client newcomer(net.r().port());     // (the fifteenth: with fewer than two slots free somebody makes way)
    Record rec;
    ASSERT_TRUE(net.next(kGame, rec, true, 2 * base::kNsPerSec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    EXPECT_EQ(rec.h.slot, told.slot);
}

// ---------------------------------------------------------------------------- a join is the first handover

namespace {

// A server without a game: the reactor, the hub on its thread - and the test, which is the game.
struct Server {
    TempDir tmp;
    Settings s;
    WorldInfo info;
    u32 games;
    Mail mail;
    std::atomic<u32> online{0};
    std::atomic<bool> stop{false};
    Net net;
    base::Workers io{1, &mail.bell(kHub), "hub-io"};
    Shared shared{0, info.kept};
    std::unique_ptr<Hub> hub;
    std::thread thread;
    Mail::Box& game = mail.box(kGame);

    // `games`: how many there are - the test plays each. (The second is the nether's.) `access`, `ops`: who may come in.
    explicit Server(u32 max_players = 4, u32 games_ = 1, Access access = {}, std::vector<Op> ops = {})
        : games(games_), mail(games_ + 1), net(games_ + 1, &mail.bell(kHub)) {
        for (const Op& op : ops) s.spare_seats += op.bypasses_player_limit;
        shared.door().set(std::make_shared<const Door::Snapshot>(Door::Snapshot{std::move(access), ops}));
        s.max_players = max_players;
        s.ops_file = tmp.path + "/ops.json";
        info.dir = tmp.path;
        info.player_dir = tmp.path + "/playerstate";
        std::filesystem::create_directories(info.player_dir);
        hub = std::make_unique<Hub>(s, net.reactors, mail, online, nullptr, info, io, shared, std::move(ops));
        thread = std::thread([this] { hub->run(stop); });
    }
    ~Server() {
        if (thread.joinable()) end();
    }
    // The server stops: the hub says so, the game answers that it has, and the hub's thread ends.
    void end() {
        stop.store(true);
        mail.bell(kHub).ring();
        Got got;
        while (next(got) && got.kind != MailKind::kStop) {}
        for (u32 owner = 1; owner <= games; ++owner) {
            mail.box(owner).send(kHub, MailKind::kStopped);
            mail.box(owner).flush();
        }
        thread.join();
    }
    // A game's next mail, waited for (five seconds at most): the first game's, or `owner`'s.
    bool next(Got& out, u32 owner = kGame) {
        Mail::Box& box = mail.box(owner);
        std::vector<Got>& waiting = owner == kGame ? pending : owner == 2 ? pending_other : pending_third;
        const u64 until = base::now_ns() + 5 * base::kNsPerSec;
        for (;;) {
            if (!waiting.empty()) {
                out = std::move(waiting.front());
                waiting.erase(waiting.begin());
                return true;
            }
            const u32 seen = box.bell().seen();
            waiting = read_mail(box);
            if (!waiting.empty()) continue;
            if (base::now_ns() > until) return false;
            box.bell().sleep(seen, 20 * base::kNsPerMs);
        }
    }
    std::unique_ptr<Traveller> arrival(u32 owner = kGame) {
        Got got;
        if (!next(got, owner) || got.kind != MailKind::kArrival || !got.parcel) return nullptr;
        return std::unique_ptr<Traveller>(static_cast<Traveller*>(got.parcel.release()));
    }
    bool wait_online(u32 count) {
        for (u32 tries = 0; tries < 5000; ++tries) {
            if (online.load() == count) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    std::vector<Got> pending, pending_other, pending_third;
};

std::vector<u8> login(Uuid uuid, std::string_view name, std::string_view remote = {}) {
    JoinInfo info;
    info.uuid = uuid;
    info.name = name;
    info.remote = remote;
    base::ByteBuf blob;
    encode_join(blob, info);
    return frame({blob.data, blob.len});
}

const Uuid kAlice{1, 1}, kBob{2, 2};

}  // namespace

// What a client has said of itself in the configuration (ClientSays) is its game's to know: it may not say it again there.
TEST(HubJoins, WhatItSaidOfItselfGoesAlong) {
    JoinInfo info, out;
    info.name = "alice";
    info.remote = "127.0.0.1";
    info.said.branded = true;
    info.said.properties = 70000;
    info.said.named = {1, 5, ~0ull};
    base::ByteBuf blob;
    encode_join(blob, info);
    ASSERT_TRUE(decode_join(blob.data, blob.len, out));
    EXPECT_EQ(out.remote, "127.0.0.1");
    EXPECT_TRUE(out.said.branded);
    EXPECT_EQ(out.said.properties, 70000u);
    EXPECT_EQ(out.said.named, info.said.named);
    EXPECT_FALSE(decode_join(blob.data, blob.len - 1, out = {}));
}

TEST(HubJoins, APlayerIsHandedToItsGameWithItsSeatAndWhatItSent) {
    Server server;
    Client client(server.net.r().port());
    std::vector<u8> bytes = login(kAlice, "alice");
    for (const std::string_view packet : {"first", "second"}) {
        const std::vector<u8> more = frame(packet);
        bytes.insert(bytes.end(), more.begin(), more.end());
    }
    client.send(bytes);
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    EXPECT_EQ(t->seat, 0u);
    EXPECT_FALSE(t->has_file);
    EXPECT_FALSE(t->closed);
    JoinInfo info;
    ASSERT_TRUE(decode_join(t->join.data(), t->join.size(), info));
    EXPECT_EQ(info.uuid, kAlice);
    EXPECT_EQ(info.name, "alice");
    // What it sent before the game had it went along, in its order.
    std::vector<std::string> strays;
    t->strays.each([&](const u8* body, u32 n) {
        strays.emplace_back(reinterpret_cast<const char*>(body), n);
        return true;
    });
    EXPECT_EQ(strays, (std::vector<std::string>{"first", "second"}));
    EXPECT_EQ(server.online.load(), 1u);
    // The connection is the game's: the reactor says so, and what follows comes to the game's port.
    Record rec;
    ASSERT_TRUE(server.net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_EQ((ConnId{0, rec.h.slot, rec.h.gen}), t->conn);
    client.send(frame("third"));
    ASSERT_TRUE(server.net.next(kGame, rec));
    EXPECT_EQ(rec.text(), "third");
    // It leaves: the game says so, with what is kept of it - which the hub writes.
    auto kept = std::make_unique<Bytes>();
    kept->data = {'k', 'e', 'p', 't'};
    server.game.send_as(kHub, MailKind::kLeft, Left{t->seat, t->conn}, {}, std::move(kept));
    server.game.flush();
    ASSERT_TRUE(server.wait_online(0));
    server.end();
    EXPECT_EQ(slurp(server.info.player_dir + "/00000000-0000-0001-0000-000000000001.bin"), "kept");
}

// Somebody logs in under the profile of one that is here: that one is put out by its game, and
// the newcomer is given what it left - the seat, and the file as it was written a moment ago.
TEST(HubJoins, ASecondLoginWaitsForTheFirstToLeave) {
    Server server;
    Client first(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> one = server.arrival();
    ASSERT_TRUE(one);
    Client second(server.net.r().port());
    second.send(login(kAlice, "alice"));
    Got got;
    ASSERT_TRUE(server.next(got));
    ASSERT_EQ(got.kind, MailKind::kKick);
    Kick kick;
    ASSERT_GT(got.bytes.size(), sizeof kick);
    std::memcpy(&kick, got.bytes.data(), sizeof kick);
    EXPECT_EQ(kick.conn, one->conn);
    EXPECT_EQ(std::string(got.bytes.begin() + sizeof kick, got.bytes.end()), "multiplayer.disconnect.duplicate_login");
    EXPECT_EQ(server.online.load(), 1u);  // (the newcomer is nobody yet)
    // The game puts the first out, and says what is kept of it.
    server.net.post(kGame, {one->conn.slot, one->conn.gen, net::OutKind::SendClose, 0, nullptr});
    auto kept = std::make_unique<Bytes>();
    kept->data = {1, 'o', 'l', 'd'};  // (the first byte is its version's)
    server.game.send_as(kHub, MailKind::kLeft, Left{one->seat, one->conn}, {}, std::move(kept));
    server.game.flush();
    const std::unique_ptr<Traveller> two = server.arrival();
    ASSERT_TRUE(two);
    EXPECT_FALSE(two->conn == one->conn);
    EXPECT_EQ(two->seat, one->seat);
    EXPECT_TRUE(two->has_file);
    EXPECT_EQ(std::string(two->file.begin(), two->file.end()), "\x01old");
    EXPECT_EQ(server.online.load(), 1u);
}

// A third login, while the second still waits for the first to leave: the second is turned away.
TEST(HubJoins, OfTwoThatWaitForOneProfileTheLaterStays) {
    Server server;
    Client first(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> one = server.arrival();
    ASSERT_TRUE(one);
    Client second(server.net.r().port());
    second.send(login(kAlice, "alice"));
    Got got;
    ASSERT_TRUE(server.next(got));
    ASSERT_EQ(got.kind, MailKind::kKick);
    Client third(server.net.r().port());
    third.send(login(kAlice, "alice"));
    std::string said;
    EXPECT_TRUE(second.read_to_the_end(said));  // told why, and hung up on
    EXPECT_NE(said.find("multiplayer.disconnect.duplicate_login"), std::string::npos);
    ASSERT_TRUE(server.next(got));
    EXPECT_EQ(got.kind, MailKind::kKick);  // (the first is asked out again: the game may have it still)
    server.game.send_as(kHub, MailKind::kLeft, Left{one->seat, one->conn});
    server.game.flush();
    const std::unique_ptr<Traveller> last = server.arrival();
    ASSERT_TRUE(last);
    EXPECT_FALSE(last->has_file);  // (the first left nothing to keep)
    // ...and it is the third's connection: what the third sends reaches the game.
    Record rec;
    while (server.net.next(kGame, rec) && !(rec.h.kind == net::InKind::Routed && rec.h.slot == last->conn.slot)) {}
    third.send(frame("it is me"));
    ASSERT_TRUE(server.net.next(kGame, rec));
    EXPECT_EQ(rec.text(), "it is me");
}

// Whose file a newer version of the game wrote is not let in, and the file is what it was; what no version of ours can read of
// one is its game's to say (kNotRead): then it is moved aside - or, where the game has read a part of it, copied.
TEST(HubJoins, WhoseFileIsNewerIsTurnedAway) {
    Server server;
    const std::string alices = server.info.player_dir + "/00000000-0000-0001-0000-000000000001.bin";
    const u32 later = proto::gen::kWorldVersion + 1;
    const std::string newer{static_cast<char>(record::kPlayerVersion), 0, static_cast<char>(later >> 8), static_cast<char>(later),
                            'x'};
    const auto put = [&](const std::string& bytes) { std::ofstream(alices, std::ios::binary) << bytes; };
    put(newer);
    {
        Client client(server.net.r().port());
        client.send(login(kAlice, "alice"));
        std::string said;
        EXPECT_TRUE(client.read_to_the_end(said));
        EXPECT_NE(said.find("saved by a newer version of the game"), std::string::npos) << said;
    }
    EXPECT_EQ(server.online.load(), 0u);
    EXPECT_EQ(slurp(alices), newer);
    put("\x01 is none");
    Client client(server.net.r().port());
    client.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    EXPECT_EQ(std::string(t->file.begin(), t->file.end()), "\x01 is none");
    auto part = std::make_unique<Bytes>();
    part->data = {'p', 'a', 'r', 't'};
    server.game.send_as(kHub, MailKind::kNotRead, Save{kAlice.hi, kAlice.lo});
    server.game.send_as(kHub, MailKind::kNotRead, Save{kAlice.hi, kAlice.lo}, {}, std::move(part));
    auto kept = std::make_unique<Bytes>();
    kept->data = {'n', 'e', 'w'};
    server.game.send_as(kHub, MailKind::kLeft, Left{t->seat, t->conn}, {}, std::move(kept));
    server.game.flush();
    ASSERT_TRUE(server.wait_online(0));
    server.end();
    EXPECT_EQ(slurp(alices), "new");
    EXPECT_EQ(slurp(alices + ".unreadable"), "\x01 is none");
    EXPECT_EQ(slurp(alices + ".unreadable-2"), "part");
}

TEST(HubJoins, AFullServerTurnsANewcomerAway) {
    Server server(1);
    Client first(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> one = server.arrival();
    ASSERT_TRUE(one);
    Client second(server.net.r().port());
    second.send(login(kBob, "bob"));
    std::string said;
    EXPECT_TRUE(second.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.server_full"), std::string::npos);
    EXPECT_EQ(server.online.load(), 1u);
    // The seat is free when its player has left - and is the next one's.
    server.game.send_as(kHub, MailKind::kLeft, Left{one->seat, one->conn});
    server.game.flush();
    ASSERT_TRUE(server.wait_online(0));
    Client third(server.net.r().port());
    third.send(login(kBob, "bob"));
    const std::unique_ptr<Traveller> two = server.arrival();
    ASSERT_TRUE(two);
    EXPECT_EQ(two->seat, one->seat);
}

// Nobody joins a server that stops.
TEST(HubJoins, AServerThatStopsTurnsEveryoneAway) {
    Server server;
    server.game.send(kHub, MailKind::kStopAsked);
    server.game.flush();
    Got got;
    ASSERT_TRUE(server.next(got));
    EXPECT_EQ(got.kind, MailKind::kStop);
    Client late(server.net.r().port());
    late.send(login(kAlice, "alice"));
    std::string said;
    EXPECT_TRUE(late.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.server_shutdown"), std::string::npos);
    server.game.send(kHub, MailKind::kStopped);
    server.game.flush();
    server.thread.join();
    EXPECT_EQ(server.online.load(), 0u);
}

// ---------------------------------------------------------------------------- whose player it is

// A player is handed to the game of the dimension its file says it is in - the file's first field
// behind its version: the hub reads no more of it.
TEST(HubJoins, APlayerIsHandedToTheGameOfItsDimension) {
    Server server(4, 2);
    {
        std::ofstream file(server.info.player_dir + "/00000000-0000-0001-0000-000000000001.bin", std::ios::binary);
        const char bytes[] = {12, 1, 'r', 'e', 's', 't'};  // version 12, the nether, and what the hub does not read
        file.write(bytes, sizeof bytes);
    }
    Client client(server.net.r().port());
    client.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> t = server.arrival(2);
    ASSERT_TRUE(t);
    EXPECT_TRUE(t->has_file);
    EXPECT_EQ(t->file.size(), 6u);
    // The connection is that game's: the reactor says so on its port, and on no other game's.
    Record rec;
    ASSERT_TRUE(server.net.next(2, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_TRUE(server.net.nothing(kGame));
    // A newcomer - no file - is the game's whose dimension the world's spawn is in: the overworld's.
    Client other(server.net.r().port());
    other.send(login(kBob, "bob"));
    const std::unique_ptr<Traveller> b = server.arrival(kGame);
    ASSERT_TRUE(b);
    EXPECT_FALSE(b->has_file);
}

// The roster is the hub's: what a game reports of a player of its is told to the other games - the
// row when it arrived, its mode when that changes, that it is gone when it left - and to nobody
// before the game has said that it is a player there.
TEST(HubJoins, TheRosterIsToldToTheOtherGames) {
    Server server(4, 2);
    Client client(server.net.r().port());
    client.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    const auto report = [&](RosterWord::What what, u8 mode, Uuid uuid, std::string_view name = {},
                            std::string_view profile = {}) {
        RosterWord w{};
        w.what = what, w.mode = mode, w.seat = t->seat;
        w.dimension = 9;  // (the hub says whose it is, whatever the game wrote)
        w.name_len = static_cast<u32>(name.size());
        w.uuid_hi = uuid.hi, w.uuid_lo = uuid.lo;
        const std::string tail = std::string(name) + std::string(profile);
        server.game.send_as(kHub, MailKind::kRoster, w, {reinterpret_cast<const u8*>(tail.data()), tail.size()});
        server.game.flush();
    };
    // A word of one that has not arrived is nobody's; so is one under another's profile.
    report(RosterWord::kMode, 3, kAlice);
    report(RosterWord::kArrived, 1, kBob, "bob", "profile");
    report(RosterWord::kArrived, 1, kAlice, "alice", "the profile");
    Got got;
    ASSERT_TRUE(server.next(got, 2));
    ASSERT_EQ(got.kind, MailKind::kRoster);
    RosterWord w;
    ASSERT_EQ(got.bytes.size(), sizeof w + 5 + 11);
    std::memcpy(&w, got.bytes.data(), sizeof w);
    EXPECT_EQ(w.what, RosterWord::kArrived);
    EXPECT_EQ(w.seat, t->seat);
    EXPECT_EQ(w.mode, 1);
    EXPECT_EQ(w.dimension, 0);
    EXPECT_EQ(std::string(got.bytes.begin() + sizeof w, got.bytes.end()), "alicethe profile");
    // The other game's copy of the row, as its players are told of it.
    Roster roster(4);
    const Roster::Row* row = roster.hear(w, std::span<const u8>(got.bytes).subspan(sizeof w));
    ASSERT_TRUE(row);
    EXPECT_EQ(row->name, "alice");
    EXPECT_EQ(std::string(row->profile.begin(), row->profile.end()), "the profile");
    EXPECT_EQ(roster.count(), 1u);
    report(RosterWord::kMode, 3, kAlice);
    ASSERT_TRUE(server.next(got, 2));
    std::memcpy(&w, got.bytes.data(), sizeof w);
    EXPECT_EQ(w.what, RosterWord::kMode);
    ASSERT_TRUE(roster.hear(w, {}));
    EXPECT_EQ(roster.hear(w, {})->mode, 3);
    // It leaves: the others are told that it is gone.
    server.game.send_as(kHub, MailKind::kLeft, Left{t->seat, t->conn});
    server.game.flush();
    ASSERT_TRUE(server.next(got, 2));
    ASSERT_EQ(got.kind, MailKind::kRoster);
    std::memcpy(&w, got.bytes.data(), sizeof w);
    EXPECT_EQ(w.what, RosterWord::kGone);
    EXPECT_EQ(w.seat, t->seat);
    const Roster::Row* gone = roster.hear(w, {});
    ASSERT_TRUE(gone);
    EXPECT_EQ(gone->uuid, kAlice);
    EXPECT_EQ(roster.count(), 0u);
    EXPECT_FALSE(roster.hear(w, {}));     // (nobody: told once)
    EXPECT_TRUE(server.pending.empty());  // the game that reported hears none of it back
}

// ---------------------------------------------------------------------------- who crosses

// A player goes from one dimension to another: the game it leaves mails the traveller to the hub, the
// hub's roster says from then on that the other game has it, that game is handed the traveller - behind
// the player's row, which it has had since the player joined - and a game that neither had it nor gets
// it hears that it moved. What is for the player afterwards goes to the game that has it.
TEST(HubJoins, ATravellerIsHandedOnAndTheRosterFollowsIt) {
    Server server(4, 3);
    Client client(server.net.r().port());
    client.send(login(kAlice, "alice"));
    std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    const u32 seat = t->seat;
    const ConnId conn = t->conn;
    RosterWord arrived{};
    arrived.what = RosterWord::kArrived, arrived.mode = 1, arrived.seat = seat, arrived.name_len = 5;
    arrived.uuid_hi = kAlice.hi, arrived.uuid_lo = kAlice.lo;
    const std::string tail = "alicep";
    server.game.send_as(kHub, MailKind::kRoster, arrived, {reinterpret_cast<const u8*>(tail.data()), tail.size()});
    server.game.flush();
    Got got;
    Roster third(4);  // the end's copy of the roster
    for (const u32 game : {2u, 3u}) {
        ASSERT_TRUE(server.next(got, game));
        ASSERT_EQ(got.kind, MailKind::kRoster);
        RosterWord w;
        std::memcpy(&w, got.bytes.data(), sizeof w);
        EXPECT_EQ(w.what, RosterWord::kArrived);
        if (game == 3) {
            ASSERT_TRUE(third.hear(w, std::span<const u8>(got.bytes).subspan(sizeof w)));
        }
    }
    EXPECT_EQ(third.row(seat)->dimension, 0);
    // A game sends a player on as Game::leave does: the Route, and the traveller when the reactor has said that
    // the connection is the other game's (its Routed, to the game that gave it up first).
    const auto routed = [&](u32 owner) {
        Record rec;
        while (server.net.next(owner, rec))
            if (rec.h.kind == net::InKind::Routed && rec.h.slot == conn.slot) return true;
        return false;
    };
    ASSERT_TRUE(routed(kGame));  // (the hub's handover)

    // ---- the overworld sends it on to the nether.
    server.net.post(kGame, {conn.slot, conn.gen, net::OutKind::Route, 2, nullptr});
    ASSERT_TRUE(routed(kGame));
    server.game.send_as(kHub, MailKind::kTravel, Travel{2, 0, 0}, {}, std::move(t));
    server.game.flush();
    std::unique_ptr<Traveller> there = server.arrival(2);
    ASSERT_TRUE(there);
    EXPECT_EQ(there->seat, seat);
    EXPECT_TRUE(there->conn == conn);
    ASSERT_TRUE(server.next(got, 3));
    ASSERT_EQ(got.kind, MailKind::kRoster);
    RosterWord moved;
    ASSERT_EQ(got.bytes.size(), sizeof moved);
    std::memcpy(&moved, got.bytes.data(), sizeof moved);
    EXPECT_EQ(moved.what, RosterWord::kMoved);
    EXPECT_EQ(moved.seat, seat);
    EXPECT_EQ(moved.dimension, 1);
    ASSERT_TRUE(third.hear(moved, {}));
    EXPECT_EQ(third.row(seat)->dimension, 1);
    EXPECT_EQ(third.count(), 1u);
    EXPECT_EQ(server.online.load(), 1u);  // nobody left, nobody joined

    // ---- somebody logs in under its profile: the kick is the nether's to carry out.
    Client second(server.net.r().port());
    second.send(login(kAlice, "alice"));
    ASSERT_TRUE(server.next(got, 2));
    ASSERT_EQ(got.kind, MailKind::kKick);
    Kick kick;
    std::memcpy(&kick, got.bytes.data(), sizeof kick);
    EXPECT_TRUE(kick.conn == conn);
    // ...and the nether had sent it on to the end in that very loop: it gives the kick back behind the
    // traveller, and the hub - whose roster the traveller has just changed - addresses it anew.
    const std::vector<u8> record = got.bytes;
    ASSERT_TRUE(routed(2));
    server.net.post(2, {conn.slot, conn.gen, net::OutKind::Route, 3, nullptr});
    ASSERT_TRUE(routed(2));
    server.mail.box(2).send_as(kHub, MailKind::kTravel, Travel{3, 0, 0}, {}, std::move(there));
    server.mail.box(2).send(kHub, MailKind::kKick, record);
    server.mail.box(2).flush();
    there = server.arrival(3);
    ASSERT_TRUE(there);
    ASSERT_TRUE(server.next(got, 3));
    ASSERT_EQ(got.kind, MailKind::kKick);
    EXPECT_EQ(got.bytes, record);
    // The overworld, which neither has it nor gets it, heard that it moved; nothing else.
    ASSERT_TRUE(server.next(got));
    ASSERT_EQ(got.kind, MailKind::kRoster);
    std::memcpy(&moved, got.bytes.data(), sizeof moved);
    EXPECT_EQ(moved.what, RosterWord::kMoved);
    EXPECT_EQ(moved.dimension, 2);
    EXPECT_TRUE(server.pending.empty());

    // ---- the end puts it out: the others are told that it is gone, and the newcomer has its seat.
    server.net.post(3, {conn.slot, conn.gen, net::OutKind::SendClose, 0, nullptr});
    server.mail.box(3).send_as(kHub, MailKind::kLeft, Left{seat, conn});
    server.mail.box(3).flush();
    for (const u32 game : {1u, 2u}) {
        ASSERT_TRUE(server.next(got, game));
        ASSERT_EQ(got.kind, MailKind::kRoster);
        RosterWord gone;
        std::memcpy(&gone, got.bytes.data(), sizeof gone);
        EXPECT_EQ(gone.what, RosterWord::kGone);
        EXPECT_EQ(gone.seat, seat);
    }
    const std::unique_ptr<Traveller> again = server.arrival();  // (no file was kept: a newcomer, in the overworld)
    ASSERT_TRUE(again);
    EXPECT_EQ(again->seat, seat);
    EXPECT_FALSE(again->conn == conn);
}

// What the server is told while a player is between two games, the player hears once: from the game it left
// as long as it was there, from the game it goes to once it is a player there - and what lies between from
// the hub, which says it to the player alone, behind its arrival. Which records those are, the counts say:
// how many the game it left had read and said when the player left it.
TEST(HubJoins, WhatWasSaidWhileAPlayerWasOnItsWayIsSaidToIt) {
    Server server(4, 3);
    Client client(server.net.r().port());
    client.send(login(kAlice, "alice"));
    std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    const u32 seat = t->seat;
    const ConnId conn = t->conn;
    const auto tell = [&](u32 from, std::string_view frame) {
        server.mail.box(from).send_as(kHub, MailKind::kTell, Tell{Tell::kEveryone},
                                      {reinterpret_cast<const u8*>(frame.data()), frame.size()});
        server.mail.box(from).flush();
    };
    // What a game is mailed next: its kind, and the frame of a kTell - of a kFor, of the kTell it holds.
    struct Heard {
        MailKind kind;
        std::string frame;
        bool operator==(const Heard&) const = default;
    };
    const auto next = [&](u32 game) -> Heard {
        Got got;
        if (!server.next(got, game)) return {MailKind::kStopped, "nothing"};
        std::span<const u8> bytes = got.bytes;
        if (got.kind == MailKind::kFor) {
            For f;
            std::memcpy(&f, bytes.data(), sizeof f);
            EXPECT_EQ(f.seat, seat);
            EXPECT_TRUE(f.conn == conn);
            EXPECT_EQ(static_cast<MailKind>(f.kind), MailKind::kTell);
            bytes = bytes.subspan(sizeof f);
        } else if (got.kind != MailKind::kTell) {
            if (got.kind == MailKind::kArrival) t.reset(static_cast<Traveller*>(got.parcel.release()));
            return {got.kind, ""};
        }
        return {got.kind, std::string(bytes.begin() + sizeof(Tell), bytes.end())};
    };
    const Heard arrival{MailKind::kArrival, ""};
    const auto told = [](std::string_view frame) { return Heard{MailKind::kTell, std::string(frame)}; };
    const auto to_it = [](std::string_view frame) { return Heard{MailKind::kFor, std::string(frame)}; };

    // The nether says two things. The overworld has read the first when alice leaves it, and not the second.
    tell(2, "one");
    tell(2, "two");
    EXPECT_EQ(next(1), told("one"));
    EXPECT_EQ(next(1), told("two"));
    EXPECT_EQ(next(3), told("one"));
    EXPECT_EQ(next(3), told("two"));
    // ...and the overworld says a thing itself after she left, before it mails her: she heard none of its own.
    tell(1, "three");
    server.game.send_as(kHub, MailKind::kTravel, Travel{3, 1, 0}, {}, std::move(t));
    server.game.flush();
    EXPECT_EQ(next(3), told("three"));
    EXPECT_EQ(next(3), arrival);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hub_read, 0u);        // (the end has said nothing the hub has read: what it said, it says to her itself)
    EXPECT_EQ(next(3), to_it("two"));  // in the order the hub heard them
    EXPECT_EQ(next(3), to_it("three"));
    EXPECT_EQ(next(2), told("three"));
    tell(3, "four");
    tell(3, "five");
    for (const u32 game : {1u, 2u}) {
        EXPECT_EQ(next(game), told("four"));
        EXPECT_EQ(next(game), told("five"));
    }

    // She goes on to the nether, having heard everything the end has read and said: nothing is said again -
    // and the nether is told how much of what it said the hub had read (two things), to say her the rest.
    // What the hub had for her in the end and the end read when she had left comes back, and follows her.
    For f{seat, conn, static_cast<u32>(MailKind::kTell)};
    std::vector<u8> late(sizeof f + sizeof(Tell) + 4);
    std::memcpy(late.data(), &f, sizeof f);
    late[sizeof f] = Tell::kEveryone;
    std::memcpy(late.data() + sizeof f + sizeof(Tell), "late", 4);
    server.mail.box(3).send_as(kHub, MailKind::kTravel, Travel{2, 3, 2}, {}, std::move(t));
    server.mail.box(3).send(kHub, MailKind::kFor, late);
    server.mail.box(3).flush();
    EXPECT_EQ(next(2), arrival);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hub_read, 2u);
    EXPECT_EQ(next(2), to_it("late"));
    Got got;
    // A setting is what everyone hears too, the game that changed it included: the overworld changes one and
    // says a thing; the nether has read neither when it sends her back to the overworld.
    server.game.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{3}));
    tell(1, "six");
    for (const u32 game : {1u, 2u, 3u}) EXPECT_EQ(next(game), Heard({MailKind::kSet, ""})) << game;
    EXPECT_EQ(next(2), told("six"));
    EXPECT_EQ(next(3), told("six"));
    server.mail.box(2).send_as(kHub, MailKind::kTravel, Travel{1, 3, 2}, {}, std::move(t));  // ("three", "four", "five")
    server.mail.box(2).flush();
    EXPECT_EQ(next(1), arrival);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hub_read, 3u);  // (the overworld: "three", the setting, "six")
    ASSERT_TRUE(server.next(got));
    ASSERT_EQ(got.kind, MailKind::kFor);
    std::memcpy(&f, got.bytes.data(), sizeof f);
    EXPECT_EQ(static_cast<MailKind>(f.kind), MailKind::kSet);
    EXPECT_EQ(next(1), to_it("six"));
    // She leaves the server: nothing more is said to her.
    server.game.send_as(kHub, MailKind::kLeft, Left{seat, conn});
    tell(1, "seven");
    EXPECT_EQ(next(2), told("seven"));
    EXPECT_EQ(next(3), told("seven"));
    EXPECT_TRUE(read_mail(server.mail.box(1)).empty());
}

// A traveller that the roster does not know - of a seat that is nobody's, from a game that does not
// have the player, to a game there is none of, to the game it comes from - is a bug of the game that
// sent it: the hub hands it to nobody and its roster stays as it was.
TEST(HubJoins, ATravellerTheRosterDoesNotKnowIsDropped) {
    Server server(4, 3);
    Client client(server.net.r().port());
    client.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    const auto send_on = [&](u32 from, u32 to, u32 seat) {
        auto copy = std::make_unique<Traveller>();
        copy->seat = seat;
        copy->conn = t->conn;
        server.mail.box(from).send_as(kHub, MailKind::kTravel, Travel{to, 0, 0}, {}, std::move(copy));
        server.mail.box(from).flush();
    };
    send_on(2, 3, t->seat);      // the nether does not have it
    send_on(1, 1, t->seat);      // to itself
    send_on(1, 4, t->seat);      // there is no fourth game
    send_on(1, 0, t->seat);      // the hub is no game
    send_on(1, 2, t->seat + 1);  // nobody sits there
    // ...and then a word that does arrive, behind all of them: nothing else was handed to anybody.
    server.game.send_as(kHub, MailKind::kLeft, Left{t->seat, t->conn});
    server.game.flush();
    for (u32 tries = 0; tries < 5000 && server.online.load() != 0; ++tries)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(server.online.load(), 0u);
    for (const u32 game : {1u, 2u, 3u}) EXPECT_TRUE(read_mail(server.mail.box(game)).empty()) << game;
}

// ---------------------------------------------------------------------------- who may come in

namespace {

std::vector<u8> gate_word(Setting which, Uuid key, std::span<const u8> value) {
    SetHeader h{};
    h.setting = which;
    h.key_hi = key.hi, h.key_lo = key.lo;
    return word_with(h, value);
}
Ban ban_of(Uuid key, std::string_view who) {
    Ban ban;
    ban.key = key, ban.who = who, ban.source = "Server";
    return ban;
}
// The next kick that game is mailed, and what it is to say; empty: none came.
std::string next_kick(Server& server, ConnId& conn, u32 owner = kGame) {
    Got got;
    while (server.next(got, owner)) {
        if (got.kind != MailKind::kKick) continue;
        Kick kick;
        std::memcpy(&kick, got.bytes.data(), sizeof kick);
        conn = kick.conn;
        return std::string(got.bytes.begin() + sizeof kick, got.bytes.end());
    }
    return {};
}

}  // namespace

// Banned in the nether, by profile and by address: who is in the overworld is put out by the overworld's game, whoever comes back
// is turned away though its login was through, and the files say so.
TEST(HubAccess, ABanIsOfWhoeverItIsWhereverThatIs) {
    Server server(4, 2);
    Address home{};
    ASSERT_TRUE(parse_address("10.0.0.7", home));
    Client alice(server.net.r().port()), bob(server.net.r().port());
    alice.send(login(kAlice, "alice", "10.0.0.8:1000"));
    const std::unique_ptr<Traveller> a = server.arrival();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->known_as, "alice");
    bob.send(login(kBob, "bob", "10.0.0.7:1001"));
    const std::unique_ptr<Traveller> b = server.arrival();
    ASSERT_TRUE(b);
    Mail::Box& nether = server.mail.box(2);
    nether.send(kHub, MailKind::kSet, gate_word(Setting::kBanned, kAlice, ban_word(ban_of(kAlice, "alice"))));
    nether.flush();
    ConnId put_out{};
    EXPECT_EQ(next_kick(server, put_out), "multiplayer.disconnect.banned");
    EXPECT_EQ(put_out, a->conn);
    nether.send(kHub, MailKind::kSet, gate_word(Setting::kBannedIp, home, ban_word(ban_of(home, "10.0.0.7"))));
    nether.flush();
    EXPECT_EQ(next_kick(server, put_out), "multiplayer.disconnect.ip_banned");
    EXPECT_EQ(put_out, b->conn);
    // The door knows of both by the time the games have been told.
    const std::shared_ptr<const Door::Snapshot> door = server.shared.door().look();
    EXPECT_TRUE(door->access.bans.find(kAlice));
    EXPECT_TRUE(door->access.ip_bans.find(home));
    std::string said;
    Client again(server.net.r().port());
    again.send(login(kAlice, "alice", "10.0.0.9:1002"));
    ASSERT_TRUE(again.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.banned.reason"), std::string::npos);
    said.clear();
    Client other(server.net.r().port());
    other.send(login({3, 3}, "carol", "::ffff:10.0.0.7:1003"));
    ASSERT_TRUE(other.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.banned_ip.reason"), std::string::npos);
    EXPECT_EQ(server.online.load(), 2u);
    // Pardoned, the address lets her in.
    nether.send(kHub, MailKind::kSet, gate_word(Setting::kBannedIp, home, ban_word()));
    nether.flush();
    Client third(server.net.r().port());
    for (u32 i = 0; i < 5000 && server.shared.door().look()->access.ip_bans.size(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    third.send(login({3, 3}, "carol", "10.0.0.7:1004"));
    Got got;
    while (server.next(got) && got.kind != MailKind::kArrival) {}
    EXPECT_EQ(got.kind, MailKind::kArrival);
    server.end();
    EXPECT_NE(slurp(server.tmp.path + "/banned-players.json").find("\"name\": \"alice\""), std::string::npos);
    EXPECT_EQ(slurp(server.tmp.path + "/banned-ips.json"), "[]");
    EXPECT_NE(slurp(server.tmp.path + "/usercache.json").find("\"name\":\"carol\""), std::string::npos);
}

// The whitelist is switched on, and somebody is taken off it: who is not on it goes, an operator too - who may come back, which
// others may not.
TEST(HubAccess, TheWhitelistPutsOutWhoIsNotOnIt) {
    Access access;
    access.enforce_whitelist = true;
    access.whitelist.put({kAlice, "alice"});
    Server server(4, 1, std::move(access), {{kBob, "bob", 4, false}});
    Client alice(server.net.r().port()), bob(server.net.r().port());
    alice.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> a = server.arrival();
    ASSERT_TRUE(a);
    bob.send(login(kBob, "bob"));
    const std::unique_ptr<Traveller> b = server.arrival();
    ASSERT_TRUE(b);
    server.game.send(kHub, MailKind::kSet, setting(Setting::kUseWhitelist, 1, i64{1}));
    server.game.flush();
    ConnId put_out{};
    EXPECT_EQ(next_kick(server, put_out), "multiplayer.disconnect.not_whitelisted");
    EXPECT_EQ(put_out, b->conn);
    server.game.send_as(kHub, MailKind::kLeft, Left{b->seat, b->conn});
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kWhitelisted, kAlice, allowed_word(false, {})));
    server.game.flush();
    EXPECT_EQ(next_kick(server, put_out), "multiplayer.disconnect.not_whitelisted");
    EXPECT_EQ(put_out, a->conn);
    std::string said;
    Client carol(server.net.r().port());
    carol.send(login({3, 3}, "carol"));
    ASSERT_TRUE(carol.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.not_whitelisted"), std::string::npos);
    Client back(server.net.r().port());
    back.send(login(kBob, "bob"));
    Got got;
    while (server.next(got) && got.kind != MailKind::kArrival) {}
    EXPECT_EQ(got.kind, MailKind::kArrival);
    server.end();
    EXPECT_EQ(slurp(server.tmp.path + "/whitelist.json"), "[]");
    bool use = false, changed = false;  // ...and with the next start it is on
    ASSERT_TRUE(parse_door(slurp(server.tmp.path + "/access.json"), false, use, changed));
    EXPECT_TRUE(use);
}

// `/whitelist reload`: what is in the file by then, for every game - and what was changed while it was read is not lost; a file
// with a mistake in it is an empty list, and is put aside when the list is written.
TEST(HubAccess, TheWhitelistIsReadAgain) {
    Server server(4, 2);
    const std::string path = server.tmp.path + "/whitelist.json";
    const auto put_file = [&](std::string_view text) { std::ofstream(path, std::ios::binary) << text; };
    const auto next_list = [&](u32 owner) {
        std::vector<std::string> names{"(none came)"};
        Got got;
        while (server.next(got, owner)) {
            SetHeader h;
            if (got.kind != MailKind::kSet || got.bytes.size() < sizeof h) continue;
            std::memcpy(&h, got.bytes.data(), sizeof h);
            std::vector<Allowed> all;
            if (h.setting != Setting::kWhitelist) continue;
            EXPECT_EQ(h.from, 0u);
            EXPECT_TRUE(read_whitelist_word(std::span<const u8>(got.bytes).subspan(sizeof h), all));
            names.clear();
            for (const Allowed& a : all) names.push_back(a.who);
            std::sort(names.begin(), names.end());
            break;
        }
        return names;
    };
    put_file(R"([{"uuid":"00000000-0000-0001-0000-000000000001","name":"alice"}])");
    server.game.send(kHub, MailKind::kSet, setting(Setting::kReloadWhitelist, 1, i64{1}));
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kWhitelisted, kBob, allowed_word(true, "bob")));
    server.game.flush();
    const std::vector<std::string> both{"alice", "bob"};
    EXPECT_EQ(next_list(1), both);
    EXPECT_EQ(next_list(2), both);
    put_file("[{\"uuid\"");
    server.game.send(kHub, MailKind::kSet, setting(Setting::kReloadWhitelist, 1, i64{1}));
    server.game.flush();
    // (The file with both may still be on its way to the disk: then it is what is read, from memory - and it may land on this
    // one.)
    std::vector<std::string> now = next_list(1);
    for (u32 i = 0; i < 1000 && now == both; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        put_file("[{\"uuid\"");
        server.game.send(kHub, MailKind::kSet, setting(Setting::kReloadWhitelist, 1, i64{1}));
        server.game.flush();
        now = next_list(1);
    }
    EXPECT_TRUE(now.empty());
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kWhitelisted, kBob, allowed_word(true, "bob")));
    server.game.flush();
    server.end();
    EXPECT_EQ(slurp(path + ".unreadable"), "[{\"uuid\"");
    EXPECT_NE(slurp(path).find("bob"), std::string::npos);
}

// Banned behind its login, while it waits for a seat: whoever has its profile is still to make way. It is asked once more as it
// is given one (Hub::route), and is told why.
TEST(HubAccess, ABanWhileSomebodyWaitsForASeat) {
    Server server(4, 1);
    Client first(server.net.r().port()), second(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> a = server.arrival();
    ASSERT_TRUE(a);
    second.send(login(kAlice, "alice"));
    ConnId put_out{};
    EXPECT_EQ(next_kick(server, put_out), "multiplayer.disconnect.duplicate_login");  // (so the second is known to the hub)
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kBanned, kAlice, ban_word(ban_of(kAlice, "alice"))));
    server.game.send_as(kHub, MailKind::kLeft, Left{a->seat, a->conn});
    server.game.flush();
    std::string said;
    ASSERT_TRUE(second.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.banned.reason"), std::string::npos);
    EXPECT_TRUE(server.wait_online(0));
}

// `/whitelist reload`, and in the same breath somebody taken off the list: nobody is put out by the list of before. Who is on the
// new one stays; who is on neither goes.
TEST(HubAccess, NobodyIsPutOutByAListThatIsReadAgain) {
    Access access;
    access.enforce_whitelist = access.use_whitelist = true;
    access.whitelist.put({kAlice, "alice"});
    Server server(4, 2, std::move(access), {{kBob, "bob", 4, false}, {{3, 3}, "carol", 4, false}});
    Client bob(server.net.r().port()), carol(server.net.r().port());
    bob.send(login(kBob, "bob"));
    const std::unique_ptr<Traveller> b = server.arrival();
    ASSERT_TRUE(b);
    carol.send(login({3, 3}, "carol"));
    const std::unique_ptr<Traveller> c = server.arrival();
    ASSERT_TRUE(c);
    std::ofstream(server.tmp.path + "/whitelist.json") << R"([{"uuid":"00000000-0000-0002-0000-000000000002","name":"bob"}])";
    server.game.send(kHub, MailKind::kSet, setting(Setting::kReloadWhitelist, 1, i64{1}));
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kWhitelisted, kAlice, allowed_word(false, {})));
    server.game.flush();
    // The word of the reload, then the list, then who goes: carol alone.
    const auto next = [&](ConnId& out) {
        Got got;
        while (server.next(got)) {
            if (got.kind == MailKind::kKick) {
                Kick kick;
                std::memcpy(&kick, got.bytes.data(), sizeof kick);
                out = kick.conn;
                return Setting::kCount;
            }
            SetHeader h;
            if (got.kind != MailKind::kSet || got.bytes.size() < sizeof h) continue;
            std::memcpy(&h, got.bytes.data(), sizeof h);
            if (h.setting == Setting::kReloadWhitelist || h.setting == Setting::kWhitelist) return h.setting;
        }
        return Setting::kDifficulty;
    };
    ConnId put_out{};
    EXPECT_EQ(next(put_out), Setting::kReloadWhitelist);
    EXPECT_EQ(next(put_out), Setting::kWhitelist);
    EXPECT_EQ(next(put_out), Setting::kCount);
    EXPECT_EQ(put_out, c->conn);
    // ...and nobody else, up to a word that is said behind it all.
    server.game.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{1}));
    server.game.flush();
    for (Got got; server.next(got);) {
        if (got.kind == MailKind::kKick) {
            Kick kick;
            std::memcpy(&kick, got.bytes.data(), sizeof kick);
            EXPECT_EQ(kick.conn, c->conn);
        } else if (got.kind == MailKind::kSet) {
            SetHeader h{};
            std::memcpy(&h, got.bytes.data(), sizeof h);
            if (h.setting == Setting::kDifficulty) break;
        }
    }
}

// The games wait for the list behind a reload: there is one where there is no file too, and it is the one there was.
TEST(HubAccess, AReloadIsAnsweredWithoutAFile) {
    Access access;
    access.whitelist.put({kAlice, "alice"});
    Server server(4, 1, std::move(access), {});
    server.game.send(kHub, MailKind::kSet, setting(Setting::kReloadWhitelist, 1, i64{1}));
    server.game.flush();
    Got got;
    while (server.next(got)) {
        SetHeader h{};
        if (got.kind != MailKind::kSet || got.bytes.size() < sizeof h) continue;
        std::memcpy(&h, got.bytes.data(), sizeof h);
        if (h.setting != Setting::kWhitelist) continue;
        std::vector<Allowed> all;
        ASSERT_TRUE(read_whitelist_word(std::span<const u8>(got.bytes).subspan(sizeof h), all));
        ASSERT_EQ(all.size(), 1u);
        EXPECT_EQ(all[0].who, "alice");
        return;
    }
    FAIL() << "the games were not answered";
}

// `white-list` was changed in server.properties behind a command: what it is now is written at the start, so that the command has
// not the word again when the setting is what it was (Access.TheLastWordIsWhoeverSaidItLast).
TEST(HubAccess, ASettingThatWasChangedIsWritten) {
    Access access;
    access.door_is_old = true;
    Server server(4, 1, std::move(access), {});
    server.end();
    EXPECT_EQ(slurp(server.tmp.path + "/access.json"), door_json(false, false));
}

// Banned in the overworld as its traveller is in the mail to the nether: the nether is told to put it out, behind its arrival.
TEST(HubAccess, WhoIsBetweenTwoDimensionsIsPutOutWhereItArrives) {
    Server server(4, 2);
    Client alice(server.net.r().port());
    alice.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    auto copy = std::make_unique<Traveller>();
    copy->seat = t->seat;
    copy->conn = t->conn;
    server.game.send_as(kHub, MailKind::kTravel, Travel{2, 0, 0}, {}, std::move(copy));
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kBanned, kAlice, ban_word(ban_of(kAlice, "alice"))));
    server.game.flush();
    Got got;
    while (server.next(got, 2) && got.kind != MailKind::kArrival) EXPECT_NE(got.kind, MailKind::kKick);
    ASSERT_EQ(got.kind, MailKind::kArrival);
    ConnId put_out{};
    EXPECT_EQ(next_kick(server, put_out, 2), "multiplayer.disconnect.banned");
    EXPECT_EQ(put_out, t->conn);
}

// Banned while on the way to the nether, and sent back before the overworld has handed the kick back: it is the overworld's
// again, which is told once more - and finds the player in the mail ahead of it.
TEST(HubAccess, WhoIsSentThereAndBackIsPutOut) {
    Server server(4, 2);
    Client alice(server.net.r().port());
    alice.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    const auto send_on = [&](u32 from, u32 to) {
        auto copy = std::make_unique<Traveller>();
        copy->seat = t->seat;
        copy->conn = t->conn;
        server.mail.box(from).send_as(kHub, MailKind::kTravel, Travel{to, 0, 0}, {}, std::move(copy));
        server.mail.box(from).flush();
    };
    server.game.send(kHub, MailKind::kSet, gate_word(Setting::kBanned, kAlice, ban_word(ban_of(kAlice, "alice"))));
    server.game.flush();
    Got kick;
    while (server.next(kick) && kick.kind != MailKind::kKick) {}
    ASSERT_EQ(kick.kind, MailKind::kKick);
    send_on(1, 2);
    Got got;
    while (server.next(got, 2) && got.kind != MailKind::kArrival) {}
    ASSERT_EQ(got.kind, MailKind::kArrival);
    send_on(2, 1);
    while (server.next(got) && got.kind != MailKind::kArrival) {}
    ASSERT_EQ(got.kind, MailKind::kArrival);
    server.game.send(kHub, MailKind::kKick, kick.bytes);  // (Game::run_hub_kicks: it had her no more)
    server.game.flush();
    ConnId put_out{};
    EXPECT_EQ(next_kick(server, put_out), "multiplayer.disconnect.banned");
    EXPECT_EQ(put_out, t->conn);
    // Gone from the server, she is nobody's, and nothing goes round.
    server.game.send_as(kHub, MailKind::kLeft, Left{t->seat, t->conn});
    server.game.send(kHub, MailKind::kKick, kick.bytes);
    server.game.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{1}));
    server.game.flush();
    while (server.next(got) && got.kind != MailKind::kSet) EXPECT_NE(got.kind, MailKind::kKick);
    EXPECT_EQ(got.kind, MailKind::kSet);
}

// ServerOpList.canBypassPlayerLimit: a full server has a seat for the operator whose entry says so, and for nobody else.
TEST(HubAccess, AnOperatorMayComeIntoAFullServer) {
    Server server(1, 1, {}, {{kBob, "bob", 4, true}, {{3, 3}, "carol", 4, false}});
    Client alice(server.net.r().port()), carol(server.net.r().port()), bob(server.net.r().port());
    alice.send(login(kAlice, "alice"));
    ASSERT_TRUE(server.arrival());
    carol.send(login({3, 3}, "carol"));
    std::string said;
    ASSERT_TRUE(carol.read_to_the_end(said));
    EXPECT_NE(said.find("multiplayer.disconnect.server_full"), std::string::npos);
    bob.send(login(kBob, "bob"));
    const std::unique_ptr<Traveller> b = server.arrival();
    ASSERT_TRUE(b);
    EXPECT_EQ(b->seat, 1u);
    EXPECT_EQ(server.online.load(), 2u);
}

#endif  // !_WIN32
