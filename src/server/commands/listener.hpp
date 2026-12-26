// SPDX-License-Identifier: GPL-3.0-or-later
// Who runs one line and is told in one piece what came of it: RconConsoleSource (docs/conventions/remote-console.md).
//
// A line may be done long after it was run - it is held for Mojang's answer, a search goes on behind it - and nobody says when. So
// nobody has to: the line's source has a share of its listener, each copy of that source has one - in a held line, in a run, in
// what a search has to say -, and when the last of them has gone nobody is left who could still say anything. That is
// when the listener hands on what it was told, on whichever thread it is.
#pragma once

#include <memory>
#include <mutex>
#include <string>

#include "server/mail.hpp"
#include "text/text.hpp"

namespace server::cmd {

class Listener {
  public:
    Listener() = default;
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;
    virtual ~Listener() = default;  // (what it was told is `said_`: whoever derives from it hands that on here)

    // RconConsoleSource.sendSystemMessage: "this.buffer.append(message.getString())" - one message straight behind the other. From
    // any game's thread: a line is done in every dimension it reaches, and each says what it did (one after the other: the mutex
    // is for what a search in another dimension has to say later).
    void hear(const text::Text& message);

  protected:
    // What is kept of an answer: far more than a command says that one would want to read. The rest of it is not told.
    static constexpr usize kMostSaid = 4u << 20;
    std::mutex mutex_;
    std::string said_;
};

// A line of the console (MailKind::kConsole) that has a listener: it comes along.
struct Listening final : Parcel {
    explicit Listening(std::shared_ptr<Listener> l) : listener(std::move(l)) {}
    std::shared_ptr<Listener> listener;
};
// ...as the game keeps it until it is run.
struct ConsoleLine {
    std::string line;
    std::shared_ptr<Listener> listener;  // null: it was typed on the server's own console, and the log has the answer
};

}  // namespace server::cmd
