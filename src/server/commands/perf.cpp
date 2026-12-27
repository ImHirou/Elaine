// SPDX-License-Identifier: GPL-3.0-or-later
// PerfCommand, and DebugCommand's `start` and `stop` (26.3), over server/profile.hpp - and what a game does for a recording: it
// times the phases of its loops, and hands over what it has when that is over.
//
// The overworld's game leads. It is there whatever the server is made of, and its loop is what the server's one tick loop is to
// vanilla: the ticks that are counted are its, and a recording begins and ends with one of them (MinecraftServer.runServer:
// createProfiler as a tick begins, endMetricsRecordingTick when it has waited for the next). Every other game follows with its
// own next loop. What all of them had is put together, and written, by a worker.
#include "server/commands/perf.hpp"

#include <algorithm>
#include <filesystem>

#include "base/java_number.hpp"
#include "base/log.hpp"
#include "proto/entity_codec.hpp"
#include "server/dimensions.hpp"
#include "server/packs/packs.hpp"
#include "world/block.hpp"

namespace server {

using cmd::Invocation;
using profile::Recorder;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

static_assert(kMostDimensions <= Recorder::kMostDimensions);
constexpr const char* kFolder = "debug/profiling";  // MetricsPersister.PROFILING_RESULTS_DIR

// "%.2f" of each: how long, how many ticks, how many a second.
Text took(std::string_view key, u64 ns, u32 ticks, double& per_second) {
    const double seconds = static_cast<double>(ns) / static_cast<double>(base::kNsPerSec);
    per_second = static_cast<double>(ticks) / seconds;  // (of nothing at all: no number, as in vanilla)
    return tr(key)
        .arg(base::java_format_fixed(seconds, 2))
        .arg(static_cast<i32>(ticks))
        .arg(base::java_format_fixed(per_second, 2));
}

}  // namespace

// ---------------------------------------------------------------------------- the commands

i32 Game::Profiling::debug_start(Invocation& in) {
    if (!in.game.shared_.recorder().start_clock()) return in.fail(tr("commands.debug.alreadyRunning"));
    in.success(tr("commands.debug.started"));
    return 0;
}

// (It writes nothing: MinecraftServer.TimeProfiler keeps when it began and in which tick, and no more.)
i32 Game::Profiling::debug_stop(Invocation& in) {
    const std::optional<Recorder::Clocked> clocked = in.game.shared_.recorder().stop_clock(base::now_ns());
    if (!clocked) return in.fail(tr("commands.debug.notRunning"));
    double per_second = 0;
    in.success(took("commands.debug.stopped", clocked->ns, clocked->ticks, per_second));
    return proto::java_int(per_second);
}

i32 Game::Profiling::perf_start(Invocation& in) {
    Recorder& recorder = in.game.shared_.recorder();
    if (recorder.recording()) return in.fail(tr("commands.perf.alreadyRunning"));
    // (Whoever asks by RCON has its answer when the last copy of its source is gone, and that is not to be ten seconds from now:
    // it is told that this has begun and, as in vanilla, where a console has read its answer by then, no more. The log has the
    // file.)
    cmd::Source later = in.game.for_later(in.source, false);
    if (later.told == cmd::Source::kRemote) later.told = cmd::Source::kNobody, later.listener.reset();
    recorder.start(later);
    in.success(tr("commands.perf.started"), false);
    return 0;
}

i32 Game::Profiling::perf_stop(Invocation& in) {
    Recorder& recorder = in.game.shared_.recorder();
    if (!recorder.recording()) return in.fail(tr("commands.perf.notRunning"));
    recorder.finish();
    return 0;
}

// ---------------------------------------------------------------------------- a game's part

bool Game::Profiling::leads(const Game& g) { return g.dimension_ == kOverworldDimension; }

