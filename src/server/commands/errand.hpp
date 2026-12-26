// SPDX-License-Identifier: GPL-3.0-or-later
// A command that reaches into another dimension - docs/conventions/dimensions.md, "Commands".
//
// A command line is run by one game, and vanilla runs it for the whole server: its level may be another
// dimension (`execute in`), and whom its selectors name may be anywhere (EntitySelector.findEntities walks every
// level). No game reads another's entities, so the line travels - as itself: every game has the same commands,
// reads the same line and comes to the same handler. An Errand is one leg of that way, mailed through the hub:
//
//   kRun     the line is another game's to run: its level is that game's (`execute in`). That game is the
//            coordinator from there on, as the game a line is typed in is of every other line.
//   kFind    the coordinator asks whom the line's selectors name there; kFound: they, in that game's order.
//   kAct     the coordinator has chosen (sorted and cut as one list: EntitySelector.sortAndLimit) and every game
//            that has some of those the command is about runs the handler on its own. One of them is the voice:
//            it says what vanilla says of the whole.
//   kActed   a game that is not the voice, to the voice: how many it did the thing to, and what would be said
//            of one.
//   kSay     what a handler answers its source, to the game the source is in (CommandSourceStack.sendSuccess,
//            sendFailure, sendSystemMessage are that game's to carry out).
//
// Server/errands.cpp is the game's side of all of it; the hub hands an Errand to the game it names and reads
// nothing of it.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "server/commands/command.hpp"
#include "server/mail.hpp"

namespace server {

using cmd::Named;
using cmd::NamedList;

struct Errand final : Parcel {
    enum Kind : u8 { kRun, kFind, kFound, kAct, kActed, kSay };
    enum How : u8 { kSuccess, kFailure, kMessage, kChat };  // kSay: which of CommandSourceStack's sends
    u8 kind = kRun;
    u8 from = 0, to = 0;  // dimensions
    u8 asker = 0;         // kAct, kActed: the coordinator, whose `id` it is
    u32 id = 0;           // the coordinator's count of what it asks (kFind, kFound; kAct, kActed)
    cmd::Source source;   // as the line was typed with: what `execute` makes of it, every game works out again
    std::string line;
    std::vector<NamedList> named;  // kFound: who is there; kAct: who was chosen, everywhere
    // kFind: of each selector that asks for scores, who had them when the line was typed (Selector::scored); null: ask for them.
    std::vector<std::shared_ptr<const std::vector<std::string>>> scored;
    // kAct: the game that says what was done, and how many games' counts it waits for (the others: none).
    u8 voice = 0;
    u8 counts = 0;
    // ...and what the line brings along (`/item ... from`): stacks that the coordinator found and changed, once for all that are
    // given them (Game::Slots::pack) - or tags (`/data modify ... from`: Game::DataAccess::sources).
    std::vector<u8> stacks;
    // kActed
    u32 count = 0;
    i32 amount = 0;          // what is summed beside the count (text::Text::kSumHole), where there is that
    std::vector<u8> single;  // what the handler would have said of one
    // kSay
    u8 how = kSuccess;
    bool broadcast = false;
    std::vector<u8> text;
    // kSay with kChat: CommandSourceStack.sendChatMessage - a chat message for the source's player (`/msg`'s "You
    // whisper to"), counted as that player's client counts what it is sent. `line` is its content, `text` what is
    // shown of it where `decorated` (MessageArgument: its selectors replaced by names).
    Uuid sender{};  // all zero: nobody's (Game::ChatMessage)
    std::shared_ptr<const chat::Signed> proof;
    bool decorated = false;
    u32 chat_type = 0;
    std::vector<u8> name, target;  // the chat type's sender and target, as they are sent
};

}  // namespace server
