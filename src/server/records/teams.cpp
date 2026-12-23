// SPDX-License-Identifier: GPL-3.0-or-later
// Teams, and what follows from being of one (docs/conventions/records.md, "Teams"). By class and method (26.3):
//   PlayerTeam (formatNameForTeam, getFormattedName, getFormattedDisplayName), Team.isAlliedTo;
//   Entity (getTeam, doTeamsAllowDamage, considersEntityAsAlly, getScoreboardName), TamableAnimal.getTeam,
//   EntitySelector.pushableBy; Scoreboard (addPlayerToTeam, entityRemoved), ConversionType.convertCommon;
//   ServerPlayer.die, PlayerList (broadcastSystemToTeam, broadcastSystemToAllExceptTeam), TeamMsgCommand.sendMessage.
//
// The teams themselves are the server's one scoreboard's (server/records/scoreboard.hpp). A game reads a snapshot of them that
// never changes, and has a number by entity slot: whose team who stands there is of (entity/teams.hpp).
//
// What a client does by itself with what it is told of the teams, and nothing here asks: who is seen though invisible
// (Entity.isInvisibleTo has no caller but a client), whose name is over its head (nameTagVisibility), the colour of who glows,
// the names in the tab list, and that a player does not push, or is not pushed by, whom the two teams' rules hold apart.
#include "server/records/teams.hpp"

#include "base/log.hpp"
#include "server/commands/command.hpp"

