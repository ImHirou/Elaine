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

// This server's own: a line that is answered later says so, and it all has an end.
TEST(TraceFile, WhatIsAnsweredLaterSaysSo) {
    TraceFile f(base::kNoFile);
    f.command(1, "save-all");
    f.said("Saving the game (this may take a moment!)");
    f.later();
    f.returned(1, "save-all", 1);
    EXPECT_EQ(f.text(),
              "        [C] save-all\n"
              "            [M] Saving the game (this may take a moment!)\n"
              "            [L] not waited for: who asked for this trace is told what it comes to\n"
              "        [R = 1] save-all\n");
}

TEST(TraceFile, EndsAtSixtyFourMebibytes) {
    const Folder folder;
    const std::string path = (folder.at / "trace.txt").string();
    {
        TraceFile f(base::open_file(path.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenTruncate));
        for (u32 i = 0; i < 65535; ++i) f.error("x");  // (one line that has forked: 8.6 GB)
        f.command(1, "say never");
    }
    const auto size = std::filesystem::file_size(path);
    EXPECT_GE(size, TraceFile::kMost);
    EXPECT_LT(size, TraceFile::kMost + (u64{1} << 20));
    std::ifstream in(path, std::ios::binary);
    in.seekg(-80, std::ios::end);
    const std::string end(std::istreambuf_iterator<char>(in), {});
    EXPECT_TRUE(end.ends_with("\n[this trace has come to 64 MiB and ends here: what it followed goes on]\n")) << end;
}

// ---------------------------------------------------------------------------- a run that is followed

