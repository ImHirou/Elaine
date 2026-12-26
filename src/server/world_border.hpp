// SPDX-License-Identifier: GPL-3.0-or-later
// /worldborder: WorldBorderCommand (26.3), a method of its for each. What it is about is the border of the dimension the line is
// run in (server/world_border.cpp, world/border.hpp).
#pragma once

#include "server/commands/command.hpp"
#include "server/game.hpp"

namespace server {

struct Game::Borders {
    static i32 add(cmd::Invocation& in);
    static i32 set(cmd::Invocation& in);
    static i32 center(cmd::Invocation& in);
    static i32 damage_amount(cmd::Invocation& in);
    static i32 damage_buffer(cmd::Invocation& in);
    static i32 get(cmd::Invocation& in);
    static i32 warning_distance(cmd::Invocation& in);
    static i32 warning_time(cmd::Invocation& in);

  private:
    static i32 set_size(cmd::Invocation& in, double distance, i64 ticks);
};

}  // namespace server
