// SPDX-License-Identifier: GPL-3.0-or-later
// What a server leaves out of itself (docs/conventions/options.md): dimensions it does not run, and what is then not made for
// them
// - rings, ports, clocks nobody owns -; the hub of one that nobody is on, which lets its games stand; and a world that is read
// and never written.
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "base/live.hpp"
#include "base/platform.hpp"
#include "base/workers.hpp"
#include "proto/frame.hpp"
#include "server/dimensions.hpp"
#include "server/hub.hpp"
#include "server/options.hpp"
#include "server/save/files.hpp"
#include "server/save/world_info.hpp"
#include "server/setting.hpp"
#include "temp_dir.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

using namespace server;
namespace blk = proto::gen::block;
namespace fs = std::filesystem;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Every file under a directory, and what is in it.
std::map<std::string, std::string> all_of(const std::string& dir) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(dir))
        out[entry.path().generic_string()] = entry.is_directory() ? "/" : slurp(entry.path().generic_string());
    return out;
}

DimensionSet without(bool nether, bool end) {
    Options o;
    o.dimensions.nether = nether, o.dimensions.end = end;
    return dimensions_of(o);
}

std::vector<u32> listed(DimensionSet set) {
    std::vector<u32> out;
    for (const u32 d : set) out.push_back(d);
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------- which dimensions there are

TEST(LeftOut, TheDimensionsAServerRuns) {
    EXPECT_EQ(listed(without(true, true)), (std::vector<u32>{0, 1, 2}));
    EXPECT_EQ(listed(without(false, true)), (std::vector<u32>{0, 2}));
    EXPECT_EQ(listed(without(true, false)), (std::vector<u32>{0, 1}));
    EXPECT_EQ(listed(without(false, false)), (std::vector<u32>{0}));
    EXPECT_EQ(without(true, true), DimensionSet());
    EXPECT_EQ(DimensionSet(0), without(false, false));  // (the overworld always is there)

    const DimensionSet no_nether = without(false, true);
    EXPECT_EQ(no_nether.count(), 2u);
    EXPECT_TRUE(no_nether.has(kEndDimension));
    EXPECT_FALSE(no_nether.has(kNetherDimension));
    EXPECT_FALSE(no_nether.has(3));
    EXPECT_FALSE(no_nether.has(255));
    EXPECT_EQ(no_nether.named("minecraft:the_end"), kEndDimension);
    EXPECT_EQ(no_nether.named("minecraft:the_nether"), kNoDimension);
    EXPECT_EQ(no_nether.named("minecraft:nowhere"), kNoDimension);
    // As owners of rings: the hub, and a game's number is what it always is.
    EXPECT_EQ(no_nether.owners(), 0b1011u);
    EXPECT_EQ(DimensionSet::of_owners(no_nether.owners()), no_nether);

    // Those of data packs run whatever is left out of the three: who wants none of them takes the pack away. (A table of five.)
    std::vector<DimensionRow> rows(std::begin(kOwnDimensions), std::end(kOwnDimensions));
    const std::vector<std::string> names{"x:arena", "x:moon"};
    for (const std::string& name : names) rows.emplace_back(kOwnDimensions[0]).name = name;
    base::LiveTables tables;
    base::LiveRows made;
    std::string err;
    ASSERT_TRUE(lay_dimensions(std::move(rows), names, made, err)) << err;
    tables.apply(made.patches());
    EXPECT_EQ(listed(without(true, true)), (std::vector<u32>{0, 1, 2, 3, 4}));
    EXPECT_EQ(without(true, true), DimensionSet());
    EXPECT_EQ(listed(without(false, true)), (std::vector<u32>{0, 2, 3, 4}));
    EXPECT_EQ(listed(without(false, false)), (std::vector<u32>{0, 3, 4}));
    EXPECT_EQ(without(false, true).owners(), 0b111011u);
    EXPECT_EQ(without(false, false).named("x:moon"), 4u);
    EXPECT_EQ(without(false, false).named("minecraft:the_end"), kNoDimension);
}

// The end's clock runs on where there is no end: a clock is the server's.
TEST(LeftOut, AClockWhoseDimensionIsNotThereIsTheOverworlds) {
    const u32 the_ends = find_clock("minecraft:the_end");
    EXPECT_EQ(clock_owner(the_ends, without(false, true)), kEndDimension);
    EXPECT_EQ(clock_owner(the_ends, without(true, false)), kOverworldDimension);
    EXPECT_EQ(clock_owner(find_clock("minecraft:overworld"), without(false, false)), kOverworldDimension);
}

TEST(LeftOut, MailGoesByTheOwnersThereAre) {
    Mail mail(owner_count(), 1u << 16, without(false, true).owners());
    Mail::Box &hub = mail.box(kHub), &end = mail.box(owner_of_dimension(kEndDimension));
    EXPECT_TRUE(hub.has(kHub) && hub.has(1) && hub.has(3));
    EXPECT_FALSE(hub.has(owner_of_dimension(kNetherDimension)));
    EXPECT_FALSE(hub.has(owner_count()));
    EXPECT_EQ(hub.sent(), 0u);
    hub.send(owner_of_dimension(kEndDimension), MailKind::kStop);
    end.send(kHub, MailKind::kReady);
    EXPECT_EQ(hub.sent(), 1u);
    hub.flush(), end.flush();
    u32 read = end.read(kHub, Mail::kEverything,
                        [](MailKind kind, std::span<const u8>, std::unique_ptr<Parcel>&) { EXPECT_EQ(kind, MailKind::kStop); });
    read += hub.read(3, Mail::kEverything,
                     [](MailKind kind, std::span<const u8>, std::unique_ptr<Parcel>&) { EXPECT_EQ(kind, MailKind::kReady); });
    EXPECT_EQ(read, 2u);
    // One that is not there has sent nothing: whoever goes through all the numbers may ask it.
    EXPECT_EQ(hub.read(owner_of_dimension(kNetherDimension), Mail::kEverything,
                       [](MailKind, std::span<const u8>, std::unique_ptr<Parcel>&) {}),
              0u);
    EXPECT_TRUE(mail.has(3) && !mail.has(2) && !mail.has(77));
}

TEST(LeftOut, WorkersServeTheOwnersThereAre) {
    base::WorkerPool pool(2, owner_count(), "work", without(false, true).owners());
    base::Workers one(pool, 1), three(pool, 3);
    u32 done = 0;
    for (u32 i = 0; i < 100; ++i)
        for (base::Workers* w : {&one, &three}) {
            base::Task t;
            t.work = [](base::Task& task) { task.b = task.a + 1; };
            t.done = [](base::Task& task) { *static_cast<u32*>(task.ctx) += static_cast<u32>(task.b - task.a); };
            t.ctx = &done;
            t.a = i;
            w->submit(t);
        }
    one.drain(), three.drain();
    EXPECT_EQ(done, 200u);
}

// ---------------------------------------------------------------------------- what world.json says of what is left out

TEST(LeftOut, WorldJsonKeepsWhatIsNotRun) {
    WorldInfo info;
    WorldKept kept;
    kept.time.game_time = 900;
    // The nether has run and is left out: its time stays what it was. The end never has: it begins at the overworld's, whenever
    // that is.
    kept.of(kNetherDimension).game_time = 700;
    kept.of(kNetherDimension).border.center_x = 12.5;
    std::string json = world_json(info, {}, kept);
    std::erase_if(json, [](char c) { return c == ' ' || c == '\n'; });
    EXPECT_NE(json.find("\"games\":{\"minecraft:the_nether\":700}"), std::string::npos) << json;
    EXPECT_NE(json.find("\"world_border\":{\"minecraft:the_nether\":{\"center_x\":12.5"), std::string::npos) << json;
}

namespace {

// A server's world, opened as main does.
struct Opened {
    Settings s;
    base::Workers workers{0};
    WorldInfo info;
    std::string err;
    bool ok = false;
    explicit Opened(const std::string& dir, bool world = true, bool players = true, bool nether = true) {
        s.level_name = dir;
        s.level_type = "minecraft:flat";
        s.level_seed = "5";
        s.options.saving.world = world, s.options.saving.players = players;
        s.options.dimensions.nether = nether;
        ok = open_world(s, workers, info, err);
    }
};

}  // namespace

// A world whose spawn is in a dimension that is left out has none - the overworld says where it begins - and has it still.
TEST(LeftOut, AWorldsSpawnInADimensionThatIsNotThereIsKept) {
    TempDir dir;
    {
        const Opened made(dir.path);
        ASSERT_TRUE(made.ok) << made.err;
    }
    std::string json = slurp(dir.path + "/world.json");
    json.insert(json.find('{') + 1,
                R"("spawn": [7, 40, -9], "spawn_angle": [90.0, 0.0], "spawn_dimension": "minecraft:the_nether",)");
    std::ofstream(dir.path + "/world.json", std::ios::binary) << json;
    {
        const Opened all(dir.path);
        ASSERT_TRUE(all.ok) << all.err;
        EXPECT_TRUE(all.info.spawn.has);
        EXPECT_EQ(all.info.spawn.dimension, kNetherDimension);
        EXPECT_FALSE(all.info.spawn_elsewhere.has);
    }
    const Opened less(dir.path, true, true, false);
    ASSERT_TRUE(less.ok) << less.err;
    EXPECT_FALSE(less.info.spawn.has);
    EXPECT_EQ(less.info.spawn.dimension, kOverworldDimension);
    EXPECT_TRUE(less.info.spawn_elsewhere.has);
    EXPECT_EQ(less.info.spawn_elsewhere.dimension, kNetherDimension);
    EXPECT_EQ(less.info.spawn_elsewhere.pos[2], -9);
}

// ---------------------------------------------------------------------------- a server nobody is on

namespace {

constexpr u64 kSecond = 1'000'000'000ull;

// A hub, and the games of the overworld and the end, which are the test's.
struct Quiet {
    TempDir tmp;
    Settings s;
    WorldInfo info;
    std::vector<std::unique_ptr<net::Reactor>> reactors;  // none
    Mail mail;
    std::atomic<u32> online{0};
    base::Workers io{1, &mail.bell(kHub), "hub-io"};
    Shared shared{0, info.kept};
    std::unique_ptr<Hub> hub;
    Mail::Box* games[2] = {&mail.box(1), &mail.box(3)};
    u64 now = kSecond;

    explicit Quiet(i32 seconds, u32 ring_bytes = 1u << 16) : mail(owner_count(), ring_bytes, without(false, true).owners()) {
        s.ops_file = tmp.path + "/ops.json";
        s.pause_when_empty_seconds = seconds;
        hub = std::make_unique<Hub>(s, reactors, mail, online, nullptr, info, io, shared, std::vector<Op>{});
        for (Mail::Box* game : games) game->send(kHub, MailKind::kReady);
        pass(0);
    }
    void pass(u64 later) {
        now += later;
        for (Mail::Box* game : games) game->flush();
        hub->pass(now);
    }
    void ended(u64 busy = 0) {
        for (Mail::Box* game : games) game->looped(), game->send_as(kHub, MailKind::kLoopEnded, LoopEnded{now, busy});
    }
    // What each was told of a pause, in order (the same of both): "1", "0"...
    std::string told() {
        std::string first, other;
        for (u32 i = 0; i < 2; ++i)
            games[i]->read(kHub, Mail::kEverything, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>&) {
                if (kind == MailKind::kPause && bytes.size() == 1) (i ? other : first) += static_cast<char>('0' + bytes[0]);
            });
        EXPECT_EQ(first, other);
        return first;
    }
    u32 begun() const {
        EXPECT_EQ(games[0]->begun(), games[1]->begun());
        return games[0]->begun();
    }
};

}  // namespace

