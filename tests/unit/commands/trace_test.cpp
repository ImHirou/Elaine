// SPDX-License-Identifier: GPL-3.0-or-later
// `/debug function`: what the trace's file says (server/commands/trace_file.hpp), held against text put together by hand from
// DebugCommand.Tracer; who is told what of a run that is followed (server/commands/run_queue.hpp). And what `/perf` writes
// (server/profile.hpp): its arithmetic, its files, and when a recording begins and ends.
#include <gtest/gtest.h>
#include <yyjson.h>

#include <filesystem>
#include <fstream>

#include "run_rig.hpp"
#include "server/commands/trace_file.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/files.hpp"
#include "server/profile.hpp"

using namespace server;
using namespace run_rig;

namespace {

struct Writes final : run::Tracer {
    explicit Writes(std::string& to) : out(to) {}
    ~Writes() override { out = file.text(); }
    void on_command(u32 depth, std::string_view line) override { file.command(depth, line); }
    void on_return(u32 depth, std::string_view line, i32 result) override { file.returned(depth, line, result); }
    void on_error(std::string_view message) override { file.error(message); }
    void on_call(u32 depth, std::string_view f, u32 n) override { file.call(depth, f, n); }
    void on_traced(std::string_view f) override { file.begins(f); }
    std::string& out;
    TraceFile file{base::kNoFile};
};

struct Folder {
    Folder() : at(std::filesystem::temp_directory_path() / ("trace-test-" + std::to_string(base::process_id()))) {
        std::filesystem::create_directories(at);
    }
    ~Folder() { std::filesystem::remove_all(at); }
    std::filesystem::path at;
};

profile::Loop loop(u64 took_ms, u32 entities) {
    profile::Loop l;
    l.took = took_ms * 1'000'000, l.waited = 1'000'000;
    l.phase[static_cast<u32>(profile::Phase::kEntities)] = took_ms * 900'000;
    l.phase[static_cast<u32>(profile::Phase::kFlush)] = took_ms * 100'000;
    l.entities = entities, l.sent = 1000 * took_ms;
    return l;
}

}  // namespace

// ---------------------------------------------------------------------------- the trace's file

TEST(TraceFile, WhatACommandCameToStandsBehindIt) {
    TraceFile f(base::kNoFile);
    f.begins("a:b");
    f.call(0, "a:b", 2);
    f.command(1, "say hi");
    f.returned(1, "say hi", 1);
    f.command(1, "return 5");  // (of which nobody is told what it came to)
    f.command(0, "say on");
    f.returned(0, "say on", 1);
    EXPECT_EQ(f.text(),
              "a:b\n"
              "    [F] a:b size=2\n"
              "        [C] say hi -> 1\n"
              "        [C] return 5\n"
              "    [C] say on -> 1\n");
}

// "print(command)" and no more: whatever is told before its result ends the line, and the result has one of its own.
TEST(TraceFile, WhatWasSaidStandsBetween) {
    TraceFile f(base::kNoFile);
    f.command(1, "time query gametime");
    f.said("The game time is 7");
    f.returned(1, "time query gametime", 7);
    EXPECT_EQ(f.text(),
              "        [C] time query gametime\n"
              "            [M] The game time is 7\n"
              "        [R = 7] time query gametime\n");
}

// onError has no end of its line, and counts its indent on: "indentAndSave(this.lastIndent + 1)".
TEST(TraceFile, AnErrorHasNoEnd) {
    TraceFile f(base::kNoFile);
    f.command(1, "kill @e[tag=x]");
    f.error("No entity was found");
    f.said("No entity was found");
    f.error("again");
    f.command(1, "say x");
    EXPECT_EQ(f.text(),
              "        [C] kill @e[tag=x]\n"
              "            [E] No entity was found                [M] No entity was found\n"
              "                [E] again        [C] say x");
}

TEST(TraceFile, IsWrittenInPieces) {
    const Folder folder;
    const std::string path = (folder.at / "trace.txt").string();
    std::string all;
    {
        TraceFile f(base::open_file(path.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenTruncate));
        for (u32 i = 0; i < 20000; ++i) f.said(std::to_string(i)), all += "        [M] " + std::to_string(i) + "\n";
        EXPECT_LT(f.text().size(), usize{70} << 10);
    }
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(std::string(std::istreambuf_iterator<char>(in), {}) == all);
}

// ---------------------------------------------------------------------------- a run that is followed

