// SPDX-License-Identifier: GPL-3.0-or-later
// What a game does with the scoreboard (docs/conventions/records.md, "The scoreboard"): what it tells its players of it, what of
// theirs it counts, and what a command and a text ask of it. The store itself is server/records/scoreboard.hpp.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "server/game.hpp"
#include "server/records/score_holders.hpp"

namespace server {

struct DataBudget;

struct Game::Scores {
    // ---- telling (Game::tell_scoreboard, send_scoreboard)
    static void tell(Game& g, Scoreboard::Reading& reading, u32 but);             // to everybody here but one
    static void tell_one(Game& g, u32 pi, Scoreboard::Reading& reading);          // ...to one alone
    static void catch_up(Game& g, u32 pi, u64 told, const ScoreboardSeen& seen);  // who has come from another dimension
    static void forget(Game& g, u32 pi, const ScoreboardSeen& seen);              // everything its client has is taken away

    // ---- whose they are
    static std::string name_of(const Game& g, u32 row);     // Entity.getScoreboardName
    static std::vector<u8> called(const Game& g, u32 row);  // Entity.getDisplayName, as a score keeps it
    // ...of whoever has that name of these: a player's, a UUID. Nothing: nobody that this game knows of.
    static std::vector<u8> called_now(Game& g, std::string_view name);

    // ---- what a game counts
    static void tick(Game& g, u32 pi);   // ServerPlayer.doTick: its health, its food, ... where one is another than it was
    static void death(Game& g, u32 pi);  // ServerPlayer.die: ObjectiveCriteria.DEATH_COUNT
    static void team_kill(Game& g, u32 killer, u32 victim);  // ServerPlayer.handleTeamKill, of both
    static void kill_from_afar(Game& g, u32 victim);         // its killer is a player who is in another dimension by now
    static void gone(Game& g, u32 row);  // ServerLevel.EntityCallbacks.onDestroyed: "getScoreboard().entityRemoved(entity)"

    // ---- what is asked of it
    // The option `scores` of a selector: of these rows those who have what it asks for - all of them asked at once.
    static void keep_scored(Game& g, const cmd::Selector& sel, std::vector<u32>& rows);
    static bool scored(Game& g, const cmd::Selector& sel, const std::vector<std::string>& names, std::vector<bool>& fits);
    static void suggest(Game& g, u32 pi, const cmd::Registry::Asked& asked, std::vector<std::string>& out);
    // ScoreHolderArgument.Result.getNames, of an argument (`in`: of a line that brings whom its selectors name everywhere). What
    // is said where that is nobody; null: `out` has them.
    static const text::Text* holders(Game& g, const cmd::Value& v, const cmd::Source& source, const cmd::Invocation* in,
                                     bool wildcard, std::vector<ScoreHolder>& out);
    static ScoreHolder holder(const Game& g, u32 row);

    // ComponentUtils.resolve, of a text that somebody wrote: a score in it is what it is now. `text`: a component's tag, which
    // it is written over. `reader`: whose score "*" is (ResolutionContext.defaultScoreboardEntity), kNone: the source's own
    // entity's - a sign, a console and a command block have none, and "*" is nobody. False, and the text as it was: a selector in
    // it names several, or the source may use none (EntitySelector.checkPermissions); `why` is what vanilla says of that.
    // `budget`: of what is one to who wrote it - the pages of a book, the lines of a sign - and costs what one may
    // (data_access.hpp).
    static bool resolve(Game& g, std::vector<u8>& text, const cmd::Source& source, u32 reader, const cmd::Invocation* in,
                        text::Text* why = nullptr, DataBudget* budget = nullptr);
    // ...of a sign's side, as SignText's StreamCodec writes one (server/blocks/signs.cpp).
    static void resolve_sign(Game& g, base::ByteBuf& text, proto::BlockPos pos);
    // createCommandSourceStack(player, level, pos) of a sign, a lectern: the middle of the block, as a game master, unheard - and
    // the player, if there is one.
    static cmd::Source source_at(const Game& g, proto::BlockPos pos, std::string_view name, u32 pi = Game::kNone);
    // ComponentArgument.getResolvedComponent(context, argument, reader). False: Invocation::fail has said why not.
    static bool resolved(cmd::Invocation& in, std::string_view argument, std::vector<u8>& out, u32 reader = Game::kNone);

    // ---- the commands (server/commands/scoreboard.cpp)
    static i32 scoreboard(cmd::Invocation& in);
    static i32 objectives(cmd::Invocation& in);
    static i32 modify(cmd::Invocation& in);
    static i32 players(cmd::Invocation& in);
    static i32 operation(cmd::Invocation& in);
    static bool operate(u32 op, i32 a, i32 b, i32& out);
    static bool number_format(cmd::Invocation& in, NumberFormat& out);
    static i32 trigger(cmd::Invocation& in, u32 pi);
};

}  // namespace server
