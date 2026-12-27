// SPDX-License-Identifier: GPL-3.0-or-later
// The data packs as a game has them (ServerFunctionManager; DataPackCommand, ReloadCommand, ScheduleCommand) -
// docs/conventions/data-packs.md.
//
// What there is and what is on is the hub's (server/packs/keeper.hpp), and what the packs hold is every game's one Library
// (Game::library_): a game asks for a change, a worker reads, and the overworld's game puts what comes of it in force at the top
// of a loop, for all of them while all stand (put_in_force). Each takes it over as the first thing it does then. The overworld's
// also runs what runs by itself: `minecraft:load`, `minecraft:tick`, what `/schedule` has put off.
//
// **Whoever changes the packs reads the answer before its next line**: vanilla stands still while it reads them, here the others
// go on - but the lines that are typed behind a `/reload` by the same source, and every line about packs by whomever, wait for it
// (waits, run_lines). One that is not about packs waits for two seconds at the most: nobody's `/ban` hangs on what somebody has
// put into a pack. Whoever goes to another dimension meanwhile has its lines with it (send_along, arrive).
#pragma once

#include <deque>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "server/game.hpp"
#include "server/packs/keeper.hpp"
#include "server/packs/repository.hpp"
#include "server/packs/standstill.hpp"

namespace server {

struct Game::Packs {
    // ---- what the loop calls
    static void begin(Game& g);                                 // as the game is made: what the server was started with
    static void hear(Game& g, std::unique_ptr<PackWord> word);  // the hub's word
    // There is something to be put in force: asked at the top of a loop, behind its mail, before anything is done in it.
    bool news() const { return anew != nullptr; }
    static void see_to_news(Game& g);
    // FloorEnd::Behind: this game has stood by, perhaps while another put something in force.
    static void behind(void* game);
    static void tick(Game& g);         // ServerFunctionManager.tick; asked while Game::functions_tick_ is set
    static void tick_timers(Game& g);  // ServerLevel.tickTime: what was put off to now
    // A line that somebody typed: it waits for what was asked of the packs before it, and is run when that is here. (Of a source
    // that is no player and not the console: never.) Its whole order is run_lines'.
    static bool waits(Game& g, const cmd::Source& source, std::string_view line);
    static void run_lines(Game& g);  // those that waited, once a loop
    // A line that somebody types, by whichever way: run - or it waits (waits_for), and true. (`since_ms`: when it was typed.)
    static bool run_typed(Game& g, const cmd::Source& source, std::string_view line, u64 since_ms, usize place = ~usize{0});
    // Nothing of the line that is typed is done, and it has looked in the dimensions for somebody whom none has. Are they online,
    // which is to say on the way between two? Then all of it waits for them (Run::put_off), and nobody is told anything yet.
    static bool waits_for(Game& g, const cmd::Selector& sel);
    // The server stops: those that wait still, for whoever sees to a game's last lines (Game::run_last_lines).
    static std::vector<std::pair<cmd::Source, std::string>> take_lines(Game& g);
    // A player leaves for another dimension, and is there: what it typed and waits goes along.
    static void send_along(Game& g, u32 pi, std::vector<WaitingLine>& out);
    static void arrive(Game& g, u32 pi, std::vector<WaitingLine> lines);
    // What a client is told of the packs - the tags, the recipes, the advancements - and has not been told as this game's
    // library has it: the tags to all at once, the rest to a few players a loop; asked while `telling` is set.
    // (docs/conventions/data-packs.md, "What a client is told")
    static void tell_some(Game& g);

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
    // `=@packs_on`, `=@packs_off`, `=@@scheduled` of the lines above in Game::fill_commands; false: another's list.
    static bool suggest(Game& g, std::string_view list, std::vector<std::string>& out);
    // FunctionCommand.SUGGEST_FUNCTION: the tags behind a '#', then the functions.
    static void suggest_functions(Game& g, std::string_view typed, std::vector<std::string>& out);