// DedicatedServer's pause-when-empty-seconds: so long with nobody on, and the games are told; then a loop begins for what there
// is to do in one, and for nothing else.
TEST(Pause, AServerThatNobodyIsOnBeginsNoLoop) {
    Quiet q(60);
    for (Mail::Box* game : q.games) game->looped();
    q.pass(59 * kSecond);
    EXPECT_EQ(q.told(), "");
    q.pass(kSecond);
    EXPECT_EQ(q.told(), "1");
    // Each saves its world in that loop, which is not done with it: another begins.
    const u32 before = q.begun();
    q.ended(1);
    q.pass(0);
    EXPECT_EQ(q.begun(), before + 1);
    q.ended(1);
    q.pass(kSecond / 20);
    EXPECT_EQ(q.begun(), before + 2);
    q.ended();
    q.pass(kSecond / 20);
    EXPECT_EQ(q.begun(), before + 2);
    for (u32 i = 0; i < 100; ++i) q.pass(3600 * kSecond);
    EXPECT_EQ(q.begun(), before + 2);
    EXPECT_EQ(q.told(), "");
    // Something is mailed to one of them - here a rule that the other changed, as a line of the console would -: one loop, for
    // both.
    SetHeader h{};
    h.setting = Setting::kRandomTickSpeed;
    std::vector<u8> word(sizeof h + sizeof(i64));
    std::memcpy(word.data(), &h, sizeof h);
    q.games[0]->send(kHub, MailKind::kSet, word);
    q.pass(0);
    EXPECT_EQ(q.begun(), before + 3);
    q.ended();
    q.pass(kSecond / 20);
    EXPECT_EQ(q.begun(), before + 3);
}