TEST(RunTrace, FollowsItsFunctionsAndWhateverComesBehind) {
    Rig rig;
    std::string text;
    rig.follows = [&] { return std::make_unique<Writes>(text); };
    rig.function("f", {"n 7", "call g", "as 2 | fail", "return 3"});
    rig.function("g", {"fail", "say deep"});
    EXPECT_EQ(rig.of("trace f g"),
              (Log{"a*: n 7 (nobody asks)", "a*: fail (nobody asks)", "a* is told: it cannot be done",
                   "a*: say deep (nobody asks)", "a*1: fail (nobody asks)", "a*2: fail (nobody asks)", "a*: fail (nobody asks)",
                   "a* is told: it cannot be done", "a*: say deep (nobody asks)", "a is told of what was followed = 6"}));
    EXPECT_EQ(text,
              "f\n"
              "    [F] f size=4\n"
              "        [C] n 7 -> 7\n"
              "        [C] call g\n"
              "        [F] g size=2\n"
              "            [C] fail\n"
              "            [C] say deep -> 1\n"
              "        [C] as 2 | fail -> 0\n"
              "        [R = 0] as 2 | fail\n"
              "        [C] return 3g\n"  // (println(id) looks at no line that has not ended)
              "\n"
              "    [F] g size=2\n"
              "        [C] fail\n"
              "        [C] say deep -> 1\n");
    EXPECT_EQ(rig.queue.tracer(), nullptr);
    rig.function("before", {"trace g", "say after"});
    rig.of("call before");
    EXPECT_TRUE(text.ends_with("            [C] say deep -> 1\n        [C] say after -> 1\n")) << text;
}

TEST(RunTrace, IsRefusedInsideOfOneAndBehindReturnRun) {
    Rig rig;
    std::string text;
    u32 made = 0;
    rig.follows = [&] { return ++made, std::make_unique<Writes>(text); };
    rig.function("f", {"trace g", "say on"});
    rig.function("g", {"say no"});
    EXPECT_EQ(rig.of("trace f"),
              (Log{"a* is told: followed already", "a*: say on (nobody asks)", "a is told of what was followed = 2"}));
    EXPECT_EQ(made, 1u);
    EXPECT_EQ(rig.of("return run | trace f"), (Log{"a is told: not behind return run", "told = failed"}));
    EXPECT_EQ(rig.of("trace ?"), (Log{"a is told: unknown function", "told = failed"}));
    EXPECT_EQ(made, 1u);
    // Of a tag that holds none, and of a macro, which has nothing to be filled in with: there is an answer all the same.
    EXPECT_EQ(rig.of("trace -"), (Log{"a is told of what was followed = 0"}));
    EXPECT_EQ(rig.of("trace broken g"),
              (Log{"a is told: broken", "a*: say no (nobody asks)", "a is told of what was followed = 1"}));
    // The first of several is followed, and who comes behind it is refused.
    EXPECT_EQ(rig.of("as 2 | trace g"),
              (Log{"told = failed", "a1*: say no (nobody asks)", "a1 is told of what was followed = 1"}));
}

// ---------------------------------------------------------------------------- what is recorded

TEST(Profile, TheSpreadOfAHundred) {
    std::vector<u64> v;
    for (u64 i = 100; i > 0; --i) v.push_back(i);
    const profile::Spread s = profile::spread_of(v);
    EXPECT_DOUBLE_EQ(s.mean, 50.5);
    EXPECT_EQ(s.usual, 96u);  // (sorted[95])
    EXPECT_EQ(s.worst, 100u);
    std::vector<u64> one{7}, none;
    EXPECT_EQ(profile::spread_of(one).usual, 7u);
    EXPECT_EQ(profile::spread_of(none).worst, 0u);
}

TEST(Profile, ALoopIsClosedWhenTheNextBegins) {
    profile::Laps laps;
    laps.began = 1000;
    laps.close(1000);  // (none is open)
    EXPECT_TRUE(laps.of.loops.empty());
    laps.begin(2000);
    laps.end(profile::Phase::kMail, 2100);
    laps.end(profile::Phase::kCommands, 2400);
    laps.end(profile::Phase::kMail, 2450);  // (a phase that stands in two places)
    laps.now.took = 450;
    laps.close(5000);
    ASSERT_EQ(laps.of.loops.size(), 1u);
    const profile::Loop& l = laps.of.loops[0];
    EXPECT_EQ(l.at, 1000u);
    EXPECT_EQ(l.waited, 2550u);
    EXPECT_EQ(l.phase[static_cast<u32>(profile::Phase::kMail)], 150u);
    EXPECT_EQ(l.phase[static_cast<u32>(profile::Phase::kCommands)], 300u);
}