namespace server {

using namespace proto;
using text::Color;
using text::Text;

// ---------------------------------------------------------------------------- how a team shows a name

namespace {

// What a team was given to put in a line, or nothing, where that is more than a line has (it was not a command that wrote it).
Text part(const std::vector<u8>& tag) { return tag.empty() || !fits_a_line(tag, kMostTeamText) ? Text() : Text::encoded(tag); }

Text coloured(const Team& team, Text text) {  // applyColor. (TeamColor's sixteen are TextColor's, in the same order.)
    if (team.color != Team::kNoColor) text.color(static_cast<Color>(team.color));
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

bool uuid_of_holder(std::string_view name, Uuid& id) {
    if (name.size() != 36) return false;
    u64 half[2] = {0, 0};
    u32 digits = 0;
    for (usize i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
            continue;
        }
        const u32 v = c >= '0' && c <= '9'   ? static_cast<u32>(c - '0')
                      : c >= 'a' && c <= 'f' ? static_cast<u32>(c - 'a') + 10
                                             : 16;
        if (v == 16) return false;
        half[digits / 16] = half[digits / 16] << 4 | v;
        ++digits;
    }
    id = {half[0], half[1]};
    return true;
}

// ---------------------------------------------------------------------------- whose team somebody is of

// Whether anything of the scoreboard changed since this game looked last is one load; a score that did is one look more, at
// whether the teams are what they were.
void Game::follow_teams() {
    Scoreboard& board = shared_.scoreboard();
    const u64 logged = board.logged();
    if (LIKELY(logged == teams_logged_)) return;
    teams_logged_ = logged;  // (read first: what is written while this looks is looked at with the next loop)
    std::shared_ptr<const TeamView> now = board.teams();
    if (now == teams_) return;
    const usize count = std::min<usize>(now->teams.size(), 0x10000);  // (a number of one is sixteen bits: TeamView::of)
    std::vector<std::pair<Uuid, u16>> named;
    if (count > 1) {
        const Scoreboard::Held held(board);
        for (usize t = 1; t < count; ++t)
            for (const std::string& who : held.members(now->teams[t].name))
                if (Uuid id; uuid_of_holder(who, id)) named.emplace_back(id, static_cast<u16>(t));
    }
    const std::shared_ptr<const TeamView> was = std::exchange(teams_, std::move(now));
    ++teams_seen_;
    ents_.teams.begin(count <= 1, std::move(named), teams_had_);
    teams_hold_ = teams_spare_ = false;
    for (usize t = 1; t < count; ++t) {
        teams_hold_ |= teams_->teams[t].collision != Team::kPushAlways;
        teams_spare_ |= !teams_->teams[t].friendly_fire;
    }
    const u32 np = static_cast<u32>(players_.size());
    if (count > 1)
        for (u32 pi = 0; pi < np; ++pi) ents_.teams.put(ents_.slot[pi], teams_->of(players_[pi].name));
    for (const auto& [id, team] : ents_.teams.named())
        if (const u32 row = ents_.find(id); row != kNone && row >= np) ents_.teams.put(ents_.slot[row], team);
    // Two that stand in one another and were held apart push each other from here on, and the other way about: who rests has to
    // be asked again (docs/conventions/physics.md).
    for (u32 slot = 0, n = ents_.slot_count(); slot < n; ++slot) {
        const u16 before = slot < teams_had_.size() ? teams_had_[slot] : u16{0}, after = ents_.teams.of(slot);
        if (LIKELY((before | after) == 0)) continue;
        const Team &old = was->teams[before], &its = teams_->teams[after];
        if (old.collision != its.collision || old.name != its.name) wake(slot);
    }
}

// "PlayerTeam ownTeam = super.getTeam(); if (ownTeam != null) return ownTeam; if (isTame()) { LivingEntity owner =
// getRootOwner(); if (owner != null) return owner.getTeam(); } return null" - of what may be tame; Entity's of the rest.
u32 Game::team_among(u32 row) const {
    const u32 own = ents_.teams.of(ents_.slot[row]);
    if (LIKELY(own != 0 || !is_tame(row))) return own;
    // (Who its owner is is written down where it was found: Game::referred.)
    if (const u32 owner = const_cast<Game*>(this)->root_owner(row); owner != kNone) return ents_.teams.of(ents_.slot[owner]);
    const Roster::Row* away = owner_elsewhere(row);
    return away ? teams_->of(away->name) : 0;
}

bool Game::spared_by_team(u32 row, u32 other) const {
    const u32 team = team_among(row);
    return team != 0 && !teams_->teams[team].friendly_fire && team == team_among(other);
}

bool Game::pushes_by_team(u32 row, u32 other) const {
    const u32 own = team_among(row), theirs = team_among(other);
    return rules_let_push(teams_->teams[own].collision, teams_->teams[theirs].collision, own != 0 && own == theirs);
}

// ---------------------------------------------------------------------------- who joins one, and who leaves

std::string Game::Teams::holder(const Game& g, u32 row) {
    return row < g.players_.size() ? g.players_[row].name : text::uuid_string(g.ents_.uuid[row]);
}

void Game::Teams::written(Game& g) {
    g.follow_teams();
    g.tell_scoreboard();
}

bool Game::Teams::join(Game& g, u32 row, std::string_view team) {
    if (!Scoreboard::Held(g.shared_.scoreboard()).join_team(holder(g, row), team)) return false;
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
        const std::string made = holder(g, to), old = holder(g, from);
        Scoreboard::Held held(g.shared_.scoreboard());
        if (!held.join_team(made, team)) return;  // (it was taken away in this very moment, in another dimension)
        if (held.team_of(old) == team) held.leave_team(old);
    }
    written(g);
}

// "if (!(entity instanceof Player) && !entity.isAlive()) { resetAllPlayerScores(entity); removePlayerFromTeam(entity.
// getScoreboardName()) }", of what was removed for good (EntityCallbacks.onDestroyed): a loop's worth at once, before the loop
// ends.
void Game::Teams::strike_off(Game& g) {
    const std::vector<Uuid> gone = std::exchange(g.ents_.teams.gone, {});
    {
        Scoreboard::Held held(g.shared_.scoreboard());
        for (const Uuid& id : gone) held.leave_team(text::uuid_string(id));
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

void Game::Teams::hear(Game& g, u32 pi, u8 audience, std::span<const u8> rest) {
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
    if (audience == Tell::kTeamChat) return g.chat_one(pi, what);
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
    const u8 whom = its == 0 ? u8{Team::kAlways} : g.teams_->teams[its].death_messages;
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
        team_shown(g.teams_->teams[its]).hover_text(Text::translatable("chat.type.team.hover")).suggest_command("/teammsg ");
    i32 receivers = 0;
    for (u32 pi = 0; pi < np; ++pi) receivers += pi == row || g.team_of(pi) == its;
    i32 away = 0;
    g.others_.each([&](const Roster::Row& other) { away += g.teams_->of(other.name) == its; });
    if (receivers + away == 0) return 0;
    if (row < np) g.send_chat(row, m, reg::chat_type::kTeamMsgCommandOutgoing, sender, &team);
    if (receivers + away > (row < np)) {
        g.encode_chat(m, reg::chat_type::kTeamMsgCommandIncoming, sender, &team);
        for (u32 pi = 0; pi < np; ++pi)
            if (pi != row && g.team_of(pi) == its) g.deliver_chat(pi, m.system());
        if (m.system())
            g.tell_team(Tell::kTeamChatFull, g.team_name(its), {}, {g.scratch_.data, g.scratch_.len});
        else
            g.tell_team(Tell::kTeamChat, g.team_name(its), {}, {g.chat_tail_.data, g.chat_tail_.len});
    }
    return receivers + away;
}

}  // namespace server
