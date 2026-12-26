// SPDX-License-Identifier: GPL-3.0-or-later
// A run as a game has it: what server/commands/run_queue.hpp puts in its order is done here - in the game that began it, and
// wherever a line of it reaches. docs/conventions/command-execution.md, "A run".
//
//   server/commands/run.cpp        who begins one; the command at the end of a line; what a callback writes
//   server/commands/execute.cpp    the stages of `/execute`, and its conditions where one of them is all there is to a line
//   server/commands/functions.cpp  `/function`: which functions, with what arguments, and what is said of them
//
// A run belongs to one game and is carried out by it, whole. A source in it may be anywhere, and so may be what a stage asks
// about: that is asked where it is (Game::have), of as many sources at once as stand there. What is asked lies on the stack of
// the one that asks, or in its run; the one that is asked reads and writes it there, and keeps nothing.
#pragma once

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "server/commands/data_access.hpp"
#include "server/commands/kept_lines.hpp"
#include "server/commands/run_queue.hpp"
#include "server/game.hpp"

namespace server {

struct Game::Run {
    // What a callback of this server's does (run::Told::kHost).
    struct Write {
        enum Kind : u8 {
            kNothing,
            kCounts,  // what the line came to, and how often: `came`
            kSays,    // FunctionCommand.FULL_CONTEXT_CALLBACKS: what `function` returned, to who called it
        };
        Kind kind = kNothing;
        Outcome* came = nullptr;
        cmd::Source source;
        KeptLines::Body function;
        void clear() {
            if (kind == kSays) source = {}, function = {};
            kind = kNothing;
            came = nullptr;
        }
    };
    struct Types {
        using Source = cmd::Source;
        using Line = KeptLines::Line;
        using Body = KeptLines::Body;
        using Write = Run::Write;
    };
    using Queue = run::Queue<Types, Run>;
    using Runner = run::Runner<Types>;

    explicit Run(Game& game) : g(game), lines(game.commands_, game.library_) {}

    // ---- who begins one. Where a run is under way - this game's, or another's that this game does something for - it is a part
    // of that, behind the command that runs now, and nothing has been done of it when this returns.
    //
    // Commands.performCommand. `wanted`: somebody asks what comes of it.
    Outcome line(const cmd::Source& source, std::string_view words, bool wanted);
    void begin(Begun&& what);
    // What vanilla's own code throws where nobody expects it to: all of the run is over.
    void broke(std::string_view what);

    // ---- what the queue asks (run_queue.hpp)
    bool modify(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked,
                usize most);
    run::Came command(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool wanted);
    bool functions(const KeptLines::Line& line, u32 stage, const cmd::Source& source, bool forked);
    u32 called() const { return 0; }
    KeptLines::Body function(u32 i, const cmd::Source& source, bool forked);
    // FunctionCommand.modifySenderForExecution: it says nothing, and may do what a gamemaster may at the least.
    cmd::Source inner(cmd::Source source) const {
        source.silent = true;
        source.level = std::max(source.level, static_cast<u8>(cmd::kGamemasters));
        return source;
    }
    bool hears(const cmd::Source& source) const { return !source.silent; }
    void report(Write& w, const cmd::Source& source, const KeptLines::Body& function);
    void write(Write& w, bool success, i32 result);
    void out_of_commands();
    void out_of_room();

    // CommandSourceStack.handleError: of one of several that a line has forked into nobody is told.
    void wrong(const cmd::Source& source, const text::Text& why, bool forked) {
        if (!forked) g.command_failure(source, why);
    }

    Game& g;
    KeptLines lines;  // (first: everything below may hold one of its)
    Queue queue{*this};
    bool running = false;
    std::string broken;  // broke()
    // This game does something for another one's run: what is begun meanwhile goes there. Null: it does not.
    std::vector<Begun>* begun = nullptr;
    struct ForAnother {
        ForAnother(Run& run, std::vector<Begun>& list) : run_(run), before_(std::exchange(run.begun, &list)) {}
        ~ForAnother() { run_.begun = before_; }
        ForAnother(const ForAnother&) = delete;
        ForAnother& operator=(const ForAnother&) = delete;

      private:
        Run& run_;
        std::vector<Begun>* const before_;
    };

  private:
    void go(const cmd::Source& source);
};

}  // namespace server
