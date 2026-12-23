// SPDX-License-Identifier: GPL-3.0-or-later
// Whom a command means by a score holder: ScoreHolderArgument (docs/conventions/records.md, "The scoreboard").
//
// An argument of the type `score_holder` or `score_holders` (cmd::Type::kScoreHolder, kScoreHolders) is a name that nobody has to
// have ("#fake"), "*", a UUID or a selector. It is only read and never acted on, as whom `/bossbar` names is: one game runs the
// line, and is given everybody the selector names, in whichever dimension they are (docs/conventions/commands.md).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "server/commands/command.hpp"
#include "text/text.hpp"

namespace server {

// ScoreHolder, as a command has it.
struct ScoreHolder {
    std::string name;  // getScoreboardName: a player's name, anybody else's UUID, or what was typed
    text::Text shown;  // getFeedbackDisplayName
    // getDisplayName, a component's tag - of an entity; nothing of who is only a name: what an objective with displayAutoUpdate
    // shows its score under (Scoreboard::Held::Access::set).
    std::vector<u8> called = {};
};

// ScoreHolderArgument.getNames - or, with `wildcard`, getNamesWithDefaultWildcard: "*" is then everybody the scoreboard keeps a
// score of, and nobody at all without it. False: it named nobody, and Invocation::fail has said so.
bool score_holders(cmd::Invocation& in, std::string_view argument, bool wildcard, std::vector<ScoreHolder>& out);

}  // namespace server
