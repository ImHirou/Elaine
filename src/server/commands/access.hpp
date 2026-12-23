// SPDX-License-Identifier: GPL-3.0-or-later
// Who may come in, as commands ask it and change it: BanPlayerCommands, BanIpCommands, BanListCommands, PardonCommand,
// PardonIpCommand, WhitelistCommand, OpCommand, DeOpCommands - docs/conventions/access.md.
//
// A line of these is run by one game, whoever it names and wherever they are: what it changes is the server's (Game::access_,
// told to the hub), and whom it puts out in another dimension the hub does (Hub::on_access). So a selector is read here and acted
// on nowhere (Game::selectors_of), and a name is looked up (Names): where only Mojang knows it, the line has been held for the
// answer before a handler sees it (ask_who).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "server/game.hpp"

namespace server {

struct Game::Gate {
    // `reason`: null where none was typed.
    static i32 ban(cmd::Invocation& in, const std::string* reason);
    static i32 ban_ip(cmd::Invocation& in, const std::string* reason);
    static i32 banlist(cmd::Invocation& in);
    static i32 pardon(cmd::Invocation& in);
    static i32 pardon_ip(cmd::Invocation& in);
    static i32 whitelist_on(cmd::Invocation& in);
    static i32 whitelist_off(cmd::Invocation& in);
    static i32 whitelist_list(cmd::Invocation& in);
    static i32 whitelist_add(cmd::Invocation& in);
    static i32 whitelist_remove(cmd::Invocation& in);
    static i32 whitelist_reload(cmd::Invocation& in);
    static i32 op(cmd::Invocation& in);
    static i32 deop(cmd::Invocation& in);

    // It is one of the lines above: those are run in the order they were typed, one that waits before those behind it.
    static bool in_turn(const Game& g, const cmd::Parsed& parsed, usize first);
    // Whom the line names and only Mojang knows; empty: nobody.
    static std::string_view stranger(Game& g, const cmd::Parsed& parsed, usize first);
    // The line's source may have no more of them wait: a player kMostWaiting. (Each may take Mojang ten seconds, and everybody's
    // stand in one row.)
    static bool too_many(const Game& g, const Uuid& who);
    // A line that has waited is to be run: with no more rights than who typed it has now, here or gone. False, which the log
    // says: not at all - its player is banned, or has gone and is no operator any more.
    static bool still_may(Game& g, Held& held);
    // `=@list` of the lines above in Game::init_commands: its texts.
    static void suggest(Game& g, std::string_view list, std::vector<std::string>& out);

  private:
    static constexpr usize kMostWaiting = 8, kMostOfConsole = 1000;  // (a script of a thousand names is one)

    // Somebody who is online, in whichever dimension.
    struct Online {
        u64 since = 0;  // Player::listed_ns: the order of PlayerList.players
        u32 seat = 0;
        Uuid uuid{}, address{};
        std::string name;
    };
    static std::vector<Online> online(Game& g);
    static bool known(Game& g, std::string_view name, Profile& out);
    static bool profiles(cmd::Invocation& in, std::vector<Profile>& out);
    static void put(Game& g, Setting which, Ban ban);
    static void take(Game& g, Setting which, const Uuid& key);
    static void put_out(Game& g, const Uuid& who, std::string_view key);
    static void put_out_unlisted(Game& g);
};

}  // namespace server
