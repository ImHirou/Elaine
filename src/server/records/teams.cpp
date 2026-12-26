// SPDX-License-Identifier: GPL-3.0-or-later
// Teams, and what follows from being of one (docs/conventions/records.md, "Teams"). By class and method (26.3):
//   PlayerTeam (formatNameForTeam, getFormattedName, getFormattedDisplayName), Team.isAlliedTo;
//   Entity (getTeam, doTeamsAllowDamage, considersEntityAsAlly, getScoreboardName), TamableAnimal.getTeam,
//   EntitySelector.pushableBy; Scoreboard.addPlayerToTeam, ConversionType.convertCommon;
//   ServerPlayer.die, PlayerList (broadcastSystemToTeam, broadcastSystemToAllExceptTeam), TeamMsgCommand.sendMessage.
//
// The teams themselves are the server's one scoreboard's (server/records/scoreboard.hpp). A game reads a snapshot of them that
// never changes, and who has joined and left since; and it has a number by entity slot: whose team who stands there is of
// (entity/teams.hpp).
//
// What a client does by itself with what it is told of the teams, and nothing here asks: who is seen though invisible
// (Entity.isInvisibleTo has no caller but a client), whose name is over its head (nameTagVisibility), the colour of who glows,
// the names in the tab list, and that a player does not push, or is not pushed by, whom the two teams' rules hold apart.
#include "server/records/teams.hpp"

#include "base/log.hpp"
#include "server/commands/command.hpp"
#include "server/locator.hpp"
#include "server/records/scores.hpp"