    // What this game has asked the hub, and is not answered yet.
    struct Asked {
        u32 id = 0;
        PackRequest::What what = PackRequest::kReload;
        cmd::Source source;
        u64 since_ms = 0;  // Game::tick_ms_
        std::string name;  // `/datapack create`: the pack's
        u8 shown = 0;      // `/datapack list`: a bit for the enabled, a bit for those that are not
    };
    struct Line {
        cmd::Source source;
        std::string line, name;  // `name`: who typed it is called that
        u32 behind = 0;          // it waits for what was asked up to this one (Asked::id), and for nothing that is asked later
        u64 until_ms = 0;        // ...and no longer than to then (Game::tick_ms_); kNever: it is about packs
        u64 since_ms = 0;
        u32 reading = 0;  // it waits for this one alone, which reads what it wants (reads_first; Asked::id)
    };

    std::shared_ptr<const packs::Repository> repository;  // never null
    std::unique_ptr<PackWord> anew;                       // brings a library, which this game is to put in force
    Tries tries;                                          // ...when it tries to
    u32 missing = 0;                             // ...and who had not come the last time, a bit each, by owner; nought: a worker
    std::shared_ptr<const packs::Library> next;  // is in force, and this game has not taken it over yet: it stands by
    std::vector<Asked> asked;
    std::deque<Line> lines;
    std::set<u32> started;  // the structures that a worker has had start once (reads_first)
    u32 ids = 0;
    // Of the library this game has, where it is the one that runs them: what `minecraft:load` and `minecraft:tick` hold, by its
    // places there.
    std::vector<u32> loading, ticking;
    bool post_reload = false;
    bool telling = false;  // somebody is to be told something (tell_some)
    // The tags of this game's library as a client is told them, for as long as somebody is to be: one frame for all of them.
    base::ByteBuf tags_frame;
    u32 tags_framed = 0;  // Parts::tags of what is in it; nought: nothing

  private:
    static constexpr usize kMostAsked = 32;
    static constexpr usize kMostWaiting = 32, kMostOfConsole = 1000;  // lines of one player, and of the console
    static constexpr u64 kMostWaitMs = 2000;                          // of a line that is not about packs
    static constexpr u64 kMostOnTheWayMs = 10'000;                    // ...of one that names somebody who is on the way
    static constexpr u32 kToldALoop = 2;                              // players

    // The hub has as much of this game's to do as it is given: what is asked now is not done, and the source told so. (A function
    // that ticks may be `/reload`.)
    static bool busy(cmd::Invocation& in);
    static void ask(cmd::Invocation& in, std::unique_ptr<PackRequest> request, Asked asked);
    static void answer(Game& g, const PackWord& word);
    static void answer(Game& g, const Asked& asked, const PackWord& word);
    // False: not in this loop.
    static bool put_in_force(Game& g, PackWord& word);
    static void take_over(Game& g);
    static void took(Game& g);
    static void finds(const Game& g);  // what of the library this game's thread finds by itself, wherever it runs
    // `/place template` of one that takes long to read, as somebody typed it, and the first `/place structure` of one that is
    // made of data packs' templates: a worker reads it, and the line - which is not done yet - waits for that as for what is
    // asked of the packs, with whatever the same source types behind it. (A line of a function, of a block, behind `execute`,
    // reads it where it stands: what comes next is to find it placed.)
    struct Reading;
    static bool reads_first(Game& g, const cmd::Source& source, std::string_view line);
    static void read_work(base::Task& t);
    static void read_done(base::Task& t);
    static void tell(Game& g, u32 pi, const packs::Parts& had);
    static void tell_tags(Game& g, u32 pi);
    static void show_list(Game& g, const cmd::Source& source, u8 which);
    static bool pack_named(cmd::Invocation& in, std::string_view argument, bool enabling, std::string& out);
};

}  // namespace server