TEST(Profile, TheReportNamesTheSlowestLoop) {
    profile::Report r;
    r.version = "26.3";
    r.ns = 10'000'000'000, r.ticks = 200;
    profile::Dimension& d = r.dimensions.emplace_back();
    d.name = "minecraft:overworld", d.ns_per_tick = 50'000'000;
    for (u32 i = 0; i < 199; ++i) d.loops.push_back(loop(2, 10));
    d.loops.push_back(loop(40, 900));
    d.loops.back().at = 9'950'000'000;
    d.holds = {{"players", 3}};
    d.entity_types = {{"minecraft:cow", 7}};
    r.silent = {"minecraft:the_end"};
    r.threads = {{"tick-overworld", 5'000'000'000, 2'000'000}};
    const std::string text = profile::text_of(r);
    const auto has = [&](std::string_view what) { EXPECT_NE(text.find(what), std::string::npos) << what << "\n" << text; };
    has("Time span: 10000 ms\nTick span: 200 ticks\n// This is approximately 20.00 ticks per second. It should be 20 ticks per "
        "second\n");
    has("minecraft:the_end: it stood, and handed over nothing\n");
    has("200 loops, 20.00 a second; one has 50.00 ms at the pace that is set\n");
    has("a loop                            2.190      2.000     40.000    100.0\n");
    has("  entities                        1.971      1.800     36.000     90.0\n");
    has("  40.000 ms, 9.950 s in: entities 36.000, flush 4.000\n");
    has("tick-overworld                   5000.0       50.0            2.0\n");
    has("minecraft:cow");

    const std::string json = profile::json_of(r);
    yyjson_doc* const doc = yyjson_read(json.data(), json.size(), 0);
    ASSERT_NE(doc, nullptr) << json;
    yyjson_val* const of = yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(doc), "dimensions"));
    EXPECT_STREQ(yyjson_get_str(yyjson_obj_get(of, "name")), "minecraft:overworld");
    EXPECT_DOUBLE_EQ(yyjson_get_num(yyjson_ptr_get(of, "/loop/worst_ms")), 40.0);
    EXPECT_DOUBLE_EQ(yyjson_get_num(yyjson_ptr_get(of, "/phases/entities/mean_ms")), 1.971);
    EXPECT_DOUBLE_EQ(yyjson_get_num(yyjson_ptr_get(of, "/slowest/0/phases/flush")), 4.0);
    EXPECT_EQ(yyjson_get_uint(yyjson_ptr_get(of, "/entity_types/minecraft:cow")), 7u);
    yyjson_doc_free(doc);

    const std::string rows = profile::loops_of(d);
    EXPECT_TRUE(rows.starts_with("@tick,ticktime,wait,mail,packets,"));
    EXPECT_NE(rows.find("\r\n200,40000000,1000000,"), std::string::npos);
    EXPECT_EQ(std::count(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(rows.find('\r')), ','),
              std::count(rows.begin() + static_cast<std::ptrdiff_t>(rows.rfind("\r\n200,")), rows.end(), ','));
}

TEST(Profile, AnEmptyReportIsOne) {
    const profile::Report none;
    EXPECT_NE(profile::text_of(none).find("Tick span: 0 ticks"), std::string::npos);
    EXPECT_EQ(profile::json_of(none).front(), '{');
    EXPECT_EQ(profile::files_of(none).size(), 4u);
}

