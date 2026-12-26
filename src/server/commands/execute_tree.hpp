// SPDX-License-Identifier: GPL-3.0-or-later
// The nodes of the three commands that a run carries out itself, entered where vanilla enters them (Game::init_commands):
// ExecuteCommand, FunctionCommand, ReturnCommand. What each of them does is said by its node (cmd::Onward) and done by Game::Run
// - here is no game, so a test has the tree as the server has it.
#pragma once

#include "server/commands/command.hpp"

namespace server {

void enter_execute(cmd::Registry& r);
void enter_function(cmd::Registry& r);
void enter_return(cmd::Registry& r);

}  // namespace server
