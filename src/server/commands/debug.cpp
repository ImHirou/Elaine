// SPDX-License-Identifier: GPL-3.0-or-later
// `/debug function` (DebugCommand.TraceCustomExecutor, .Tracer, 26.3): the functions of that name are run, and whatever the run
// does from there on is written down line by line - each command, what it came to, what it said, what was wrong with it, each
// function that is called - into debug/debug-trace-<when>.txt. `/debug start` and `stop` are server/commands/perf.cpp's.
//
// Who is told what a line comes to is the run's to know (run::Tracer, server/commands/run_queue.hpp). What a line says goes to
// its source, and the source of the functions that are followed is the file: cmd::Source::kTrace, which is told in the game that
// has the run, wherever the command was done.
//
// The file is opened as the command runs - that it cannot be is an answer -, and what comes is put into it in pieces, on the
// thread of the game: into the system's memory, not onto the disk, and by nobody but who asked for a trace.
#include <filesystem>
#include <memory>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "base/platform.hpp"
#include "server/commands/run.hpp"
#include "server/commands/trace_file.hpp"
#include "server/profile.hpp"

namespace server {

using text::Text;

namespace {
Text tr(std::string_view key) { return Text::translatable(key); }
constexpr const char* kFolder = "debug";
}  // namespace

struct Game::Run::Tracer final : run::Tracer {
    explicit Tracer(base::File file) : lines(file) {}
    void on_command(u32 depth, std::string_view line) override { lines.command(depth, line); }
    void on_return(u32 depth, std::string_view line, i32 result) override { lines.returned(depth, line, result); }
    void on_error(std::string_view message) override { lines.error(message); }
    void on_call(u32 depth, std::string_view function, u32 size) override { lines.call(depth, function, size); }
    void on_traced(std::string_view function) override { lines.begins(function); }
    TraceFile lines;
};

bool Game::Run::traces(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool returns, Write& write) {
    const auto no = [&](std::string_view key) {
        wrong(source, tr(key), forked);
        return false;
    };
    if (returns) return no("commands.debug.function.noReturnRun");
    if (traced()) return no("commands.debug.function.noRecursion");
    if (!functions(line, line->stages(), source, forked)) return false;
    write.kind = Write::kTraces;
    write.says = std::make_unique<Write::Says>(source);
    std::error_code ec;
    std::filesystem::create_directories(kFolder, ec);
    // (Vanilla's second trace of a second takes the place of the first. Here two dimensions may be at one each at the same time,
    // and a file is one run's: the name has a number behind it then, as FileUtil.findAvailableName would put it there.)
    const base::File file =
        profile::new_file(kFolder, "debug-trace-" + profile::file_time(base::unix_ms() / 1000), ".txt", write.words);
    if (file < 0) {
        // (An error, and yet what is said behind it is said: "Traced 0 command(s) from 0 functions".)
        LOG_WARN("Tracing failed: %s/%s: %s", kFolder, write.words.c_str(), base::file_error().c_str());
        g.command_failure(source, tr("commands.debug.function.traceFailed"));
        called_.clear();
        return true;
    }
    ++trace_;
    queue.trace(std::make_unique<Tracer>(file));
    return true;
}

// "source.withSource(tracer).withMaximumPermission(LevelBasedPermissionSet.GAMEMASTER)"
cmd::Source Game::Run::followed(cmd::Source source) const {
    source.asker = std::make_shared<const cmd::Source>(source);
    source.told = cmd::Source::kTrace;
    source.ear = trace_;
    source.home = static_cast<u8>(g.dimension_);
    source.was_player = false;
    source.listener.reset();
    source.level = std::max(source.level, static_cast<u8>(cmd::kGamemasters));
    return source;
}

// "function.instantiate(null, dispatcher)": of a macro "source.sendFailure(exception.messageComponent())", and the next.
KeptLines::Body Game::Run::traced(u32 i, const cmd::Source& source, Write& write) {
    Text why;
    std::string thrown;
    KeptLines::Body body = lines.function(called_[i], {}, why, thrown);
    if (UNLIKELY(!thrown.empty())) return broke(thrown), KeptLines::Body();
    if (!body) return g.command_failure(source, why), KeptLines::Body();
    write.says->function = ++write.says->functions == 1 ? body : KeptLines::Body();
    return body;
}

// (Whoever puts a line by keeps another source: for_later. The trace of this one may be over all the same: then nobody hears.)
void Game::Run::to_the_trace(const cmd::Source& source, const Text& message) {
    if (traced() && source.ear == trace_) static_cast<Tracer*>(queue.tracer())->lines.said(message.plain());
}
void Game::Run::answered_later(const cmd::Source& source) {
    if (traced() && source.ear == trace_) static_cast<Tracer*>(queue.tracer())->lines.later();
}

cmd::Source Game::for_later(const cmd::Source& source, bool at_once) {
    if (LIKELY(source.told != cmd::Source::kTrace)) return source;
    if (at_once) {
        if (told_in(source) != dimension_)
            tell_elsewhere({source, Said::kLater, false, {}});
        else
            run_->answered_later(source);
    }
    if (!source.asker) return source;
    const cmd::Source& who = *source.asker;
    cmd::Source later = source;
    later.asker.reset();
    later.told = who.told, later.was_player = who.was_player, later.silent = who.silent;
    later.ear = who.ear, later.ear_uuid = who.ear_uuid, later.listener = who.listener;
    later.home = who.home;
    return later;
}

}  // namespace server