// The archive is read back by the one that reads a data pack's.
TEST(Profile, TheArchiveOpens) {
    const Folder folder;
    const std::string path = (folder.at / "a.zip").string();
    const std::vector<profile::Entry> files{
        {"system.txt", "a: b\n"}, {"server/long.txt", std::string(100000, 'x')}, {"server/none.txt", ""}};
    const std::vector<u8> bytes = profile::zip_of(files, 1'800'000'000);
    EXPECT_LT(bytes.size(), 2000u);
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    packs::PackFiles in;
    packs::Allowance may;
    std::string why;
    ASSERT_TRUE(in.open_archive(path, may, why)) << why;
    std::vector<packs::PackFile> list;
    in.list("", may, list, why);
    EXPECT_EQ(list.size(), files.size());
    for (const profile::Entry& e : files) {
        packs::PackFile at;
        std::string is;
        ASSERT_TRUE(in.find(e.name, at)) << e.name;
        ASSERT_TRUE(in.read(at, may, is, why)) << e.name << ": " << why;
        EXPECT_TRUE(is == e.bytes) << e.name;
    }
}

TEST(Profile, AFilesNameIsMadeFitAndNeverTaken) {
    const Folder folder;
    const std::string dir = folder.at.string();
    EXPECT_EQ(profile::available_name(dir, "2026-12-27_04.05.06-my/world:1-26.3", ".zip"),
              "2026-12-27_04_05_06-my_world_1-26_3.zip");
    std::ofstream(folder.at / "a.zip") << "x";
    std::ofstream(folder.at / "a (1).zip") << "x";
    EXPECT_EQ(profile::available_name(dir, "a", ".zip"), "a (2).zip");
    EXPECT_LE(profile::available_name(dir, std::string(400, 'y'), ".zip").size(), 255u);
    EXPECT_EQ(profile::file_time(1'800'000'000).size(), std::string_view("yyyy-MM-dd_HH.mm.ss").size());
}

TEST(Recorder, TheClockBeginsWithTheNextTick) {
    profile::Recorder r;
    EXPECT_FALSE(r.stop_clock(5).has_value());
    EXPECT_FALSE(r.waits());
    const u32 word = r.word();
    EXPECT_TRUE(r.start_clock());
    EXPECT_FALSE(r.start_clock());
    EXPECT_NE(r.word(), word);
    EXPECT_TRUE(r.waits());
    // Stopped before that tick: nothing, and it begins all the same.
    const auto none = r.stop_clock(7);
    ASSERT_TRUE(none.has_value());
    EXPECT_EQ(none->ns, 0u);
    EXPECT_EQ(none->ticks, 0u);
    EXPECT_FALSE(r.look(false, 90).clock);  // (another dimension's game has no part in it)
    EXPECT_TRUE(r.look(true, 100).clock);
    EXPECT_FALSE(r.start_clock());
    r.tick(), r.tick(), r.tick();
    const auto some = r.stop_clock(350);
    ASSERT_TRUE(some.has_value());
    EXPECT_EQ(some->ns, 250u);
    EXPECT_EQ(some->ticks, 3u);
    EXPECT_FALSE(r.look(true, 400).clock);
    EXPECT_FALSE(r.waits());
}

TEST(Recorder, ARecordingLastsTenSecondsAndIsPutTogether) {
    constexpr u64 kSecond = base::kNsPerSec;
    profile::Recorder r;
    cmd::Source who;
    who.name = "first";
    r.start(who);
    EXPECT_FALSE(r.recording());  // (isRecordingMetrics: not before the tick it begins with)
    who.name = "second";
    r.start(who);
    EXPECT_EQ(r.look(false, 1).round, 0u);
    const auto is = r.look(true, kSecond);
    EXPECT_EQ(is.round, 1u);
    EXPECT_TRUE(r.recording());
    EXPECT_EQ(r.look(false, 2 * kSecond).round, 1u);
    EXPECT_FALSE(r.over(11 * kSecond, 7).has_value());
    const auto over = r.over(11 * kSecond + 1, 7);
    ASSERT_TRUE(over.has_value());
    EXPECT_EQ(over->source.name, "second");
    EXPECT_EQ(over->ns, 10 * kSecond + 1);
    EXPECT_FALSE(r.recording());
    EXPECT_TRUE(r.waits());

    profile::Dimension end, overworld;
    end.name = "end", overworld.name = "overworld";
    r.hand(1, 2, std::move(end));
    r.hand(1, 0, std::move(overworld));
    r.hand(9, 1, {});  // (of no recording there is)
    EXPECT_FALSE(r.take(12 * kSecond).has_value());
    const auto whole = r.take(14 * kSecond);  // (one stands, and is waited for no longer)
    ASSERT_TRUE(whole.has_value());
    ASSERT_EQ(whole->dimensions.size(), 2u);
    EXPECT_EQ(whole->dimensions[0].name, "overworld");
    EXPECT_EQ(whole->missing, 2u);
    EXPECT_FALSE(r.waits());

    // The next, ended by a word.
    r.start(who);
    EXPECT_EQ(r.look(true, 20 * kSecond).round, 2u);
    EXPECT_FALSE(r.over(21 * kSecond, 1).has_value());
    r.finish();
    EXPECT_TRUE(r.over(21 * kSecond, 1).has_value());
}