void Game::Profiling::loop_begins(Game& g) {
    Recorder& recorder = g.shared_.recorder();
    const u64 now = base::now_ns();
    if (!g.profiling_) g.profiling_ = std::make_shared<State>();
    State& s = *g.profiling_;
    if (s.round != 0) {
        s.laps.close(now);
        if (leads(g))
            if (const auto over = recorder.over(now, g.there_.bits())) ended(g, s, *over);
    }
    if (recorder.word() != g.profiling_word_) {
        const Recorder::State is = recorder.look(leads(g), now);
        g.profiling_word_ = is.word;
        s.clock = is.clock && leads(g);
        s.collects = is.collects && leads(g);
        if (is.round != s.round) {
            hand_over(g, s);
            if (is.round != 0) {
                s.round = is.round;
                s.laps = {};
                s.laps.began = is.began;
                s.laps.of.name = kDimensions[g.dimension_].name;
                s.laps.of.ns_per_tick = g.rate_.ns_per_tick;
                s.laps.of.loops.reserve(512);
                if (leads(g)) {
                    s.threads = base::thread_times();
                } else if (const u64 took = g.tick_times_[g.tick_ % kTickSamples];
                           g.tick_ms_ * base::kNsPerMs + took > is.began) {
                    s.laps.of.under_way = took;  // (the loop it was at as this began: it saw that when it was over)
                }
            }
        }
    }
    if (UNLIKELY(s.collects))
        if (auto whole = recorder.take(now)) write(g, s, std::move(*whole));
    if (s.round != 0) {
        const u64 begins = std::max(base::now_ns(), s.laps.began);  // (behind what was done here for it)
        s.laps.begin(begins);
        recorder.loop_began(g.dimension_, begins);
    } else if (!s.clock && !s.collects && s.ended.empty()) {
        g.profiling_.reset();
    }
}

void Game::Profiling::loop_ends(Game& g, u64 sent) {
    State& s = *g.profiling_;
    if (s.round == 0 || s.laps.loop == 0) return;
    profile::Loop& l = s.laps.now;
    l.took = s.laps.last - s.laps.loop;
    l.sent = sent;
    l.players = static_cast<u32>(g.players_.size());
    l.entities = g.ents_.size();
    l.chunks = static_cast<u32>(g.world_.chunk_count());
    l.out = g.workers_.in_flight();
}

// What this game had of a recording that is over, with what there is in its world as it hands it over.
void Game::Profiling::hand_over(Game& g, State& s) {
    if (s.round == 0) return;
    profile::Dimension& d = s.laps.of;
    std::vector<u32> count;
    for (u32 row = 0; row < g.ents_.size(); ++row) {
        const u32 type = g.ents_.type[row];
        if (type >= count.size()) count.resize(type + 1);
        ++count[type];
    }
    for (u32 type = 0; type < count.size(); ++type)
        if (count[type]) d.entity_types.emplace_back(world::entity_type_name(type), count[type]);
    std::stable_sort(d.entity_types.begin(), d.entity_types.end(),
                     [](const auto& a, const auto& b) { return a.second > b.second; });
    d.holds = {{"players", g.players_.size()},
               {"entities, players too", g.ents_.size()},
               {"...of them at rest", g.asleep_},
               {"mobs that doze", g.dozing_.size()},
               {"chunks", g.world_.chunk_count()},
               {"chunks on their way", g.world_.loading_count()},
               {"chunks with random ticks", g.world_.random_chunks().size()},
               {"scheduled block ticks", g.world_.block_ticks().count()},
               {"scheduled fluid ticks", g.world_.fluid_ticks().count()},
               {"bytes of world", g.world_.memory_bytes()}};
    g.shared_.recorder().hand(s.round, g.dimension_, std::move(d));
    s.round = 0;
    s.laps = {};
}

// PerfCommand.whenStopped
void Game::Profiling::ended(Game& g, State& s, const Recorder::Over& over) {
    State::Ended e;
    e.ns = over.ns;
    e.ticks = static_cast<u32>(s.laps.of.loops.size() + s.laps.of.loops_over);
    e.threads = profile::between(s.threads, base::thread_times());
    s.threads.clear();
    double per_second = 0;
    g.command_success(over.source, took("commands.perf.stopped", e.ns, e.ticks, per_second), false);
    s.ended.push_back(std::move(e));
}

// ---------------------------------------------------------------------------- what is written

struct Game::Profiling::Writing {
    Game* game;
    cmd::Source source;
    profile::Report report;
    std::string level;
    std::string file;  // (answered) empty: it could not be written, and `why`
    std::string why;
};

