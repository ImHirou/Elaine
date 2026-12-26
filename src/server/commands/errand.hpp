// SPDX-License-Identifier: GPL-3.0-or-later
// A command that reaches into other dimensions - docs/conventions/command-execution.md, "A line, with the floor".
//
// A line is carried out by the game it began in, and vanilla does it for the whole server: its level may be another dimension
// (`execute in`), and whom its selectors name may be anywhere (EntitySelector.findEntities walks every level). No game reads
// another's entities. So the others stand still for as long as the line takes (server/floor.hpp), and the game that has it asks
// them, one after the other and each at once - every game has the same commands, reads the same line and comes to the same
// handler:
//
//   NamesThere   whom do the line's selectors name there?
//   StacksThere  what does the line take from there, for everybody it is given to (`/item ... from`)?
//   DeedThere    run the handler on those it is about that are there - or on the level, which is there. What it says comes back
//                with it, and so does what it came to; where several games do their part, the parts are made one sentence
//                (cmd::Part, Game::say_parts).
//   Said         tell a player who is there - whom `execute as` made the one who runs the line.
//
// Each lies still on the stack of the game that asks while the other one works on it. The game's side is
// server/commands/errands.cpp.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "server/commands/command.hpp"

namespace server {

using cmd::Named;
using cmd::NamedList;

// What a line came to: what its callback is told (CommandResultCallback.onResult).
struct Outcome {
    bool success = false;
    i32 result = 0;
};

// What somebody is told who is not here: which of CommandSourceStack's sends it was, of which source.
struct Said {
    enum How : u8 { kSuccess, kFailure, kMessage, kChat };
    cmd::Source source;
    u8 how = kSuccess;
    bool broadcast = false;  // kSuccess
    text::Text text;
    // kChat: CommandSourceStack.sendChatMessage - a chat message for the player (`/msg`'s "You whisper to"), counted as that
    // player's client counts what it is sent. `text` is what is shown of `content` where `decorated` (MessageArgument: its
    // selectors replaced by names).
    Uuid sender{};  // all zero: nobody's (Game::ChatMessage)
    bool decorated = false;
    u32 chat_type = 0;
    std::string content = {};
    text::Text name = {};  // the chat type's sender, and its target if it has one
    bool has_target = false;
    text::Text target = {};
};

// The line as every game reads it by itself, and the source the command in it is run by: what the parts of `/execute` in front of
// that made of who began it.
struct LineThere {
    std::string_view line;  // without the slash
    u8 level = 0;           // the permission it is read with
    usize first = 0;        // the first node of the command (Parsed::steps)
    const cmd::Source* source = nullptr;
};

struct NamesThere {
    LineThere at;
    std::vector<NamedList> named;  // (answered) by the line's selectors, in their order (Game::selectors_of)
};

struct StacksThere {
    LineThere at;
    const std::vector<NamedList>* named = nullptr;
    bool found = false;  // (answered)
    std::vector<u8> stacks;
    std::vector<Said> said;
};

struct DeedThere {
    LineThere at;
    // Whom its selectors name, everywhere. Null: it has none, or they name nobody who is anywhere else.
    const std::vector<NamedList>* named = nullptr;
    const std::vector<u8>* stacks = nullptr;
    cmd::Part* part = nullptr;  // several games do their part of it
    // ---- answered
    Outcome came;
    bool away = false;  // it is about who runs it, who is in another dimension than its level: nothing was done
    std::vector<Said> said;
};

}  // namespace server