// "|| tickRateManager.isSprinting()": a sprint ends the pause, and the time is counted anew behind it.
TEST(Pause, ASprintWakesIt) {
    Quiet q(5);
    q.pass(4 * kSecond);
    EXPECT_EQ(q.told(), "");
    q.pass(kSecond);
    EXPECT_EQ(q.told(), "1");
    q.ended();
    q.pass(0);
    q.ended();
    q.pass(0);
    const u32 asleep = q.begun();
    const auto pace = [&](i32 ticks) {
        SetHeader h{};
        h.setting = Setting::kPace;
        Pace p{};
        p.scheduled_sprint_ticks = p.remaining_sprint_ticks = ticks;
        p.sprint_by = 1;
        std::vector<u8> word(sizeof h + sizeof p);
        std::memcpy(word.data(), &h, sizeof h);
        std::memcpy(word.data() + sizeof h, &p, sizeof p);
        q.games[0]->send(kHub, MailKind::kSet, word);
    };
    pace(100);
    q.pass(kSecond);
    EXPECT_EQ(q.told(), "0");
    EXPECT_EQ(q.begun(), asleep + 1);
    q.pass(100 * kSecond);
    EXPECT_EQ(q.told(), "");
    pace(0);
    q.pass(0);
    q.pass(4 * kSecond);
    EXPECT_EQ(q.told(), "");
    q.pass(kSecond);
    EXPECT_EQ(q.told(), "1");
}