TEST(RunTrace, FollowsItsFunctionsAndWhateverComesBehind) {
    Rig rig;
    std::string text;
    rig.follows = [&] { return std::make_unique<Writes>(text); };
    rig.function("f", {"n 7", "call g", "as 2 | fail", "return 3"});
    rig.function("g", {"fail", "say deep"});
    // (Who called it is told of each line of what is followed - it is `function` that clears its source's callback, for g here -,
    // and of none that it is what the command came to.)
    EXPECT_EQ(rig.of("trace f g"),
              (Log{"a*: n 7", "told = 7", "a*: fail (nobody asks)", "a* is told: it cannot be done", "a*: say deep (nobody asks)",
                   "a*1: fail", "told = failed", "a*2: fail", "told = failed", "told = 3", "a*: fail", "told = failed",
                   "a* is told: it cannot be done", "a*: say deep", "told = 1", "a is told of what was followed = 6"}));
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
    EXPECT_EQ(rig.of("trace f"), (Log{"a* is told: followed already", "told = failed", "a*: say on", "told = 1",
                                      "a is told of what was followed = 2"}));
    EXPECT_EQ(made, 1u);
    EXPECT_EQ(rig.of("return run | trace f"), (Log{"a is told: not behind return run", "told = failed"}));
    EXPECT_EQ(rig.of("trace ?"), (Log{"a is told: unknown function", "told = failed"}));
    EXPECT_EQ(made, 1u);
    // Of a tag that holds none, and of a macro, which has nothing to be filled in with: there is an answer all the same.
    EXPECT_EQ(rig.of("trace -"), (Log{"a is told of what was followed = 0"}));
    EXPECT_EQ(rig.of("trace broken g"),
              (Log{"a is told: broken", "a*: say no", "told = 1", "a is told of what was followed = 1"}));
    // The first of several is followed, and who comes behind it is refused.
    EXPECT_EQ(rig.of("as 2 | trace g"), (Log{"told = failed", "a1*: say no", "told = 1", "a1 is told of what was followed = 1"}));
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
    d.under_way = 5'012'000'000;
    r.stood = {{"minecraft:the_nether", 7'500'000'000, false}, {"minecraft:the_end", 20'000'000'000, true}};
    r.threads = {{"tick-overworld", 5'000'000'000, 2'000'000}};
    const std::string text = profile::text_of(r);
    const auto has = [&](std::string_view what) { EXPECT_NE(text.find(what), std::string::npos) << what << "\n" << text; };
    has("Time span: 10000 ms\nTick span: 200 ticks\n// This is approximately 20.00 ticks per second. It should be 20 ticks per "
        "second\n");
    has("minecraft:the_nether: at one loop for 7.500 s when this was written, and so in no table below\n");
    has("minecraft:the_end: at one loop for at least 20.000 s when this was written, and so in no table below\n");
    has("It was at a loop as this began, which took 5012.000 ms in all and is in none of what follows\n");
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

TEST(Profile, AFilesNameIsMadeFit) {
    EXPECT_EQ(profile::fit_name("2026-12-27_04.05.06-saves/world:1-26.3", ".zip"), "2026-12-27_04_05_06-saves_world_1-26_3");
    // As long as a name may be with a number and the ending, and never half a letter.
    const std::string long_one = profile::fit_name(std::string(400, 'y'), ".zip");
    EXPECT_EQ(long_one.size(), 255 - std::string_view(" (9999).zip").size());
    std::string letters;
    for (u32 i = 0; i < 200; ++i) letters += "\u0436";
    const std::string whole = profile::fit_name("a" + letters, ".zip");
    EXPECT_EQ(whole.size() % 2, 1u);
    EXPECT_GT(whole.size(), 230u);
    EXPECT_EQ(profile::file_time(1'800'000'000).size(), std::string_view("yyyy-MM-dd_HH.mm.ss").size());
}

TEST(Profile, AFileIsNobodyElses) {
    const Folder folder;
    const std::string dir = folder.at.string();
    std::vector<std::string> names(3);
    for (std::string& name : names) {
        const base::File f = profile::new_file(dir, "a", ".txt", name);
        ASSERT_GE(f, 0);
        base::close_file(f);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"a.txt", "a (1).txt", "a (2).txt"}));
    std::string none;
    EXPECT_LT(profile::new_file(dir + "/nowhere", "a", ".txt", none), 0);
    // (The longest there is.)
    const base::File f = profile::new_file(dir, profile::fit_name(std::string(400, 'y'), ".zip"), ".zip", none);
    ASSERT_GE(f, 0);
    base::close_file(f);
}

// A sprint: what is over the most that is kept is counted, and said.
TEST(Profile, LoopsOverTheMostAreCounted) {
    profile::Laps laps;
    for (u64 i = 1; i <= profile::kMostLoops + 5; ++i) laps.begin(i * 10), laps.close(i * 10 + 10);
    EXPECT_EQ(laps.of.loops.size(), profile::kMostLoops);
    EXPECT_EQ(laps.of.loops_over, 5u);
    profile::Report r;
    r.ns = 10'000'000'000;
    laps.of.name = "minecraft:overworld";
    r.dimensions.push_back(std::move(laps.of));
    const std::string text = profile::text_of(r);
    EXPECT_NE(text.find("65541 loops"), std::string::npos);
    EXPECT_NE(text.find("(the last 5 of them are counted here and nowhere below)"), std::string::npos);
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
    // (The third is late: it may be the slow one, and is waited for as long as the floor would be.)
    EXPECT_FALSE(r.take(20 * kSecond).has_value());
    const auto whole = r.take(21 * kSecond + 1);
    ASSERT_TRUE(whole.has_value());
    ASSERT_EQ(whole->dimensions.size(), 2u);
    EXPECT_EQ(whole->dimensions[0].name, "overworld");
    ASSERT_EQ(whole->missing.size(), 1u);
    EXPECT_EQ(whole->missing[0].dimension, 1u);
    EXPECT_EQ(whole->missing[0].ns, 20 * kSecond + 1);  // (since the recording began: it has begun no loop since)
    EXPECT_TRUE(whole->missing[0].since_before);
    EXPECT_FALSE(r.waits());

    // The next, ended by a word; one that stands says since when it is at its loop.
    r.start(who);
    EXPECT_EQ(r.look(true, 30 * kSecond).round, 2u);
    EXPECT_FALSE(r.over(31 * kSecond, 1).has_value());
    r.loop_began(0, 31 * kSecond);
    r.finish();
    EXPECT_TRUE(r.over(32 * kSecond, 1).has_value());
    const auto late = r.take(42 * kSecond);
    ASSERT_TRUE(late.has_value());
    ASSERT_EQ(late->missing.size(), 1u);
    EXPECT_EQ(late->missing[0].ns, 11 * kSecond);
    EXPECT_FALSE(late->missing[0].since_before);
}
