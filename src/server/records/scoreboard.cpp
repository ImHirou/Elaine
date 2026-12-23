// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard, as a game has it (docs/conventions/records.md, "The scoreboard").
#include "server/records/scoreboard.hpp"

#include "server/game.hpp"

namespace server {

u16 TeamView::of(std::string_view) const { return 0; }

Scoreboard::Scoreboard() = default;
Scoreboard::~Scoreboard() = default;
std::shared_ptr<const TeamView> Scoreboard::teams() {
    static const auto none = std::make_shared<const TeamView>(TeamView{std::vector<Team>(1)});
    return none;
}

Scoreboard::Held::Held(Scoreboard& board) : lock_(board.mutex_) {}
const Team* Scoreboard::Held::team(std::string_view) const { return nullptr; }
void Scoreboard::Held::each_team(const std::function<void(const Team&)>&) const {}
std::vector<std::string> Scoreboard::Held::members(std::string_view) const { return {}; }
std::string Scoreboard::Held::team_of(std::string_view) const { return {}; }
bool Scoreboard::Held::add_team(Team) { return false; }
void Scoreboard::Held::remove_team(std::string_view) {}
bool Scoreboard::Held::change_team(std::string_view, const std::function<void(Team&)>&) { return false; }
bool Scoreboard::Held::join_team(std::string_view, std::string_view) { return false; }
bool Scoreboard::Held::leave_team(std::string_view) { return false; }

void Game::send_scoreboard(u32) {}
void Game::tell_scoreboard() {}
void Game::score_add(u32, criterion::Id, i32) {}
void Game::score_set(u32, criterion::Id, i32) {}

}  // namespace server