// A key of nought, or less, is a server that never stands.
TEST(Pause, NeverWhereItIsNotAsked) {
    for (const i32 seconds : {0, -1, INT32_MIN}) {
        Quiet q(seconds);
        for (u32 i = 0; i < 10; ++i) q.pass(3600 * kSecond);
        EXPECT_EQ(q.told(), "");
    }
    // ...and the most there can be is no less than that: some seventy years.
    Quiet q(INT32_MAX);
    for (u32 i = 0; i < 10; ++i) q.pass(3600 * kSecond);
    EXPECT_EQ(q.told(), "");
}

// More at once than the rings have room for - a file of commands piped into the console -: what waits for room is something for a
// game as well, and nobody sleeps before all of it has been read.
TEST(Pause, WhatFindsNoRoomInARingIsReadBeforeItSleeps) {
    Quiet q(1, 4 * Mail::kMaxBytes);
    q.pass(kSecond);
    q.ended();
    q.pass(0);
    q.ended();
    q.pass(0);
    EXPECT_EQ(q.told(), "1");
    u32 last = q.begun();
    constexpr u32 kWords = 2000;  // (seven rings' worth, to each)
    SetHeader h{};
    h.setting = Setting::kRandomTickSpeed;
    std::vector<u8> word(sizeof h + sizeof(i64));
    std::memcpy(word.data(), &h, sizeof h);
    for (u32 i = 0; i < kWords; ++i) q.games[0]->send(kHub, MailKind::kSet, word);
    ASSERT_FALSE(q.games[0]->settled());
    u32 heard[2] = {};
    for (u32 round = 0; round < 400; ++round) {
        q.pass(kSecond / 20);
        if (q.begun() == last) continue;
        last = q.begun();
        for (u32 i = 0; i < 2; ++i)  // (one that is led reads what was mailed before its loop, and nothing if it was not begun)
            q.games[i]->read(kHub, last, [&](MailKind kind, std::span<const u8>, std::unique_ptr<Parcel>&) {
                heard[i] += kind == MailKind::kSet;
            });
        q.ended();
    }
    EXPECT_EQ(heard[0], kWords);
    EXPECT_EQ(heard[1], kWords);
    for (u32 i = 0; i < 10; ++i) q.pass(kSecond);
    EXPECT_EQ(q.begun(), last);
}

