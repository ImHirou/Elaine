// SPDX-License-Identifier: GPL-3.0-or-later
// The data packs as a game has them (ServerFunctionManager; DataPackCommand, ReloadCommand, ScheduleCommand) -
// docs/conventions/data-packs.md.
//
// What there is and what is on is the hub's (server/packs/keeper.hpp), and what the packs hold is every game's one Library
// (Game::library_): a game asks for a change, and takes over what comes of it at the top of a loop. One of the games, the
// overworld's, runs what runs by itself: `minecraft:load`, `minecraft:tick`, what `/schedule` has put off.
//
// **Whoever changes the packs reads the answer before its next line**: vanilla stands still while it reads them, here the others
// go on - but the lines that are typed behind a `/reload` by the same source, and every line about packs by whomever, wait for it
// (waits, run_lines).
#pragma once

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "server/game.hpp"
#include "server/packs/keeper.hpp"
#include "server/packs/repository.hpp"

namespace server {

struct Game::Packs {
    // ---- what the loop calls
    static void begin(Game& g);                       // as the game is made: what the server was started with
    static void hear(Game& g, const PackWord& word);  // the hub's word
    static void tick(Game& g);                        // ServerFunctionManager.tick; asked while Game::functions_tick_ is set
    static void tick_timers(Game& g);                 // ServerLevel.tickTime: what was put off to now
    // A line that somebody typed: it waits for what was asked of the packs before it, and is run when that is here. (Of a source
    // that is no player and not the console: never.) Its whole order is run_lines'.
    static bool waits(Game& g, const cmd::Source& source, std::string_view line);
    static void run_lines(Game& g);   // those that waited, once a loop
    static void drop_lines(Game& g);  // the server stops: the log has them

    // ServerFunctionManager.execute of each, one after the other. By their identifiers.
    static void run(Game& g, const std::vector<std::string>& functions, const cmd::Source& source);
    // getGameLoopSender: the server, at the world's spawn, with a gamemaster's rights - and nobody hears what is answered.
    static cmd::Source sender(const Game& g);

    // ---- the commands
    static i32 enable(cmd::Invocation& in);
    static i32 disable(cmd::Invocation& in);
    static i32 list(cmd::Invocation& in);
    static i32 create(cmd::Invocation& in);
    static i32 reload(cmd::Invocation& in);
    static i32 schedule(cmd::Invocation& in);
    static i32 schedule_clear(cmd::Invocation& in);
    // `=@packs_on`, `=@packs_off`, `=@scheduled` of the lines above in Game::fill_commands; false: another's list.
    static bool suggest(Game& g, std::string_view list, std::vector<std::string>& out);
    // FunctionCommand.SUGGEST_FUNCTION: the tags behind a '#', then the functions.
    static void suggest_functions(Game& g, std::string_view typed, std::vector<std::string>& out);

    // What this game has asked the hub, and is not answered yet.
    struct Asked {
        u32 id = 0;
        PackRequest::What what = PackRequest::kReload;
        cmd::Source source;
        std::string name;  // `/datapack create`: the pack's
        u8 shown = 0;      // `/datapack list`: a bit for the enabled, a bit for those that are not
    };
    struct Line {
        cmd::Source source;
        std::string line;
        u32 behind = 0;  // it waits for what was asked up to this one (Asked::id), and for nothing that is asked later
    };

    std::shared_ptr<const packs::Repository> repository;  // never null
    std::vector<Asked> asked;
    std::deque<Line> lines;
    u32 ids = 0;
    // Of the library this game has, where it is the one that runs them.
    std::vector<std::string> loading, ticking;
    bool post_reload = false;

  private:
    static constexpr usize kMostAsked = 32;
    static constexpr usize kMostWaiting = 32, kMostOfConsole = 1000;  // lines of one player, and of the console

    // The hub has as much of this game's to do as it is given: what is asked now is not done, and the source told so. (A function
    // that ticks may be `/reload`.)
    static bool busy(cmd::Invocation& in);
    static void ask(cmd::Invocation& in, std::unique_ptr<PackRequest> request, Asked asked);
    static void answer(Game& g, const Asked& asked, const PackWord& word);
    static void took(Game& g);
    static void tell_players(Game& g);
    static void show_list(Game& g, const cmd::Source& source, u8 which);
    static bool pack_named(cmd::Invocation& in, std::string_view argument, bool enabling, std::string& out);
};

}  // namespace server