// PerfCommand.saveResults, MinecraftServer.fillSystemReport
void Game::Profiling::write(Game& g, State& s, Recorder::Whole&& whole) {
    auto w = std::make_unique<Writing>();
    w->game = &g;
    w->source = std::move(whole.source);
    w->level = g.s_.level_name;
    profile::Report& r = w->report;
    r.version = proto::gen::kVersionName;
    r.dimensions = std::move(whole.dimensions);
    for (const Recorder::Whole::Missing& m : whole.missing)
        r.stood.push_back({std::string(kDimensions[m.dimension].name), m.ns, m.since_before});
    if (!s.ended.empty()) {
        r.ns = s.ended[0].ns, r.ticks = s.ended[0].ticks;
        r.threads = std::move(s.ended[0].threads);
        s.ended.erase(s.ended.begin());
    }
    r.system = {{"Minecraft Version", std::string(proto::gen::kVersionDisplayName)},
                {"Minecraft Version ID", std::string(proto::gen::kVersionName)},
                {"Java Version", "none: this server is written in C++, and what vanilla says here of a Java machine it has not"}};
    r.system.emplace_back("Compiler", __VERSION__);
    r.system.emplace_back("Server Running", "true");
    // (How many, and not who: this is a file that somebody sends to somebody.)
    r.system.emplace_back("Player Count",
                          std::to_string(g.players_.size() + g.others_.count()) + " / " + std::to_string(g.s_.max_players));
    std::string packs;
    for (const std::string& id : g.packs_->repository->selected) packs += (packs.empty() ? "" : ", ") + id;
    r.system.emplace_back("Active Data Packs", std::move(packs));
    r.system.emplace_back("World Seed", std::to_string(g.info_.seed));
    r.system.emplace_back("Worker threads", std::to_string(g.workers_.threads()));
    r.system.emplace_back("Connection threads", std::to_string(g.reactors_.size()));
    r.system.emplace_back("Online mode", g.s_.online_mode ? "true" : "false");
    r.system.emplace_back("View distance", std::to_string(g.s_.view_distance));
    r.system.emplace_back("Simulation distance", std::to_string(g.s_.simulation_distance));
    for (u32 rule = 0; rule < kGameRuleCount; ++rule) {
        const i32 value = g.game_rule(rule);
        r.game_rules.emplace_back("minecraft:" + std::string(kGameRules[rule].name), !kGameRules[rule].flag
                                                                                         ? std::to_string(value)
                                                                                     : value ? "true"
                                                                                             : "false");
    }
    ++g.profiling_out_;
    g.workers_.submit_long({&write_work, &write_done, &g, w.release(), 0, 0, 0, 0}, 8);
}

void Game::Profiling::write_work(base::Task& t) {
    Writing& w = *static_cast<Writing*>(t.data);
    for (auto& line : base::system_report()) w.report.system.push_back(std::move(line));
    const i64 now = base::unix_ms() / 1000;
    const std::vector<u8> bytes = profile::zip_of(profile::files_of(w.report), now);
    std::error_code ec;
    std::filesystem::create_directories(kFolder, ec);
    // "%s-%s-%s": the time, what `level-name` says - all of it, where that is a path -, the version.
    const std::string fit = profile::fit_name(profile::file_time(now) + "-" + w.level + "-" + w.report.version, ".zip");
    std::string name;
    const base::File own = profile::new_file(kFolder, fit, ".zip", name);
    if (own < 0) return void(w.why = base::file_error());
    base::close_file(own);
    // (The name is ours from here on, and what stands there is empty or whole. What is written beside it has a short name: one
    // that is made of a name of 255 bytes is too long.)
    std::string part;
    const base::File f = profile::new_file(kFolder, "perf-" + std::to_string(base::process_id()), ".tmp", part);
    const std::string path = std::string(kFolder) + "/" + name, beside = std::string(kFolder) + "/" + part;
    bool good = f >= 0 && base::pwrite_all(f, bytes.data(), bytes.size(), 0);
    if (!good) w.why = base::file_error();
    if (f >= 0) base::close_file(f);
    if (good && !base::replace_file(beside.c_str(), path.c_str())) w.why = base::file_error(), good = false;
    if (good) return void(w.file = name);
    if (f >= 0) base::remove_file(beside.c_str());
    base::remove_file(path.c_str());
}

void Game::Profiling::write_done(base::Task& t) {
    const std::unique_ptr<Writing> w(static_cast<Writing*>(t.data));
    Game& g = *w->game;
    --g.profiling_out_;
    if (w->file.empty()) {
        LOG_ERROR("Failed to create report: %s", w->why.c_str());
        return g.command_failure(w->source, tr("commands.perf.reportFailed"));
    }
    LOG_INFO("Compressed to %s/%s", kFolder, w->file.c_str());
    g.command_success(w->source, tr("commands.perf.reportSaved").arg(w->file), false);
}

void Game::Profiling::stop(Game& g) {
    while (g.profiling_out_ != 0) g.workers_.drain();
    g.profiling_.reset();
}

}  // namespace server