// `/stop`, or a signal, while it stands: every game is begun, and reads that.
TEST(Pause, AServerThatStandsStops) {
    Quiet q(1);
    q.pass(kSecond);
    q.ended();
    q.pass(0);
    q.ended();
    q.pass(0);
    const u32 asleep = q.begun();
    q.told();
    q.games[0]->send(kHub, MailKind::kStopAsked);
    q.pass(3600 * kSecond);
    EXPECT_NE(q.games[0]->begun(), asleep);
    EXPECT_NE(q.games[1]->begun(), asleep);
    u32 stops = 0;
    for (Mail::Box* game : q.games)
        game->read(kHub, Mail::kEverything,
                   [&](MailKind kind, std::span<const u8>, std::unique_ptr<Parcel>&) { stops += kind == MailKind::kStop; });
    EXPECT_EQ(stops, 2u);
}

// ---------------------------------------------------------------------------- a world that is read and not written

TEST(ReadOnly, AWorldIsOpenedAndNothingOfItChanges) {
    TempDir dir;
    {
        const Opened made(dir.path);
        ASSERT_TRUE(made.ok) << made.err;
        // (That one that writes has it for itself is the scenarios' to say: fcntl's lock does not shut a process out by itself.)
        EXPECT_EQ(made.info.player_dir, dir.path + "/playerstate");
    }
    fs::remove_all(dir.path + "/playerstate");
    const auto before = all_of(dir.path);
    {
        const Opened a(dir.path, false, false), b(dir.path, false, false);
        ASSERT_TRUE(a.ok) << a.err;
        ASSERT_TRUE(b.ok) << b.err;
        EXPECT_FALSE(a.info.writes);
        EXPECT_EQ(a.info.dir, dir.path);
        EXPECT_EQ(a.info.seed, 5);
        EXPECT_TRUE(a.info.player_dir.empty());
    }
    EXPECT_EQ(all_of(dir.path), before);
    // The two are two: what is kept of players may be where the world is not written, and the other way about.
    {
        const Opened a(dir.path, false, true);
        ASSERT_TRUE(a.ok) << a.err;
        EXPECT_FALSE(a.info.player_dir.empty());
        EXPECT_GE(a.info.players_lock_fd, 0);  // (one owner of what is kept of a player, whoever runs the world)
    }
    // A lock file that is not there is not made, and the world is run all the same: the log says that nobody holds it.
    fs::remove(dir.path + "/session.lock");
    {
        const Opened a(dir.path, false, false);
        ASSERT_TRUE(a.ok) << a.err;
        EXPECT_LT(a.info.lock_fd, 0);
        EXPECT_FALSE(fs::exists(dir.path + "/session.lock"));
    }
    // One that is not there is as new, and is not made.
    const std::string none = dir.path + "/none";
    const Opened fresh(none, false, false);
    ASSERT_TRUE(fresh.ok) << fresh.err;
    EXPECT_FALSE(fs::exists(none));
    // A vanilla world is not one of ours until it has been written as such.
    const std::string vanilla = dir.path + "/vanilla";
    fs::create_directory(vanilla);
    std::ofstream(vanilla + "/level.dat") << "x";
    const Opened refused(vanilla, false, false);
    EXPECT_FALSE(refused.ok);
    EXPECT_NE(refused.err.find("saving.world"), std::string::npos) << refused.err;
}

TEST(ReadOnly, FilesAreReadAndNotWritten) {
    TempDir dir;
    base::Workers workers(1);
    const std::string path = dir.path + "/a.bin";
    const u8 one[] = {1}, two[] = {2, 2};
    {
        Files files(workers, false);
        files.write(path, one);
    }
    EXPECT_EQ(slurp(path), "\x01");
    // (What is written beside a file on its way into its place is this process's own.)
    EXPECT_NE(temporary_name(path), temporary_name(path + "2"));
    EXPECT_NE(temporary_name(path).find("." + std::to_string(base::process_id()) + "."), std::string::npos);
    Files files(workers, false, false);
    files.write(path, two);
    files.write(dir.path + "/b.bin", two);
    EXPECT_EQ(files.busy(), 0u);
    std::string read;
    files.read(path, &read, 0, [](void* ctx, u64, std::span<const u8> bytes, bool found) {
        *static_cast<std::string*>(ctx) = found ? std::string(bytes.begin(), bytes.end()) : "none";
    });
    files.finish();
    EXPECT_EQ(read, "\x01");
    EXPECT_FALSE(fs::exists(dir.path + "/b.bin"));
}

