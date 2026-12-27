// SPDX-License-Identifier: GPL-3.0-or-later
// What runs tests: GameTestRunner, GameTestTicker, GameTestInfo, GameTestBatchFactory, StructureGridSpawner, MultipleTestTracker,
// ReportGameListener and TestEnvironmentDefinition.Activation (net.minecraft.gametest.framework) of the 26.3 jar.
// docs/conventions/game-tests.md, "The runner".
//
// There is one run of tests at a time in the server (GameTestTicker.SINGLETON), and it is one object, which is in one game at a
// time: that of the dimension whose batch is under way. When the next batch is another dimension's the run goes there, where
// lines of commands are run (Game::have). Which one has it is TestsWord's to say (server/tests/word.hpp). A game without one asks
// a pointer a loop.
//
// **Whatever here may run a function, or ask another game, may come back to a run that was stopped meanwhile**: TestRun::stopped.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "server/game.hpp"
#include "server/tests/instance.hpp"
#include "server/tests/plan.hpp"
#include "server/tests/registry.hpp"
#include "text/text.hpp"
#include "worldgen/box.hpp"

namespace server {

// GameTestException, of the kinds that come up here.
struct TestError {
    enum Kind : u8 {
        kAssert,     // GameTestAssertException: `message`, with the tick
        kTimeout,    // GameTestTimeoutException
        kUnknown,    // UnknownGameTestException: what a function that is not there comes to
        kExhausted,  // ExhaustedAttemptsException, whose cause is the last failure (`cause`)
    } kind = kAssert;
    text::Text message;
    i32 tick = 0;
    std::string cause;

    text::Text description() const;  // what its block keeps (ReportGameListener.reportFailure)
    std::string said() const;        // getMessage, in English
    std::string root() const;        // Util.describeError: the message of what lies at the bottom of it
};

// GameTestInfo, of one that has its place.
struct RunningTest {
    PlannedTest plan;
    i32 tick = 0;
    bool chunks_there = false, started = false, done = false, by_blocks = false;
    worldgen::Box structure{}, room{};  // getStructureBoundingBox, getTestBoundingBox
    u32 turn = 0;                       // GameTestInfo.getRotation: its test's and its own
    u64 began_ns = 0, ran_ms = 0;
    std::optional<TestError> error;
    // Until it stands: what is to, as it was read when its room was measured, and the loop its room was emptied in. `fits`: there
    // is one, and room for it.
    TestBlockData data;
    Templates::Ptr what;
    bool fits = false;
    u64 emptied = 0;
};

// TestEnvironmentDefinition.Activation: what an environment has changed, and what there was.
struct TestActivation {
    const TestEnvironment* of = nullptr;
    std::vector<TestActivation> all;
    i64 clock = 0;
    u8 difficulty = 0;
    std::vector<std::pair<u32, i32>> rules;
    std::vector<u32> timelines;
    TestEnvironment::Weather weather = TestEnvironment::kClear;
};

// Who the run's answers speak of: CommandSourceStack.getPlayer, or nobody, and where that is.
struct TestAsker {
    bool player = false;
    Uuid uuid{};
    u32 dimension = 0;
    double x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0;
    entity::Handle entity = 0;  // 0: it has left the server
    std::string name;           // ...where it was called this
};

// GameTestRunner, and what it, its batches and its listeners keep.
struct TestRun {
    struct Report {  // ReportGameListener
        i64 attempts = 0, successes = 0;
    };
    struct Grid {  // StructureGridSpawner.DimensionGridState
        bool begun = false;
        proto::BlockPos first{}, next{};
        i32 z0 = 0, z1 = 0;  // of rowBounds, as an AABB has them: the upper end is a block further
        i32 in_row = 0;
    };

    u32 number = 0;  // TestsWord::claim
    cmd::Source source;
    TestAsker asker;
    // StructureGridSpawner: how many beside one another; `clears`: what stood in it goes with every batch.
    i32 per_row = 8;
    bool grid_clears = false;
    bool all_in_grid = false;  // existingStructureSpawner is the grid too
    bool halts_on_error = false, clears_between = false;
    usize most_in_batch = 50;  // GameTestBatchFactory.MAX_TESTS_PER_BATCH

    std::vector<TestBatch> batches;
    usize at = 0;                    // the batch that is under way
    std::vector<PlannedTest> again;  // scheduledForRerun
    std::vector<Report> reports;
    std::vector<Grid> grids = std::vector<Grid>(dimension_count());
    std::vector<RunningTest> now;  // the tests of the batch
    usize open = 0;                // ...that are not done yet
    std::optional<TestActivation> environment;