namespace server {

using namespace proto;
using text::Color;
using text::Text;

// ---------------------------------------------------------------------------- how a team shows a name

namespace {

// What a team was given to put in a line, or nothing, where that is more than a line has (it was not a command that wrote it).
Text part(const std::vector<u8>& tag) { return tag.empty() || !fits_a_line(tag, kMostTeamText) ? Text() : Text::encoded(tag); }

Text coloured(const Team& team, Text text) {  // applyColor. (TeamColor's sixteen are TextColor's, in the same order.)
    if (team.color < 16) text.color(static_cast<Color>(team.color));
    return text;
}

}  // namespace

Text name_in_team(const Team* team, Text name) {
    if (team == nullptr) return name;
    // "applyColor(Component.empty().append(playerPrefix).append(teamMemberName).append(playerSuffix))"
    return coloured(*team, Text().append(part(team->prefix)).append(std::move(name)).append(part(team->suffix)));
}

Text team_shown(const Team& team) {
    // "applyColor(ComponentUtils.wrapInSquareBrackets(displayName.copy().withStyle(displayNameStyle)))"
    Text name = team.display_name.empty() || !fits_a_line(team.display_name, kMostTeamText) ? Text::literal(team.name)
                                                                                            : Text::encoded(team.display_name);
    name.insertion(team.name).hover_text(Text::literal(team.name));
    return coloured(team, Text::translatable("chat.square_brackets").arg(std::move(name)));
}

// ---------------------------------------------------------------------------- whose team somebody is of

// Whether anything of the teams changed since this game looked last is one load. What did is taken in at the least cost there is:
// a team that is another is another - its members' numbers are what they were -, somebody who joined or left is one name in a
// table, and only where there is one team more or less, or as many have joined as there are, is everybody counted anew.
void Game::follow_teams() {
    Scoreboard& board = shared_.scoreboard();
    if (LIKELY(board.teams_changed() == teams_.changed)) return;
    const std::shared_ptr<const TeamView> was = teams_.view;
    board.teams(teams_);
    const TeamView& now = *teams_.view;
    ++teams_seen_;
    const u32 np = static_cast<u32>(players_.size());
    const bool held = teams_hold_, counted = was->roll != now.roll;
    if (counted) {
        ents_.teams.begin(now.teams.size() <= 1, now.roll->uuids, teams_had_);
        teams_since_.clear();
        if (now.teams.size() > 1)
            for (u32 pi = 0; pi < np; ++pi) ents_.teams.put(ents_.slot[pi], now.roll->of(players_[pi].name));
        if (ents_.teams.named() < ents_.size()) {
            ents_.teams.each_named([&](const Uuid& id) {
                if (const u32 row = ents_.find(id); row != kNone && row >= np) ents_.teams.enter(ents_.slot[row], id);
            });
        } else {
            for (u32 row = np; row < ents_.size(); ++row) ents_.teams.enter(ents_.slot[row], ents_.uuid[row]);
        }
    }
    if (was != teams_.view) {
        teams_hold_ = teams_spare_ = false;
        for (usize t = 1; t < now.teams.size(); ++t) {
            teams_hold_ |= now.teams[t].collision != Team::kPushAlways;
            teams_spare_ |= !now.teams[t].friendly_fire;
        }
    }
    bool players = false;  // (somebody by a name joined or left: whoever is theirs did with them, wherever they are)
    for (const TeamChange& news : teams_.news) {
        teams_since_[news.member] = news.team;
        if (Uuid id; uuid_of_holder(news.member, id)) {
            ents_.teams.name(id, news.team);
            if (const u32 row = ents_.find(id); row != kNone && row >= np) {
                ents_.teams.put(ents_.slot[row], news.team);
                if (UNLIKELY(teams_hold_)) wake(ents_.slot[row]);
            }
            continue;
        }
        players = true;
        for (u32 pi = 0; pi < np; ++pi)
            if (players_[pi].name == news.member) ents_.teams.put(ents_.slot[pi], news.team);
    }
    if (UNLIKELY(teams_hold_ || held) && (players || was != teams_.view)) teams_wake(was == teams_.view);
    Locator::teams_changed(*this);  // ServerScoreboard.updatePlayerWaypoint, updateTeamWaypoints
}

// Two that stand in one another and were held apart push each other from here on, and the other way about: who rests is asked
// again (docs/conventions/physics.md). Whoever is of a team, or was; and whoever is tame, whose team is its owner's: that one may
// be anywhere. `tame_alone`: no team is another, and who joined or left has been woken. (An owner that is no player, which only a
// tag makes, wakes nobody.)
void Game::teams_wake(bool tame_alone) {
    for (u32 slot = 0, n = static_cast<u32>(movers_.size()); slot < n; ++slot) {
        if (LIKELY(!movers_[slot].asleep)) continue;
        const bool of = !tame_alone && (ents_.teams.of(slot) != 0 || (slot < teams_had_.size() && teams_had_[slot] != 0));
        if (of || is_tame(ents_.by_slot(slot))) wake(slot);
    }
    teams_had_.clear();
}

u32 Game::team_by_name(const std::string& name) const {
    if (LIKELY(teams_since_.empty())) return teams_.view->roll->of(name);
    const auto since = teams_since_.find(name);
    return since != teams_since_.end() ? since->second : teams_.view->roll->of(name);
}

// "PlayerTeam ownTeam = super.getTeam(); if (ownTeam != null) return ownTeam; if (isTame()) { LivingEntity owner =
// getRootOwner(); if (owner != null) return owner.getTeam(); } return null" - of what may be tame; Entity's of the rest.
u32 Game::team_among(u32 row) const {
    const u32 own = ents_.teams.of(ents_.slot[row]);
    if (LIKELY(own != 0 || !is_tame(row))) return own;
    // (Who its owner is is written down where it was found: Game::referred.)
    if (const u32 owner = const_cast<Game*>(this)->root_owner(row); owner != kNone) return ents_.teams.of(ents_.slot[owner]);
    const Roster::Row* away = owner_elsewhere(row);
    return away ? team_by_name(away->name) : 0;
}

bool Game::spared_by_team(u32 row, u32 other) const {
    const u32 team = team_among(row);
    return team != 0 && !teams_.view->teams[team].friendly_fire && team == team_among(other);
}

bool Game::pushes_by_team(u32 row, u32 other) const {
    const u32 own = team_among(row), theirs = team_among(other);
    return rules_let_push(teams_.view->teams[own].collision, teams_.view->teams[theirs].collision, own != 0 && own == theirs);
}

// ---------------------------------------------------------------------------- who joins one, and who leaves

void Game::Teams::written(Game& g) {
    g.follow_teams();
    g.tell_scoreboard();
}

bool Game::Teams::join(Game& g, u32 row, std::string_view team) {
    if (!Scoreboard::Held(g.scoreboard()).join_team(Scores::name_of(g, row), team)) return false;
    written(g);
    return true;
}

// "scoreboard.addPlayerToTeam(to.getStringUUID(), params.team()); if (from.getTeam() != null && from.getTeam() == params.team())
// scoreboard.removePlayerFromTeam(from.getStringUUID(), from.getTeam())"
void Game::Teams::hand_on(Game& g, u32 from_slot, u32 to_slot, const std::string& team) {
    if (LIKELY(team.empty())) return;
    const u32 from = g.ents_.by_slot(from_slot), to = g.ents_.by_slot(to_slot);
    if (from == kNone || to == kNone) return;
    {
        const std::string made = Scores::name_of(g, to), old = Scores::name_of(g, from);
        Scoreboard::Held held(g.scoreboard());
        if (!held.join_team(made, team)) return;  // (it was taken away in this very moment, in another dimension)
        if (held.team_of(old) == team) held.leave_team(old);
    }
    written(g);
}

// ---------------------------------------------------------------------------- what is said to a team, and to the others

// The players of this game that are meant have been told: those of the others, through the hub (Game::say).
void Game::tell_team(Tell::Audience audience, std::string_view team, const Uuid& but, std::span<const u8> what) {
    if (UNLIKELY(sizeof(Tell) + sizeof(TeamTell) + team.size() + what.size() > kMaxSaid)) {
        LOG_WARN("%zu bytes for a team are not passed on to the other dimensions: more than a record holds", what.size());
        return;
    }
    const Tell tell{audience};
    const TeamTell whom{but.hi, but.lo, static_cast<u32>(team.size())};
    std::vector<u8> head(sizeof tell);
    std::memcpy(head.data(), &tell, sizeof tell);
    const std::vector<u8> rest = word_with(whom, {reinterpret_cast<const u8*>(team.data()), team.size()});
    head.insert(head.end(), rest.begin(), rest.end());
    say(MailKind::kTell, head, what);
}

// A player's words to its team, for those of this game's who are of it: the line is begun once.
void Game::Teams::hear_words(Game& g, std::span<const u8> rest) {
    g.follow_teams();  // (as below)
    TeamTell whom;
    if (rest.size() < sizeof whom) return;
    std::memcpy(&whom, rest.data(), sizeof whom);
    rest = rest.subspan(sizeof whom);
    if (whom.name_len > rest.size()) return;
    const std::string_view name{reinterpret_cast<const char*>(rest.data()), whom.name_len};
    if (!g.begin_heard_chat(rest.subspan(whom.name_len), chat::Relay::Reach::kSome)) return;
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (const u32 its = g.team_of(pi); its != 0 && g.team_name(its) == name) g.chat_one(pi);
}

void Game::Teams::hear(Game& g, u32 pi, u8 audience, std::span<const u8> rest) {
    g.follow_teams();  // (whoever says it to them may have joined them to the team in the same tick)
    TeamTell whom;
    if (rest.size() < sizeof whom) return;
    std::memcpy(&whom, rest.data(), sizeof whom);
    rest = rest.subspan(sizeof whom);
    if (whom.name_len > rest.size()) return;
    const std::string_view name{reinterpret_cast<const char*>(rest.data()), whom.name_len};
    const std::span<const u8> what = rest.subspan(whom.name_len);
    const u32 its = g.team_of(pi);
    const bool of = its != 0 && g.team_name(its) == name;
    if (of == (audience == Tell::kOthersShown)) return;
    if (g.players_[pi].uuid == Uuid{whom.but_hi, whom.but_lo}) return;
    if (audience == Tell::kTeamChat) {  // (to one who was on the way when its team heard it: hear_words)
        if (g.begin_heard_chat(what, chat::Relay::Reach::kLate)) g.chat_one(pi);
        return;
    }
    const u8 chat = g.chat_visibility_[pi];
    if (audience == Tell::kTeamChatFull ? chat != sb::ClientInformation::kChatFull : chat == sb::ClientInformation::kChatHidden)
        return;
    g.out(pi).append(what.data(), what.size());
}

// "Team team = getTeam(); if (team == null || team.getDeathMessageVisibility() == ALWAYS) broadcastSystemMessage(deathMessage,
// false); else if (... == HIDE_FOR_OTHER_TEAMS) broadcastSystemToTeam(this, deathMessage); else if (... == HIDE_FOR_OWN_TEAM)
// broadcastSystemToAllExceptTeam(this, deathMessage)" - which neither the console hears nor, of its own team, the dead.
void Game::Teams::tell_death(Game& g, u32 pi, const Text& message) {
    const u32 its = g.team_of(pi);
    const u8 whom = its == 0 ? u8{Team::kAlways} : g.teams_.view->teams[its].death_messages;
    if (LIKELY(whom == Team::kAlways)) return g.broadcast_system(message);
    if (whom == Team::kNever) return;
    g.text_scratch_.clear();
    message.encode(g.text_scratch_);
    g.scratch_.clear();
    if (!try_write_packet(g.scratch_, g.s_.compression_threshold,
                          cb::SystemChatComponent{{g.text_scratch_.data, g.text_scratch_.len}}))
        return;
    for (u32 i = 0; i < g.players_.size(); ++i)
        if (i != pi && hears_of_death(whom, g.team_of(i) == its) && g.chat_visibility_[i] != sb::ClientInformation::kChatHidden)
            g.out(i).append(g.scratch_.data, g.scratch_.len);
    g.tell_team(whom == Team::kHideForOtherTeams ? Tell::kTeamShown : Tell::kOthersShown, g.team_name(its), g.players_[pi].uuid,
                {g.scratch_.data, g.scratch_.len});
}

// "receivers = server.getPlayerList().getPlayers().stream().filter(receiver -> receiver == entity || receiver.getTeam() ==
// team)": of every dimension. Each is sent the words with the team's name - its hover, and a click that writes to the team -, and
// who says them reads "-> [team] <name> ...".
i32 Game::Teams::message(Game& g, u32 row, const ChatMessage& m, const Text& sender) {
    const u32 its = g.team_of(row), np = static_cast<u32>(g.players_.size());
    if (its == 0) return 0;
    // "getFormattedDisplayName().withStyle(SUGGEST_STYLE)"
    const Text team =
        team_shown(g.teams_.view->teams[its]).hover_text(Text::translatable("chat.type.team.hover")).suggest_command("/teammsg ");
    i32 receivers = 0;
    for (u32 pi = 0; pi < np; ++pi) receivers += pi == row || g.team_of(pi) == its;
    i32 away = 0;
    g.others_.each([&](const Roster::Row& other) { away += g.team_by_name(other.name) == its; });
    if (receivers + away == 0) return 0;
    if (row < np) g.send_chat(row, m, reg::chat_type::kTeamMsgCommandOutgoing, sender, &team);
    if (receivers + away > (row < np)) {
        g.encode_chat(m, reg::chat_type::kTeamMsgCommandIncoming, sender, &team, chat::Relay::Reach::kSome);
        for (u32 pi = 0; pi < np; ++pi)
            if (pi != row && g.team_of(pi) == its) g.deliver_chat(pi, m.system());
        if (m.system())
            g.tell_team(Tell::kTeamChatFull, g.team_name(its), {}, {g.scratch_.data, g.scratch_.len});
        else
            g.tell_team(Tell::kTeamChat, g.team_name(its), {}, g.chat_relay_.record());
    }
    return receivers + away;
}

}  // namespace server