namespace {

// A floor of stone at the bottom of the world, and nothing else.
struct OneFloor final : world::ChunkGenerator {
    void generate(world::Chunk& c, world::SectionAllocator& a) override {
        std::vector<world::BlockState> states(world::Section::kVolume, world::kAir);
        std::fill_n(states.begin(), 256, static_cast<world::BlockState>(blk::kStone));
        for (u32 si = 0; si < c.sections_count; ++si) c.biome[si] = 0;
        c.sections[0].assign(a, states.data());
    }
    i32 sea_level() const override { return 0; }
    i32 spawn_height() const override { return 0; }
    bool is_flat() const override { return false; }
};

struct World {
    OneFloor gen;
    world::Dimension dim;
    World(const std::string& dir, bool writes)
        : dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression, nullptr, dir, false,
              writes) {}
    void put(i32 x, i32 z, u32 block) {
        dim.ticking(x >> 4, z >> 4);
        ASSERT_TRUE(dim.set_block(x, -60, z, static_cast<world::BlockState>(block)));
        dim.update_light();
        dim.end_tick();
    }
    u32 at(i32 x, i32 z) {
        dim.load(x >> 4, z >> 4);
        return dim.block(x, -60, z);
    }
    // As the game does it: what changed is saved, and all of it leaves.
    void leave() {
        std::vector<world::Chunk*> all;
        dim.for_each([&](world::Chunk& c) { all.push_back(&c); });
        for (world::Chunk* c : all)
            if (c->dirty) dim.save(*c, {});
        for (world::Chunk* c : all) dim.unload(*c);
        dim.stopped().clear();
        ASSERT_EQ(dim.chunk_count(), 0u);
    }
};

}  // namespace

// Two servers over one directory: what each changes stays its own, in memory, when its chunk leaves; and the files are as they
// were.
TEST(ReadOnly, WhatChangesIsKeptInMemory) {
    TempDir dir;
    {
        World made(dir.path, true);
        made.put(3, 3, blk::kGlowstone);
        made.leave();
        made.dim.store().finish();
    }
    const auto before = all_of(dir.path);
    ASSERT_FALSE(before.empty());
    World a(dir.path, false), b(dir.path, false);
    EXPECT_EQ(a.at(3, 3), blk::kGlowstone);
    EXPECT_EQ(b.at(3, 3), blk::kGlowstone);
    a.put(3, 3, blk::kStone);
    a.put(700, 3, blk::kStone);  // (of a region that has no file)
    a.leave();
    EXPECT_GT(a.dim.store().kept_bytes(), 0u);
    EXPECT_EQ(a.dim.store().waiting(), 0u);
    EXPECT_TRUE(a.dim.store().written(0, 0));  // (nobody is to wait for it)
    for (u64 tick = 1; tick < 2000; tick += 100) a.dim.pump(tick);
    a.dim.store().finish();
    EXPECT_FALSE(a.dim.store().busy());
    EXPECT_EQ(a.at(3, 3), blk::kStone);
    EXPECT_EQ(a.at(700, 3), blk::kStone);
    EXPECT_EQ(b.at(3, 3), blk::kGlowstone);
    // Again, over what was kept: it is the last that counts.
    a.put(3, 3, blk::kDiamondBlock);
    a.leave();
    EXPECT_EQ(a.at(3, 3), blk::kDiamondBlock);
    a.leave();
    b.leave();
    EXPECT_EQ(all_of(dir.path), before);
}

// ...so much of it and no more: what was saved first is as the disk has it again.
TEST(ReadOnly, WhatIsKeptHasABound) {
    TempDir dir;
    World w(dir.path, false);
    EXPECT_TRUE(fs::is_empty(dir.path));
    w.put(0, 0, blk::kGlowstone);
    w.leave();
    const usize one = w.dim.store().kept_bytes();
    ASSERT_GT(one, 0u);
    // (With each block come the chunks about it, which are new and are saved as well: as many every time.)
    w.dim.store().set_most_kept(one * 40);
    for (i32 i = 1; i < 200; ++i) {
        w.put(i * 160, 0, blk::kGlowstone);
        w.leave();
        ASSERT_LE(w.dim.store().kept_bytes(), one * 40) << i;
    }
    EXPECT_EQ(w.at(199 * 160, 0), blk::kGlowstone);
    EXPECT_EQ(w.at(0, 0), blk::kAir);
    EXPECT_TRUE(fs::is_empty(dir.path));
}

