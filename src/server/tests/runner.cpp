// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/tests/runner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "proto/frame.hpp"
#include "server/commands/land.hpp"
#include "server/everyone.hpp"
#include "server/game_rules.hpp"
#include "server/save/tag_values.hpp"

namespace server {

using proto::BlockPos;
using text::Text;
using world::BlockState;
using worldgen::Box;
namespace gen = proto::gen;
namespace block_kind = proto::gen::block_kind;
namespace cb = proto::cb;

namespace {

// What a tick does of setting up: so many blocks of rooms are emptied, 50 to 70 ms of them (0.32 us a block over air, 0.54 over
// stone: a quick build on a laptop with other work on it, 2026-12-27). A batch of ordinary tests - fifty of ten blocks a side -
// is half of it, and stands in the tick it was asked for in, as in vanilla.
constexpr i64 kBlocksATick = 1 << 17;
constexpr i64 kATest = 256;  // ...and what one counts for beside its room

Text tr(std::string_view key) { return Text::translatable(key); }
Text brackets(Text inside) { return tr("chat.square_brackets").arg(std::move(inside)); }  // ComponentUtils.wrapInSquareBrackets

std::string number(const char* format, i64 a) {
    char out[48];
    std::snprintf(out, sizeof out, format, static_cast<long long>(a));
    return out;
}

// The chunks a box lies in, and those a block beside it: open to changes. What is not there is asked for, with all it needs.
bool chunks_open(world::Dimension& w, const Box& b) {
    bool all = true;
    for (i32 cz = (b.z0 - 1) >> 4; cz <= (b.z1 + 1) >> 4; ++cz)
        for (i32 cx = (b.x0 - 1) >> 4; cx <= (b.x1 + 1) >> 4; ++cx) {
            const world::Chunk* const c = w.find(cx, cz);
            if (LIKELY(c && c->ticking)) continue;
            all = false;
            for (i32 dz = -2; dz <= 2; ++dz)
                for (i32 dx = -2; dx <= 2; ++dx) w.request(cx + dx, cz + dz);
        }
    return all;
}

}  // namespace

// ---------------------------------------------------------------------------- what went wrong

Text TestError::description() const {
    if (kind == kAssert) return std::move(tr("test.error.tick").arg(message).arg(tick));
    return Text::literal(root());
}
std::string TestError::said() const { return kind == kAssert ? description().plain() : message.plain(); }
std::string TestError::root() const { return kind == kExhausted ? cause : said(); }

// ---------------------------------------------------------------------------- the world while they run

void Game::TestRunner::run_function(Game& g, const std::string& id) {
    if (id.empty()) return;
    if (!g.library_->function(id)) return LOG_ERROR("Test Batch failed for non-existent function %s", id.c_str());
    // "server.createCommandSourceStack().withPermission(GAMEMASTER).withSuppressedOutput().withLevel(level)"
    cmd::Source source = g.console_source();
    source.level = cmd::kGamemasters;
    source.silent = true;
    source.dimension = static_cast<u8>(g.dimension_);
    g.run_functions(std::span<const std::string>(&id, 1), source);
}

TestActivation Game::TestRunner::activate(Game& g, const TestEnvironment& e) {
    TestActivation was;
    was.of = &e;
    const auto weather = [&](TestEnvironment::Weather w) {
        if (w == TestEnvironment::kClear) return g.set_weather(100000, 0, false, false);
        g.set_weather(0, 100000, true, w == TestEnvironment::kThunder);
    };
    switch (e.kind) {
        case TestEnvironment::kAllOf:
            for (const auto& one : e.all) was.all.push_back(activate(g, *one));
            break;
        case TestEnvironment::kClockTime:
            was.clock = g.clocks_[e.clock].total_ticks;
            g.clocks_[e.clock].total_ticks = e.time, g.clocks_[e.clock].partial_tick = 0;
            g.clock_changed(e.clock);
            break;
        case TestEnvironment::kDifficulty:
            was.difficulty = static_cast<u8>(g.difficulty_);
            g.set_difficulty(static_cast<Difficulty>(e.difficulty));
            break;
        case TestEnvironment::kFunctions: run_function(g, e.setup); break;
        case TestEnvironment::kGameRules:
            for (const auto& [rule, value] : e.rules) was.rules.emplace_back(rule, g.game_rule(rule));
            for (const auto& [rule, value] : e.rules) g.put_game_rule(rule, value), g.tell_hub(kGameRules[rule].setting, value);
            break;
        case TestEnvironment::kTimelines:
            was.timelines = g.test_timelines_;
            g.test_timelines_ = e.timelines;
            g.update_sky_brightness();
            break;
        case TestEnvironment::kWeather:
            was.weather = g.thundering() ? TestEnvironment::kThunder
                          : g.raining()  ? TestEnvironment::kRain
                                         : TestEnvironment::kClear;
            weather(e.weather);
            break;
    }
    return was;
}

void Game::TestRunner::put_back(Game& g, const TestActivation& a) {
    const TestEnvironment& e = *a.of;
    switch (e.kind) {
        case TestEnvironment::kAllOf:
            for (usize i = a.all.size(); i-- > 0;) put_back(g, a.all[i]);
            break;
        case TestEnvironment::kClockTime:
            g.clocks_[e.clock].total_ticks = a.clock, g.clocks_[e.clock].partial_tick = 0;
            g.clock_changed(e.clock);
            break;
        case TestEnvironment::kDifficulty: g.set_difficulty(static_cast<Difficulty>(a.difficulty)); break;
        case TestEnvironment::kFunctions: run_function(g, e.teardown); break;
        case TestEnvironment::kGameRules:
            for (const auto& [rule, value] : a.rules) g.put_game_rule(rule, value), g.tell_hub(kGameRules[rule].setting, value);
            break;
        case TestEnvironment::kTimelines:
            g.test_timelines_ = a.timelines;
            g.update_sky_brightness();
            break;
        case TestEnvironment::kWeather:  // "level.resetWeatherCycle()", and what there was over all of that
            if (a.weather == TestEnvironment::kClear)
                g.set_weather(100000, 0, false, false);
            else
                g.set_weather(0, 100000, true, a.weather == TestEnvironment::kThunder);
            break;
    }
}

void Game::TestRunner::end_environment(Game& g, TestRun& run) {
    if (!run.environment) return;
    const TestActivation was = std::move(*run.environment);
    run.environment.reset();  // (first: a function of its own may stop the run)
    put_back(g, was);
    g.shared_.tests().changed({g.dimension_, g.sets_said_});
}

// ---------------------------------------------------------------------------- one run at a time

void Game::TestRunner::stop_here(Game& g) {
    if (!g.tests_ || g.shared_.tests().goes_on(g.tests_->number)) return;  // (somebody has begun another meanwhile)
    const Run run = std::move(g.tests_);
    g.tests_.reset();
    run->stopped = true;
    end_environment(g, *run);
}

void Game::TestRunner::stop(Game& g) {
    // (One that is on its way to a dimension, this one perhaps, finds there that it goes on no more: adopt.)
    const u32 where = g.shared_.tests().stop();
    if (g.tests_) return stop_here(g);
    if (LIKELY(where == TestsWord::kNowhere) || where == g.dimension_) return;
    u8 nothing = 0;
    g.have(where, +[](Game& there, u8&) { stop_here(there); }, nothing);
}

void Game::TestRunner::adopt(Game& g, Run& run) {
    if (!g.shared_.tests().goes_on(run->number)) {
        run->stopped = true;
        return;
    }
    g.tests_ = run;
    set_up(g, run);
}

bool Game::TestRunner::begin(Game& g, Run run) {
    if (run->batches.empty()) return true;
    const InOneGo whole(g);
    const u32 to = run->batches[0].tests[0].dimension;
    if (!g.shared_.tests().claim(to, run->number)) return false;  // (who begins one stops what runs first: another was quicker)
    if (!g.have(to, +[](Game& there, Run& what) { adopt(there, what); }, run)) {
        g.shared_.tests().over(run->number);
        return false;
    }
    run->source.listener.reset();  // (RCON has its answer when the line is done, and is told nothing of what comes later)
    return true;
}

bool Game::TestRunner::start(Game& g, const cmd::Source& source, std::vector<PlannedTest> tests, i32 per_row) {
    const Run run = std::make_shared<TestRun>();
    run->source = source;
    run->source.signing.reset();
    run->asker = asker_of(g, source);
    run->per_row = per_row;
    run->total = tests.size();
    run->reports.resize(tests.size());
    for (usize i = 0; i < tests.size(); ++i) tests[i].report = static_cast<u32>(i);
    run->batches = batches_of(tests, run->most_in_batch);
    return begin(g, run);
}

bool Game::TestRunner::unsettled(const Game& g) { return g.tests_ && g.tests_->step != TestRun::kRuns; }

// ---------------------------------------------------------------------------- a batch is set up (GameTestRunner.runBatch)

// As far as this tick goes. It may leave this game: whoever calls it asks nothing of `g.tests_` behind it.
void Game::TestRunner::set_up(Game& g, const Run& run) {
    const InOneGo whole(g);
    i64 left = kBlocksATick;
    bool on = true;
    while (on && !run->stopped) switch (run->step) {
            case TestRun::kNext: on = next(g, run); break;
            case TestRun::kClears: on = clear_rooms(g, *run, left); break;
            case TestRun::kGoes: on = goes(g, run); break;
            case TestRun::kOpens: on = open_rooms(g, *run, left); break;
            case TestRun::kBuilds: on = build(g, run); break;
            case TestRun::kRuns: return;
        }
}

// The next batch, or what comes behind the last. False: it is over.
bool Game::TestRunner::next(Game& g, const Run& r) {
    TestRun& run = *r;
    if (run.at >= run.batches.size()) {
        end_environment(g, run);
        if (run.stopped) return false;
        // runScheduledRerunTests
        if (run.again.empty()) return over(g, r), false;
        std::string names;
        for (usize i = 0; i < run.again.size() && names.size() < 1000; ++i) names += (i ? ", " : "") + run.again[i].test->id;
        LOG_INFO("Starting re-run of tests: %s", names.c_str());
        run.batches = batches_of(run.again, run.most_in_batch);
        run.again.clear();
        run.at = 0;
    }
    // "if (batchIndex > 0 && this.clearBetweenBatches)", and StructureGridSpawner.onBatchStart, which empties the same rooms -
    // here, where they stand, whichever dimension the next is in.
    run.rooms.clear();
    run.breaks = run.at > 0 && run.clears_between;
    if (run.breaks || run.grid_clears)
        for (const RunningTest& t : run.now)
            if (t.fits || run.breaks) run.rooms.emplace_back(t.room, t.plan.at);
    run.now.clear();
    run.open = 0;
    run.place = 0, run.cleared = 0;
    run.step = TestRun::kClears;
    return true;
}

bool Game::TestRunner::clear_rooms(Game& g, TestRun& run, i64& left) {
    for (; run.place < run.rooms.size(); ++run.place, run.cleared = 0) {
        const auto& [room, block] = run.rooms[run.place];
        if (TestBlocks::walkable(room) && (!chunks_open(g.world_, room) || !TestBlocks::clear_some(g, room, run.cleared, left)))
            return false;
        if (run.breaks) g.break_block(block, false);  // "level.destroyBlock(testInstanceBlockEntity.getBlockPos(), false)"
    }
    if (run.grid_clears)
        for (TestRun::Grid& grid : run.grids)
            if (grid.begun) grid.next = grid.first, grid.z0 = grid.first.z, grid.z1 = java_add(grid.first.z, 1), grid.in_row = 0;
    run.step = TestRun::kGoes;
    return true;
}

// To the dimension of the batch, if this is another. False: it is there now, and this game has it no more.
bool Game::TestRunner::goes(Game& g, const Run& r) {
    TestRun& run = *r;
    const u32 to = run.batches[run.at].tests[0].dimension;
    if (to != g.dimension_) {
        // What this one's environment has changed is put back before it goes. (Vanilla has the structures of the next batch set
        // down first.)
        end_environment(g, run);
        if (run.stopped) return false;
        g.tests_.reset();
        Run it = r;
        if (!g.shared_.tests().goes_to(run.number, to)) return run.stopped = true, false;
        if (g.have(to, +[](Game& there, Run& what) { adopt(there, what); }, it)) return false;
        g.shared_.tests().over(run.number);
        run.stopped = true;
        LOG_WARN("The tests of %s are not run: that dimension does not tick", std::string(kDimensions[to].name).c_str());
        speaks(g, run);
        g.command_failure(run.source, tr("argument.dimension.invalid").arg(Text::literal(kDimensions[to].name)));
        return false;
    }
    run.place = 0, run.cleared = 0, run.opened = false;
    run.opening.reset();
    run.step = TestRun::kOpens;
    return true;
}

namespace {
constexpr i32 kEdge = 30'000'000;
bool in_the_world(i32 x, i32 z) { return x >= -kEdge && x < kEdge && z >= -kEdge && z < kEdge; }
}  // namespace

// createTestPositionAround: three blocks to the south of who runs it, on the ground there. False: that chunk is on its way.
bool Game::TestRunner::corner_of(Game& g, TestRun& run, TestRun::Grid& grid) {
    if (LIKELY(grid.begun)) return true;
    if (run.asker.player)  // (as it stands now, if it is here)
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            if (g.players_[pi].uuid == run.asker.uuid)
                run.asker.x = g.ents_.x[pi], run.asker.y = g.ents_.y[pi], run.asker.z = g.ents_.z[pi];
    const i32 x = proto::floor_int(run.asker.x), z = proto::floor_int(run.asker.z);
    if (in_the_world(x, z) && !chunks_open(g.world_, {x, 0, z, x, 0, z})) return false;
    i32 y = 0;
    surface(g, g.dimension_, x, z, y);
    grid.begun = true;
    grid.first = grid.next = {x, y, java_add(z, 3)};
    grid.z0 = grid.first.z, grid.z1 = java_add(grid.first.z, 1);
    return true;
}

// createStructuresForBatch, as far as the rooms go: each has its place, its block, its chunks, and nothing in it. False: not all
// of them do yet.
bool Game::TestRunner::open_rooms(Game& g, TestRun& run, i64& left) {
    const TestBatch& batch = run.batches[run.at];
    for (; run.place < batch.tests.size(); ++run.place) {
        if (left <= 0) return false;
        TestRun::Grid& grid = run.grids[g.dimension_];
        const bool in_grid = run.all_in_grid || !batch.tests[run.place].stands;
        if (!run.opening) {
            if (in_grid && !corner_of(g, run, grid)) return false;
            // createTestInstanceBlock: what its block says, and where that lies. (A `/reload` may bring another structure while
            // its room is emptied: it is this one.)
            RunningTest& t = run.opening.emplace();
            t.plan = batch.tests[run.place];
            if (in_grid) t.plan.at = grid.next;
            t.plan.stands = true;
            t.what = g.shared_.templates().get(t.plan.test->structure);
            t.data.test = t.plan.test->id, t.data.rotation = t.plan.rotation;
            t.turn = (t.plan.test->rotation + t.plan.rotation) & 3;
            t.data.size[0] = t.what ? t.what->size.x : 1, t.data.size[1] = t.what ? t.what->size.y : 1;
            t.data.size[2] = t.what ? t.what->size.z : 1;
            t.structure = TestBlocks::structure_box(t.plan.at, t.data), t.room = TestBlocks::test_box(t.plan.at, t.data);
            t.fits = t.what && TestBlocks::walkable(t.room);
            // (It may just have been read.)
            if (t.what && !t.what->palettes.empty()) left -= static_cast<i64>(t.what->palettes[0].size());
        }
        RunningTest& t = *run.opening;
        const BlockPos at = t.plan.at;
        const bool in_world = in_the_world(at.x, at.z) && at.y >= g.world_.min_y() && at.y <= g.world_.max_y();
        if (in_world) {
            Box all = t.fits ? t.room : Box{at.x, at.y, at.z, at.x, at.y, at.z};
            all.x0 = std::min(all.x0, at.x), all.z0 = std::min(all.z0, at.z);
            all.x1 = std::max(all.x1, at.x), all.z1 = std::max(all.z1, at.z);
            if (!chunks_open(g.world_, all)) return false;
        }
        if (in_world && !run.opened) {
            g.set_block(at, static_cast<BlockState>(gen::block::kTestInstanceBlock), kUpdateNeighbors | kUpdateClients);
            if (TestBlockData there; TestBlocks::at(g, at, there)) {
                TestBlocks::set(g, at, t.data);
                if (t.fits) TestBlocks::force_chunks(g, t.structure);
                run.opened = true, run.cleared = 0;
            }
        }
        if (!run.opened) {  // (outside of the world: it is dropped, and never done)
            run.opening.reset();
            left -= kATest;
            continue;
        }
        if (t.fits && !TestBlocks::clear_some(g, t.room, run.cleared, left)) return false;
        if (in_grid) {  // StructureGridSpawner.spawnStructure, by the room as an AABB (getTestBounds)
            grid.z0 = std::min(grid.z0, t.room.z0), grid.z1 = std::max(grid.z1, java_add(t.room.z1, 1));
            grid.next.x = java_add(grid.next.x, java_add(java_sub(java_add(t.room.x1, 1), t.room.x0), 5));
            if (++grid.in_row >= run.per_row) {
                grid.in_row = 0;
                grid.next.z = java_add(grid.next.z, java_add(java_sub(grid.z1, grid.z0), 6));
                grid.next.x = grid.first.x;
                grid.z0 = grid.next.z, grid.z1 = java_add(grid.next.z, 1);
            }
        }
        t.emptied = g.tick_;
        run.now.push_back(std::move(t));
        run.opening.reset();
        run.opened = false, run.cleared = 0;
        left -= kATest;
    }
    run.step = TestRun::kBuilds;
    return true;
}

// All structures at once, in one tick: what stands lives, and none of it is to have lived longer than another, nor without what
// its environment says. False: this game has not heard yet what the batch before has put back in another dimension.
bool Game::TestRunner::build(Game& g, const Run& r) {
    TestRun& run = *r;
    const TestsWord::Changed last = g.shared_.tests().changed();
    if (last.dimension != TestsWord::kNowhere && last.dimension != g.dimension_ &&
        static_cast<i32>(g.sets_heard_[owner_of_dimension(last.dimension)] - last.said) < 0)
        return false;
    for (RunningTest& t : run.now) {
        const Box& room = t.room;
        if (t.fits) {
            // (Water has come back into a room that was emptied some ticks ago, and somebody may have walked in.)
            if (t.emptied != g.tick_) TestBlocks::empty_again(g, room);
            TestBlocks::put_down(g, t.plan.at, t.data, *t.what);
        } else {
            fail(t, tr("test.error.structure.failure").arg(t.plan.test->id));
        }
        TestBlocks::encase(g, t.plan.at);
        if (t.fits) {
            const i32 lo[3] = {room.x0, room.y0, room.z0}, hi[3] = {room.x1, room.y1, room.z1};
            g.world_.clear_ticks(lo, hi);
            g.clear_block_events(lo, hi);
        }
        t.what.reset();
        ++run.reports[t.plan.report].attempts;  // testStructureLoaded
        // startExecution(1): "this.tickCount = -(this.test.value().setupTicks() + tickDelay + 1)"
        t.tick = java_sub(0, java_add(t.plan.test->setup_ticks, 2));
    }
    begin_batch(g, r);
    return true;
}

void Game::TestRunner::begin_batch(Game& g, const Run& r) {
    TestRun& run = *r;
    const TestBatch& batch = run.batches[run.at];
    const TestInstance& first = *batch.tests[0].test;
    const std::string environment = first.environment;
    const i32 index = batch.index;
    LOG_INFO("Running test environment '%s' batch %d (%zu tests)...", environment.c_str(), index, run.now.size());
    end_environment(g, run);
    if (run.stopped) return;
    // (A function it runs may stop all of this: what it has changed is put back all the same.)
    TestActivation now = activate(g, *first.with);
    g.shared_.tests().changed({g.dimension_, g.sets_said_});
    if (run.stopped) {
        put_back(g, now);
        g.shared_.tests().changed({g.dimension_, g.sets_said_});
        return;
    }
    run.environment = std::move(now);
    run.open = run.now.size();
    run.step = TestRun::kRuns;
    if (run.open == 0) ++run.at, run.step = TestRun::kNext;  // (of none of it is there a block: vanilla waits for ever)
    // TestBatchSummaryDisplayer.testBatchStarting
    speaks(g, run);
    g.command_success(run.source, tr("commands.test.batch.starting").arg(environment).arg(index), true);
}

// The run's source as it is by now: vanilla's holds the player itself, wherever that goes, and what it was called when it has
// left.
void Game::TestRunner::speaks(Game& g, TestRun& run) {
    if (!run.asker.player) return;
    run.asker = asker_now(g, run.asker);
    run.source.entity = run.asker.entity;
    run.source.is_player = run.asker.entity != 0;
    if (run.asker.entity == 0) run.source.name = run.asker.name;
}

// ---------------------------------------------------------------------------- a tick (GameTestTicker.tick)

void Game::TestRunner::tick(Game& g, bool runs) {
    const InOneGo whole(g);
    const Run run = g.tests_;  // (a function, or another dimension's line, may stop it meanwhile)
    if (run->step == TestRun::kRuns && runs) {
        for (usize i = 0; i < run->now.size() && !run->stopped; ++i) tick_test(g, *run, run->now[i]);
        if (run->stopped) return;
        if (run->open == 0) {
            // testCompleted, of the last of a batch
            let_chunks_go(g);
            ++run->at;
            run->step = TestRun::kNext;
        }
    }
    if (run->step != TestRun::kRuns) set_up(g, run);
}

// "forcedChunks.forEach(pos -> level.setChunkForced(x, z, false))": all there are, whoever has had them forced.
void Game::TestRunner::let_chunks_go(Game& g) {
    const std::vector<i64> all = g.forced_.all();
    for (const i64 key : all) g.force_chunk(ForcedChunks::x_of(key), ForcedChunks::z_of(key), false);
}

void Game::TestRunner::fail(RunningTest& t, Text message, TestError::Kind kind) {
    t.error = TestError{kind, std::move(message), t.tick, {}};
}

void Game::TestRunner::finish(RunningTest& t) {
    if (t.done) return;
    t.done = true;
    if (t.began_ns != 0) t.ran_ms = (base::now_ns() - t.began_ns) / base::kNsPerMs;
}

// GameTestInfo.tick
void Game::TestRunner::tick_test(Game& g, TestRun& run, RunningTest& t) {
    if (t.done) return;
    if (t.error) {
        finish(t);  // (and its tick goes on all the same: what fails once more is what is told)
    } else if (!t.chunks_there) {
        for (i32 cz = t.structure.z0 >> 4; cz <= t.structure.z1 >> 4; ++cz)
            for (i32 cx = t.structure.x0 >> 4; cx <= t.structure.x1 >> 4; ++cx)
                if (const world::Chunk* const c = g.world_.find(cx, cz); !c || !c->ticking) return;
        t.chunks_there = true;
    }
    // tickInternal
    t.tick = java_add(t.tick, 1);
    if (t.tick >= 0) {
        if (!t.started) start_test(g, t);
        if (t.by_blocks && t.tick < t.plan.test->max_ticks) check_blocks(g, t);
        if (t.tick > t.plan.test->max_ticks)
            fail(t, tr("test.error.timeout.no_result").arg(t.plan.test->max_ticks), TestError::kTimeout);
    }
    if (!t.done) return;
    --run.open;
    t.error ? failed(g, run, t) : passed(g, run, t);
}

void Game::TestRunner::start_test(Game& g, RunningTest& t) {
    t.started = true;
    t.began_ns = base::now_ns();
    if (TestBlockData d; TestBlocks::at(g, t.plan.at, d)) {
        d.status = kTestRunning, d.error.clear();  // setRunning: Data.withStatus
        TestBlocks::set(g, t.plan.at, d);
    }
    const TestInstance& test = *t.plan.test;
    if (!test.function.empty()) {  // FunctionGameTestInstance.run, of BuiltinTestFunctions: there is one
        if (test.function == "minecraft:always_pass") return succeed(g, t);
        return fail(t, Text::literal("Trying to access missing test function: " + test.function), TestError::kUnknown);
    }
    // BlockBasedTestInstance.run
    const std::vector<BlockPos> starts = TestBlocks::blocks_of(g, t.structure, t.turn, TestBlocks::kStarts);
    if (starts.size() != 1)
        return fail(
            t, tr(starts.empty() ? "test_block.error.missing" : "test_block.error.too_many").arg(tr("test_block.mode.start")));
    g.test_block_trigger(starts[0], TestBlocks::kStarts);
    t.by_blocks = true;
}

// ...what it does with every tick from there on.
void Game::TestRunner::check_blocks(Game& g, RunningTest& t) {
    const std::vector<BlockPos> accepts = TestBlocks::blocks_of(g, t.structure, t.turn, TestBlocks::kAccepts);
    if (accepts.empty()) return fail(t, tr("test_block.error.missing").arg(tr("test_block.mode.accept")));
    if (std::ranges::any_of(accepts, [&](BlockPos p) { return TestBlocks::triggered(g, p); })) return succeed(g, t);
    for (const BlockPos p : TestBlocks::blocks_of(g, t.structure, t.turn, TestBlocks::kFails))
        if (TestBlocks::triggered(g, p)) return fail(t, Text::literal(TestBlocks::message_of(g, p)));  // (it stays triggered)
    for (const BlockPos p : TestBlocks::blocks_of(g, t.structure, t.turn, TestBlocks::kLogs))
        if (TestBlocks::triggered(g, p)) {
            g.test_block_trigger(p, TestBlocks::kLogs);           // (which says it once more than its signal has)
            g.tick_test_block(g.world_.block(p.x, p.y, p.z), p);  // reset
        }
}

// GameTestInfo.succeed: whoever is in its structure, or a block beside it, and no player goes.
void Game::TestRunner::succeed(Game& g, RunningTest& t) {
    if (t.error) return;
    finish(t);
    const Box& b = t.structure;
    std::vector<u32> rows;
    g.entities_in({{b.x0 - 1.0, b.y0 - 1.0, b.z0 - 1.0}, {b.x1 + 2.0, b.y1 + 2.0, b.z1 + 2.0}}, rows);
    TestBlocks::discard(g, rows);
}

// ---------------------------------------------------------------------------- what is told of it (ReportGameListener)

void Game::TestRunner::say(Game& g, text::Color color, const std::string& text) {
    // "level.getServer().getPlayerList().getPlayers().forEach(player -> player.sendSystemMessage(...))": everybody, and no log.
    g.text_scratch_.clear();
    std::move(Text::literal(text).color(color)).encode(g.text_scratch_);
    g.scratch_.clear();
    if (!proto::try_write_packet(g.scratch_, g.s_.compression_threshold,
                                 cb::SystemChatComponent{{g.text_scratch_.data, g.text_scratch_.len}}))
        return;
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (g.chat_visibility_[pi] != proto::sb::ClientInformation::kChatHidden)
            g.out(pi).append(g.scratch_.data, g.scratch_.len);
    g.tell_everyone(Tell::kChatShown);
}

void Game::TestRunner::report_passed(Game& g, RunningTest& t, const std::string& text) {
    if (TestBlockData d; TestBlocks::at(g, t.plan.at, d)) {
        d.status = kTestFinished, d.error.clear();  // setSuccess
        TestBlocks::set(g, t.plan.at, d);
    }
    say(g, text::Color::kGreen, text);
}

void Game::TestRunner::report_failure(Game& g, RunningTest& t, const TestError& error) {
    if (TestBlockData d; TestBlocks::at(g, t.plan.at, d)) {
        base::ByteBuf tag;
        error.description().encode(tag);
        d.status = kTestFinished;  // Data.withError
        d.error.assign(tag.data, tag.data + tag.len);
        TestBlocks::set(g, t.plan.at, d);
    }
    // visualizeFailedTest
    std::string message = error.said();
    if (error.kind == TestError::kExhausted) message += " cause: " + error.cause;
    const TestInstance& test = *t.plan.test;
    say(g, test.required ? text::Color::kRed : text::Color::kYellow,
        (test.required ? "" : "(optional) ") + test.id + " failed! " + message);
    // LogTestReporter.onTestFailed, of what it failed by at last.
    const std::string why = t.error->root(), id = test.id;
    const BlockPos p = t.plan.at;
    if (test.required)
        LOG_ERROR("%s failed at %d, %d, %d! %s", id.c_str(), p.x, p.y, p.z, why.c_str());
    else
        LOG_WARN("(optional) %s failed at %d, %d, %d. %s", id.c_str(), p.x, p.y, p.z, why.c_str());
}

void Game::TestRunner::rerun(TestRun& run, const RunningTest& t) {
    run.again.push_back(t.plan);  // copyReset, whose listeners are the same: it is one more to be waited for
    ++run.total;
}

void Game::TestRunner::retry(Game& g, TestRun& run, RunningTest& t, bool well) {
    const TestRun::Report& r = run.reports[t.plan.report];
    const TestRetries& retries = t.plan.retries;
    std::string as = "[Run: " + number("%4lld", r.attempts) + ", Ok: " + number("%4lld", r.successes) +
                     ", Fail: " + number("%4lld", r.attempts - r.successes);
    if (!retries.unlimited()) as += ", Left: " + number("%4lld", retries.tries - r.attempts);
    as += "]";
    if (as.size() < 53) as.resize(53, ' ');
    as += t.plan.test->id + (well ? " passed! " : " failed! ") + std::to_string(t.ran_ms) + "ms";
    if (well)
        report_passed(g, t, as);
    else
        say(g, text::Color::kRed, as);
    if (retries.left(r.attempts, r.successes)) rerun(run, t);
}

void Game::TestRunner::passed(Game& g, TestRun& run, RunningTest& t) {
    TestRun::Report& r = run.reports[t.plan.report];
    const TestInstance& test = *t.plan.test;
    ++r.successes;
    if (t.plan.retries.any()) {
        retry(g, run, t, true);
    } else if (test.max_attempts <= 1) {  // isFlaky
        report_passed(g, t, test.id + " passed! (" + std::to_string(t.ran_ms) + "ms / " + std::to_string(t.tick) + "gameticks)");
    } else if (r.successes >= test.required_successes) {
        report_passed(
            g, t, test.id + " passed " + std::to_string(r.successes) + " times of " + std::to_string(r.attempts) + " attempts.");
    } else {
        say(g, text::Color::kGreen,
            "Flaky test " + test.id + " succeeded, attempt: " + std::to_string(r.attempts) +
                " successes: " + std::to_string(r.successes));
        rerun(run, t);
    }
    count(g, run, t);
    if (run.stopped) return;
    TestBlocks::remove_barriers(g, t.plan.at);
}

void Game::TestRunner::failed(Game& g, TestRun& run, RunningTest& t) {
    const TestRun::Report& r = run.reports[t.plan.report];
    const TestInstance& test = *t.plan.test;
    if (test.max_attempts <= 1) {
        report_failure(g, t, *t.error);
        if (t.plan.retries.any()) retry(g, run, t, false);
    } else {
        std::string text =
            "Flaky test " + test.id + " failed, attempt: " + std::to_string(r.attempts) + "/" + std::to_string(test.max_attempts);
        if (test.required_successes > 1)
            text += ", successes: " + std::to_string(r.successes) + " (" + std::to_string(test.required_successes) + " required)";
        say(g, text::Color::kYellow, text);
        if (test.max_attempts - r.attempts + r.successes >= test.required_successes) {
            rerun(run, t);
        } else {
            TestError all;  // ExhaustedAttemptsException
            all.kind = TestError::kExhausted;
            all.message =
                Text::literal("Not enough successes: " + std::to_string(r.successes) + " out of " + std::to_string(r.attempts) +
                              " attempts. Required successes: " + std::to_string(test.required_successes) +
                              ". max attempts: " + std::to_string(test.max_attempts) + ".");
            all.cause = t.error->root();
            report_failure(g, t, all);
        }
    }
    g.shared_.tests().remember_failed(test.id);
    count(g, run, t);
    if (run.stopped) return;  // (while another dimension was asked where somebody is: what runs here may be another by now)
    if (run.halts_on_error) {
        // (Those that come behind it in this tick are not ticked any more, where vanilla ticks them once and drops them.)
        let_chunks_go(g);
        stop(g);
    }
}

// TestSummaryDisplayer.showTestSummaryIfAllDone
void Game::TestRunner::count(Game& g, TestRun& run, const RunningTest& t) {
    ++run.done;
    if (t.error) ++(t.plan.test->required ? run.failed : run.failed_optional);
    if (std::ranges::find(run.dimensions, u32{t.plan.dimension}) == run.dimensions.end())
        run.dimensions.push_back(t.plan.dimension);
    if (run.done != run.total) return;
    speaks(g, run);
    const cmd::Source source = run.source;
    g.command_success(
        source, std::move(tr("commands.test.summary").arg_long(static_cast<i64>(run.total)).color(text::Color::kWhite)), true);
    if (run.failed != 0)
        g.command_failure(source, tr("commands.test.summary.failed").arg_long(static_cast<i64>(run.failed)));
    else
        g.command_success(source, std::move(tr("commands.test.summary.all_required_passed").color(text::Color::kGreen)), true);
    if (run.failed_optional != 0)
        g.command_message(source, tr("commands.test.summary.optional_failed").arg_long(static_cast<i64>(run.failed_optional)));
    // (These two may ask other games, and the run may be stopped by one of them meanwhile.)
    const std::vector<u32> dimensions = run.dimensions;
    const TestAsker asker = asker_now(g, run.asker);
    tell_player_place(g, source, asker, dimensions);
    tell_test_places(g, source, asker, dimensions);
}

void Game::TestRunner::over(Game& g, const Run& run) {
    run->stopped = true;
    g.tests_.reset();
    g.shared_.tests().over(run->number);
}

// ---------------------------------------------------------------------------- where everybody is

TestAsker Game::TestRunner::asker_of(Game& g, const cmd::Source& source) {
    TestAsker out;
    out.dimension = source.dimension;
    out.x = source.x, out.y = source.y, out.z = source.z, out.yaw = source.yaw, out.pitch = source.pitch;
    if (!source.is_player) return out;
    out.player = true, out.uuid = source.uuid;
    return asker_now(g, out);
}

TestAsker Game::TestRunner::asker_now(Game& g, const TestAsker& was) {
    TestAsker out = was;
    if (!was.player) return out;
    out.entity = 0;
    const auto look = +[](Game& there, TestAsker& ask) {
        for (u32 pi = 0; pi < there.players_.size(); ++pi) {
            if (there.players_[pi].uuid != ask.uuid) continue;
            ask.dimension = there.dimension_;
            ask.x = there.ents_.x[pi], ask.y = there.ents_.y[pi], ask.z = there.ents_.z[pi];
            ask.yaw = there.ents_.yaw[pi], ask.pitch = there.ents_.pitch[pi];
            ask.entity = there.ents_.handle(pi), ask.name = there.players_[pi].name;
        }
    };
    if (const Roster::Row* const away = g.others_.who(was.uuid))
        g.have(away->dimension, look, out);
    else
        look(g, out);
    return out;
}

bool Game::TestRunner::surface(Game& g, u32 dimension, i32 x, i32 z, i32& y) {
    struct Asked {
        i32 x, z, y;
    } ask{x, z, 0};
    const bool there = g.have(
        dimension,
        +[](Game& at, Asked& a) {
            // "level.getHeight(WORLD_SURFACE, x, z)", which is the lowest the world has where that is no place at all.
            a.y = at.world_.min_y();
            if (a.x < -30'000'000 || a.x >= 30'000'000 || a.z < -30'000'000 || a.z >= 30'000'000) return;
            if (!at.world_.find(a.x >> 4, a.z >> 4)) at.world_.load(a.x >> 4, a.z >> 4), at.pump_chunks(0);
            if (const world::Chunk* const c = at.world_.find(a.x >> 4, a.z >> 4))
                a.y += static_cast<i32>(c->world_surface.get(static_cast<u32>((a.x & 15) + (a.z & 15) * 16)));
        },
        ask);
    y = ask.y;
    return there;
}

namespace {

// isPlayerInCurrentTestDimension: it is where all of them ran, and that is the overworld - then nobody needs to be told.
bool in_test_dimension(const TestAsker& asker, const std::vector<u32>& dimensions) {
    return asker.player && dimensions.size() == 1 && dimensions[0] == asker.dimension && dimensions[0] == kOverworldDimension;
}
Text place_of(std::string_view key, i32 x, i32 y, i32 z, u32 dimension, text::Color color, const std::string& turned) {
    const std::string_view name = kDimensions[dimension].name;
    const std::string at = std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(z);
    Text out = brackets(std::move(tr(key).arg(x).arg(y).arg(z).arg(Text::literal(name.substr(name.find(':') + 1)))));
    return std::move(out.color(color)
                         .suggest_command("/execute in " + std::string(name) + " run tp @s " + at + " " + turned)
                         .hover_text(tr("chat.coordinates.tooltip")));
}

}  // namespace

void Game::TestRunner::tell_player_place(Game& g, const cmd::Source& source, const TestAsker& a,
                                         const std::vector<u32>& dimensions) {
    if (!a.player || in_test_dimension(a, dimensions)) return;
    g.command_success(source,
                      place_of("test.player.coordinates", proto::floor_int(a.x), proto::floor_int(a.y), proto::floor_int(a.z),
                               a.dimension, text::Color::kGold,
                               std::to_string(proto::floor_int(static_cast<double>(a.yaw))) + " " +
                                   std::to_string(proto::floor_int(static_cast<double>(a.pitch)))),
                      false);
}

void Game::TestRunner::tell_test_places(Game& g, const cmd::Source& source, const TestAsker& a,
                                        const std::vector<u32>& dimensions) {
    if (in_test_dimension(a, dimensions)) return;
    const i32 x = proto::floor_int(a.x), z = proto::floor_int(a.z);
    for (const u32 dimension : dimensions) {
        i32 y = 0;
        if (!surface(g, dimension, x, z, y)) continue;
        g.command_success(source, place_of("test.run.coordinates", x, y, z, dimension, text::Color::kYellow, "0 0"), false);
    }
}

}  // namespace server
