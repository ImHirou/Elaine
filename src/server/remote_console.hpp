// SPDX-License-Identifier: GPL-3.0-or-later
// The remote console - RCON, as vanilla speaks it (RconThread, RconClient) - and the server list's old question (QueryThreadGs4):
// docs/conventions/remote-console.md. What the bytes are is net/rcon.hpp.
//
// One thread of its own has both. It sleeps until a socket or the hub's side of the server says something, and is not started
// where neither is switched on. A line somebody sends is handed to the hub, as one that was typed on the console is
// (server/console.hpp), with a listener (server/commands/listener.hpp) that brings back what it came to: the game knows of no
// socket, and this thread of no game.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/bell.hpp"
#include "base/clock.hpp"
#include "server/commands/listener.hpp"
#include "server/settings.hpp"

namespace server {

// What a test wants otherwise.
struct RemoteLimits {
    bool any_port = false;                   // a port that is 0 is any that is free
    u64 stranger_ns = 10 * base::kNsPerSec;  // how long somebody may stay without the password, from its last try on
};

class RemoteConsole {
  public:
    RemoteConsole();
    ~RemoteConsole();  // stop()
    RemoteConsole(const RemoteConsole&) = delete;
    RemoteConsole& operator=(const RemoteConsole&) = delete;

    // Opens what the settings switch on, and says in the log what it opened or why it did not: the server goes on without.
    // `bell`: rung when there is a line (the hub's).
    void start(const Settings& s, base::Bell* bell, const RemoteLimits& limits = {});
    // Whoever has been answered reads it still, for half a second at the most; then every connection is closed.
    void stop();

    // The hub's thread: the next line somebody sent, if there is one.
    bool next(cmd::ConsoleLine& line);
    // ...who is online, in the order of PlayerList.players, whenever that has changed - while anybody could ask.
    bool tells_names() const;
    void set_names(std::vector<std::string> names);

    // Where each listens; 0: it does not.
    u16 rcon_port() const;
    u16 query_port() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace server
