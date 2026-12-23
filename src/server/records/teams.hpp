// SPDX-License-Identifier: GPL-3.0-or-later
// Teams, but for the store they lie in (server/records/scoreboard.hpp): how a team shows a name, who may push whom, who joins and
// leaves; docs/conventions/records.md, "Teams". Whose team somebody is of is asked of the game: Game::team_of, same_team,
// allied, can_harm_player.
#pragma once

#include <string>
#include <string_view>

#include "server/game.hpp"

namespace server {

// The most bytes of a text of a team - its name as it is shown, what goes before a member's name and behind it: they are in every
// line that names one, and what is more is not shown there. (Vanilla has no bound but its packet's.)
inline constexpr usize kMostTeamText = item::kHeavyPatchBytes;

// PlayerTeam.formatNameForTeam(team, name): what goes before the name and behind it, all of it in the team's colour - or the name
// as it is (null: of no team).
text::Text name_in_team(const Team* team, text::Text name);
// PlayerTeam.getFormattedDisplayName: "[Reds]", in its colour, the name of it where it is pointed at.
text::Text team_shown(const Team& team);

// EntitySelector.pushableBy, of a rule (Team::Collision) and another: may who is of the one push who is of the other? `same`:
// they are of one team. (Who is of none has Team::kPushAlways.)
constexpr bool rules_let_push(u8 own, u8 theirs, bool same) {
    if (own == Team::kPushNever || theirs == Team::kPushNever) return false;
    // "if ((ownCollisionRule == PUSH_OWN_TEAM || theirCollisionRule == PUSH_OWN_TEAM) && sameTeam) return false" - the names are
    // the wrong way round in vanilla: what "pushOwnTeam" holds off is its own.
    if ((own == Team::kPushOwnTeam || theirs == Team::kPushOwnTeam) && same) return false;
    return !((own == Team::kPushOtherTeams || theirs == Team::kPushOtherTeams) && !same);
}

// ServerPlayer.die: does somebody hear of the death of one whose team has this deathMessageVisibility (Team::Visibility)? `same`:
// they are of that team.
constexpr bool hears_of_death(u8 visibility, bool same) {
    return visibility == Team::kAlways || (visibility == Team::kHideForOtherTeams && same) ||
           (visibility == Team::kHideForOwnTeam && !same);
}

// Entity.getStringUUID the other way: the UUID that `name` is, written as an entity's name in the scoreboard is - small letters,
// all thirty-six. False: it is a player's name, or anything else.
bool uuid_of_holder(std::string_view name, Uuid& id);

// The names of Team.Visibility and Team.CollisionRule, by id.
inline constexpr std::string_view kVisibilityNames[] = {"always", "never", "hideForOtherTeams", "hideForOwnTeam"};
inline constexpr std::string_view kCollisionNames[] = {"always", "never", "pushOtherTeams", "pushOwnTeam"};

struct Game::Teams {
    static std::string holder(const Game& g, u32 row);  // Entity.getScoreboardName: a player's name, or a UUID as text
    // Scoreboard.addPlayerToTeam(entity.getScoreboardName(), team): out of the one it was of. False: there is no such team.
    static bool join(Game& g, u32 row, std::string_view team);
    // The team it is of, by its name, to be handed on (empty: of none).
    static std::string of(const Game& g, u32 row) { return std::string(g.team_name(g.team_of(row))); }
    // ConversionType.convertCommon, of `params.team()`: who was made of another is of that one's team, and the other no more.
    static void hand_on(Game& g, u32 from_slot, u32 to_slot, const std::string& team);
    // Scoreboard.entityRemoved, of whoever went since the last time (entity::Teams::gone).
    static void strike_off(Game& g);
    // Something was written: this game goes by it, and its players are told, before anything else is said.
    static void written(Game& g);

    // ServerPlayer.die: the death of `pi` is told to everybody, or to those its team says.
    static void tell_death(Game& g, u32 pi, const text::Text& message);
    // A Tell of an audience that goes by a team, for the player `pi`; `rest`: what is behind it.
    static void hear(Game& g, u32 pi, u8 audience, std::span<const u8> rest);
    // TeamMsgCommand.sendMessage, of the entity `row`, which is of a team: how many are told.
    static i32 message(Game& g, u32 row, const ChatMessage& m, const text::Text& sender);

    // /team (server/commands/team.cpp). `self`: the slot of who runs `join` without naming anybody.
    static i32 command(cmd::Invocation& in, u32 self);
    static text::Text called(const Game& g, const std::string& name, const text::Text& shown);
    // TeamArgument.getTeam. False: there is no team of that name, and the source has been told.
    static bool named(cmd::Invocation& in, std::string_view argument, Team& out);
};

}  // namespace server