// Who is let go of is whose bytes were saved longest ago, however often they were saved before that.
TEST(ReadOnly, WhatWasSavedLastIsKeptLongest) {
    TempDir dir;
    OneFloor gen;
    base::Workers workers(0);
    world::ChunkStore store(workers, {-64, -4, 24, true}, gen, dir.path, false, false);
    const std::vector<u8> bytes(300, 7);
    store.save(1, 0, bytes);
    store.set_most_kept(2 * store.kept_bytes());
    store.save(2, 0, bytes);
    EXPECT_TRUE(store.keeps(1, 0) && store.keeps(2, 0));
    // (Again and again, which gives the same places on the heap out again: it is no address that tells which is which.)
    store.save(1, 0, bytes);
    store.save(1, 0, bytes);
    store.save(3, 0, bytes);
    EXPECT_TRUE(store.keeps(1, 0));
    EXPECT_FALSE(store.keeps(2, 0));
    EXPECT_TRUE(store.keeps(3, 0));
    store.save(-2, -1, std::vector<u8>(5000, 7));  // (more by itself than is kept: it is all there is then)
    EXPECT_TRUE(store.keeps(-2, -1));
    EXPECT_FALSE(store.keeps(1, 0) || store.keeps(3, 0));
    EXPECT_FALSE(store.busy());
}

// The nearest chunks that the files have, across regions; what is no region of this server's is passed by.
TEST(LeftOut, TheNearestChunksOfAWorldAreFound) {
    TempDir dir;
    EXPECT_TRUE(World(dir.path, true).dim.store().nearest_in_files(0, 0, 8).empty());
    {
        World made(dir.path, true);
        made.put(1600, 8, blk::kStone);     // chunk 100, 0
        made.put(-3200, 320, blk::kStone);  // chunk -200, 20
        made.leave();
        made.dim.store().finish();
    }
    std::ofstream(dir.path + "/r.0.0.rgn", std::ios::binary) << "this is no region file";
    std::ofstream(dir.path + "/r.2000000000.-7.rgn", std::ios::binary) << "nor is this in any world";
    const auto before = all_of(dir.path);
    World w(dir.path, true);
    const auto nearest = w.dim.store().nearest_in_files(0, 0, 8);
    ASSERT_EQ(nearest.size(), 8u);
    // (With each came the chunks about it.)
    EXPECT_TRUE(nearest[0].second == 0 && nearest[0].first > 90 && nearest[0].first <= 100) << nearest[0].first;
    for (usize i = 1; i < nearest.size(); ++i) {
        const auto away = [&](usize n) {
            return i64{nearest[n].first} * nearest[n].first + i64{nearest[n].second} * nearest[n].second;
        };
        EXPECT_LE(away(i - 1), away(i));
    }
    const auto there = w.dim.store().nearest_in_files(-200, 20, 1);
    ASSERT_EQ(there.size(), 1u);
    EXPECT_EQ(there[0], (std::pair<i32, i32>{-200, 20}));
    EXPECT_GT(w.dim.store().nearest_in_files(-200, 20, 100000).size(), 40u);
    EXPECT_TRUE(w.dim.store().nearest_in_files(0, 0, 0).empty());
    EXPECT_EQ(all_of(dir.path), before);
}

// A world that everybody has left gives back what its chunks lay in - if there is none in it, and not otherwise.
TEST(Pause, AWorldNobodyIsInKeepsNoMemory) {
    TempDir dir;
    World w(dir.path, true);
    w.put(0, 0, blk::kGlowstone);
    const usize held = w.dim.memory_bytes();
    w.dim.shrink();
    EXPECT_EQ(w.dim.memory_bytes(), held);
    EXPECT_EQ(w.at(0, 0), blk::kGlowstone);
    w.leave();
    w.dim.shrink();
    EXPECT_LT(w.dim.memory_bytes(), held);
    EXPECT_EQ(w.at(0, 0), blk::kGlowstone);
}
