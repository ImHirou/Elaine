// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard: objectives, scores, what is shown of them, and teams - ServerScoreboard (docs/conventions/records.md, "The
// scoreboard").
//
// The server has one, every dimension's game reads and writes it, and what a line of a command reads must be what the line before
// it wrote, whichever dimension either ran in: it cannot be mail, nor a copy a game (two dimensions that add one to a score in
// the same tick have added two). So it is behind a mutex, as server::Shared is, and rule 1's "nothing that a tick could want
// twice" is kept by what a game has of its own:
//
//   Scoreboard   the truth. Read and written through Scoreboard::Held, which holds the mutex while it lives.
//   its log      what clients are to be told, in the order it happened: each game tells its own players, and knows how far it has
//                read. Whether there is more is one atomic load a loop.
//   TeamView     a game's look at the teams, a snapshot that never changes: replaced when a team has. Whose team somebody is of
//   is a
//                number by entity slot (Game::team_), so that a fight, a push and a mob's glance cost a load.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/records/stats.hpp"

namespace server {

// ObjectiveCriteria, by one number: a statistic is one by its own (stat::Id), the rest are these.
namespace criterion {
using Id = u32;
inline constexpr Id kOwn = 0x00FF'0000;  // (no kind of statistic is this)
enum : Id {
    kDummy = kOwn,
    kTrigger,
    kDeathCount,
    kPlayerKillCount,
    kTotalKillCount,
    kHealth,
    kFood,
    kAir,
    kArmor,
    kXp,
    kLevel,
    kTeamKill,                       // teamkill.<color>: sixteen, in the order of TeamColor
    kKilledByTeam = kTeamKill + 16,  // killedByTeam.<color>
    kEnd = kKilledByTeam + 16,
};
}  // namespace criterion

// PlayerTeam, as a game reads it.
struct Team {
    enum Visibility : u8 { kAlways, kNever, kHideForOtherTeams, kHideForOwnTeam };   // Team.Visibility, by id
    enum Collision : u8 { kPushAlways, kPushNever, kPushOtherTeams, kPushOwnTeam };  // Team.CollisionRule, by id
    static constexpr u8 kNoColor = 0xFF;

    std::string name;
    std::vector<u8> display_name, prefix, suffix;  // text components, as text::transcode leaves them
    u8 color = kNoColor;                           // TeamColor
    bool friendly_fire = true, see_friendly_invisibles = true;
    u8 name_tags = kAlways, death_messages = kAlways, collision = kPushAlways;
};

// The teams as they were at one moment, and who is of which: a player by its name, anybody else by its UUID
// (Entity.getScoreboardName).
struct TeamView {
    std::vector<Team> teams;                         // [0] is no team
    u16 of(std::string_view scoreboard_name) const;  // which of them; 0: none
};

// The server's one scoreboard. Whoever wants any of it holds it (Held) for as long as it reads and writes, and does nothing else
// meanwhile: no packet is sent, no other mutex is taken, no row is looked up under it. What a change is to be told of is written
// into the log as it is made; the games tell it (Game::tell_scoreboard), which whoever wrote calls when it has let go.
class Scoreboard {
  public:
    Scoreboard();
    ~Scoreboard();
    Scoreboard(const Scoreboard&) = delete;
    Scoreboard& operator=(const Scoreboard&) = delete;

    // How many records the log ever had: a game that has read as many has nothing to tell. Any thread, at any time.
    u64 logged() const { return logged_.load(std::memory_order_acquire); }

    class Held {
      public:
        explicit Held(Scoreboard& board);

        // ---- teams, by their names (Scoreboard.teamsByName, teamsByPlayer). A pointer holds until the next change.
        const Team* team(std::string_view name) const;                     // getPlayerTeam; null: there is none
        void each_team(const std::function<void(const Team&)>& fn) const;  // getPlayerTeams, in the order vanilla hands them out
        std::vector<std::string> members(std::string_view team) const;     // PlayerTeam.getPlayers, in that order
        std::string team_of(std::string_view member) const;                // getPlayersTeam: its name; empty: of none
        bool add_team(Team made);                                          // addPlayerTeam; false: there is one of that name
        void remove_team(std::string_view name);                           // removePlayerTeam: its members are of none
        // What `fn` writes of it (all but its name), then onTeamChanged: everybody is told of the whole team.
        bool change_team(std::string_view name, const std::function<void(Team&)>& fn);
        bool join_team(std::string_view member,
                       std::string_view team);     // addPlayerToTeam: out of the one it is of first; false: no such team
        bool leave_team(std::string_view member);  // removePlayerFromTeam(String); false: it is of none

      private:
        std::lock_guard<std::mutex> lock_;
    };

    // The teams as they are now, for a game to keep (made once for every change, by whoever asks first).
    std::shared_ptr<const TeamView> teams();

  private:
    std::mutex mutex_;
    std::atomic<u64> logged_{0};
};

}  // namespace server