    // MultipleTestTracker, of all of them; TestSummaryDisplayer.dimensions, in the order they came.
    u64 total = 0, done = 0, failed = 0, failed_optional = 0;
    std::vector<u32> dimensions;

    enum Step : u8 {
        kNext,    // the next batch is to begin, or nothing is left
        kClears,  // rooms of the last one are emptied
        kGoes,    // it is the next batch's dimension that it has to be in
        kOpens,   // rooms are measured and emptied, one behind the other
        kBuilds,  // ...all of them are: their structures are set down together, and it begins
        kRuns,
    } step = kNext;
    std::vector<std::pair<worldgen::Box, proto::BlockPos>> rooms;  // kClears: each, and its block
    bool breaks = false;                                           // ...which goes as well
    usize place = 0;                                               // which of the rooms, or of the batch's tests
    bool opened = false;                                           // kOpens: that one's block stands
    std::optional<RunningTest> opening;                            // ...and this is that one
    u64 cleared = 0;                                               // rows of its room

    bool stopped = false;  // GameTestTicker.clear: nothing of it goes on
};

struct Game::TestRunner {
    // GameTestTicker.clear: whatever runs, here or in another dimension, is over; what its environment changed is put back.
    static void stop(Game& g);
    // TestCommand.trackAndStartRunner: the first batch is set up, as far as that goes in one tick. False: that dimension does not
    // tick, or somebody else has begun one at this moment.
    static bool begin(Game& g, std::shared_ptr<TestRun> run);
    // GameTestRunner.Builder.fromInfo(tests).newStructureSpawner(new StructureGridSpawner(.., per_row, false)).build(), begun.
    static bool start(Game& g, const cmd::Source& source, std::vector<PlannedTest> tests, i32 per_row);
    // Once a loop, where lines are run, while there is one here. `runs`: the game does (TickRateManager.runsNormally).
    static void tick(Game& g, bool runs);
    static bool unsettled(const Game& g);  // it is being set up: a server that nobody is on loops for it

    // ---- what the command asks as well (server/commands/test.cpp)
    static TestAsker asker_of(Game& g, const cmd::Source& source);
    static TestAsker asker_now(Game& g, const TestAsker& was);  // where that one is by now
    // Heightmap.WORLD_SURFACE at (x, z) in that dimension, its chunk brought. False: that dimension does not tick.
    static bool surface(Game& g, u32 dimension, i32 x, i32 z, i32& y);
    // TestCommand.outputPlayerCoordinates, outputTestCoordinates
    static void tell_player_place(Game& g, const cmd::Source& source, const TestAsker& asker, const std::vector<u32>& dimensions);
    static void tell_test_places(Game& g, const cmd::Source& source, const TestAsker& asker, const std::vector<u32>& dimensions);

  private:
    using Run = std::shared_ptr<TestRun>;
    static void stop_here(Game& g);
    static void adopt(Game& g, Run& run);
    static void set_up(Game& g, const Run& run);
    static bool next(Game& g, const Run& run);
    static bool clear_rooms(Game& g, TestRun& run, i64& left);
    static bool goes(Game& g, const Run& run);
    static bool open_rooms(Game& g, TestRun& run, i64& left);
    static bool corner_of(Game& g, TestRun& run, TestRun::Grid& grid);
    static bool build(Game& g, const Run& run);
    static void begin_batch(Game& g, const Run& run);
    static void speaks(Game& g, TestRun& run);
    static void over(Game& g, const Run& run);

    static void tick_test(Game& g, TestRun& run, RunningTest& t);
    static void start_test(Game& g, RunningTest& t);
    static void check_blocks(Game& g, RunningTest& t);
    static void succeed(Game& g, RunningTest& t);
    static void fail(RunningTest& t, text::Text message, TestError::Kind kind = TestError::kAssert);
    static void finish(RunningTest& t);
    static void passed(Game& g, TestRun& run, RunningTest& t);
    static void failed(Game& g, TestRun& run, RunningTest& t);
    static void retry(Game& g, TestRun& run, RunningTest& t, bool passed);
    static void rerun(TestRun& run, const RunningTest& t);
    static void report_passed(Game& g, RunningTest& t, const std::string& text);
    static void report_failure(Game& g, RunningTest& t, const TestError& error);
    static void count(Game& g, TestRun& run, const RunningTest& t);
    static void let_chunks_go(Game& g);
    static void say(Game& g, text::Color color, const std::string& text);

    static TestActivation activate(Game& g, const TestEnvironment& e);
    static void put_back(Game& g, const TestActivation& a);
    static void end_environment(Game& g, TestRun& run);
    static void run_function(Game& g, const std::string& id);
};

}  // namespace server
