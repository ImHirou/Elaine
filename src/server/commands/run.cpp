// SPDX-License-Identifier: GPL-3.0-or-later
// Who begins a run, the command at the end of each of its lines, and what its callbacks write (server/commands/run.hpp).
#include "server/commands/run.hpp"

#include <utility>

#include "base/log.hpp"
#include "proto/gen/current.hpp"

namespace server {

using text::Text;

namespace {
Text tr(std::string_view key) { return Text::translatable(key); }
}  // namespace

// ---------------------------------------------------------------------------- who begins one

// Commands.performCommand: the line read as this source may, then carried out - or what is wrong with it said, and where. Where
// it goes on in another dimension that one stands still for it, and all of it is done when this returns (server/floor.hpp).
Outcome Game::run_command(const cmd::Source& source, std::string_view line, bool wanted) {
    // What a command has others hear and see is not counted against the player whose packet it came with (may_be_loud), be it
    // typed or on a sign. What is counted is how often one is run: a line by detect_spam, a click by use_sign.
    const u32 acting = std::exchange(acting_, kNone);
    const entity::Handle who = acting < players_.size() ? ents_.handle(acting) : 0;
    Outcome came;
    {
        const InOneGo whole(*this);
        came = run_->line(source, line, wanted);
    }
    acting_ = ents_.resolve(who);  // (another row perhaps, or none: a command may take players out)
    return came;
}

// A line that is a command and nothing more, done here and now: no part of a run that is under way, and counted by none. `level`:
// what it is read with, which is not always what its source may.
Outcome Game::do_command(const cmd::Source& source, std::string_view words, u8 level) {
    cmd::Error why;
    const KeptLines::Line line = run_->lines.read(words, level, why);
    if (!line) return unreadable(source, words, why), Outcome{};
    const InOneGo whole(*this);
    return carry_out(*line, source, false, false);
}

// Commands.finishParsing: what is wrong with a line, and the line up to there.
void Game::unreadable(const cmd::Source& source, std::string_view words, const cmd::Error& why) {
    command_failure(source, why.message);
    if (why.cursor >= 0) command_failure(source, cmd::error_context(words, why.cursor));
}

Outcome Game::Run::line(const cmd::Source& source, std::string_view words, bool wanted) {
    cmd::Error why;
    KeptLines::Line read = lines.read(words, source.level, why);
    if (!read) return g.unreadable(source, words, why), Outcome{};
    if (UNLIKELY(begun != nullptr)) return begun->push_back({source, std::string(words)}), Outcome{};
    Outcome came;
    Queue::Callback told;
    if (wanted && !running) {
        told = queue.writes();
        told->write.kind = Write::kCounts;
        told->write.came = &came;
    }
    queue.begin(std::move(read), source, std::move(told));
    if (!running) go(source);
    return came;
}
void Game::Run::begin(Begun&& what) {
    if (UNLIKELY(begun != nullptr)) return begun->push_back(std::move(what));
    line(what.source, what.what, false);
}

void Game::Run::go(const cmd::Source& source) {
    running = true;
    queue.run(g.max_command_sequence_length_, g.max_command_forks_);
    running = false;
    if (LIKELY(broken.empty())) return;
    const std::string what = std::exchange(broken, {});
    g.command_failure(source, tr("command.failed").hover_text(Text::literal(what)));
}
void Game::Run::broke(std::string_view what) {
    if (!running) return;  // (the command of another game's run, or none: it has failed, and that is all)
    broken = what;
    queue.end();
}

void Game::Run::out_of_commands() {
    LOG_INFO("Command execution stopped due to limit (executed %d commands)", std::max(1, g.max_command_sequence_length_));
}
void Game::Run::out_of_room() {
    LOG_ERROR("Command execution stopped due to command queue overflow (max %zu)", Queue::kMostQueued);
}

// ---------------------------------------------------------------------------- the command

run::Came Game::Run::command(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool wanted) {
    if (UNLIKELY(line->in_turn) && g.waits_its_turn(*line, source)) return {};
    const Outcome came = g.carry_out(*line, source, forked, wanted);
    return {came.success, came.result};
}

// ---------------------------------------------------------------------------- what is told

void Game::Run::report(Write& w, const cmd::Source& source, const KeptLines::Body& function) {
    w.kind = Write::kSays;
    w.source = source;
    w.function = function;
}

void Game::Run::write(Write& w, bool success, i32 result) {
    switch (w.kind) {
        case Write::kNothing: break;
        case Write::kCounts: {
            Outcome& came = *w.came;
            came.success = success, came.result = result;
            if (success) came.count = java_add(came.count, 1);
            break;
        }
        case Write::kSays:  // (whatever it returned, a failure too: of that it says nought)
            g.command_success(w.source, tr("commands.function.result").arg(w.function->id()).arg(result), true);
            break;
    }
}

}  // namespace server
