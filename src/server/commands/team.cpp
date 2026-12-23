// SPDX-License-Identifier: GPL-3.0-or-later
// /team: TeamCommand (26.3), a method of its for each - what it asks, in which order, what it writes, what it says, what it
// returns. The teams lie in the server's one scoreboard (server/records/scoreboard.hpp): whichever dimension a line runs in, it
// reads what the line before it wrote.
//
// What is written is told as vanilla tells it: a packet a setter, so of a team that is made with a name two. The answer comes
// behind those (Teams::written), and names whom it is about as they are called by then - somebody who has just joined, with
// their new team's colour.
//
// TeamArgument and TeamColorArgument are server/commands/command.cpp's, ScoreHolderArgument the scoreboard's
// (server/records/score_holders.hpp). /teammsg: Commands::teammsg, Teams::message.
#include <algorithm>

#include "server/commands/command.hpp"
#include "server/records/score_holders.hpp"
#include "server/records/teams.hpp"
#include "text/text.hpp"

namespace server {

using cmd::Invocation;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }
Text tr(std::string key, std::string_view more) {
    key += more;
    return Text::translatable(key);
}

// ComponentUtils.formatList: the one, or all of them with grey commas between.
Text format_list(std::vector<Text> each) {
    if (each.size() == 1) return std::move(each[0]);
    Text all;
    for (usize i = 0; i < each.size(); ++i) {
        if (i) all.append(Text::literal(", ").color(Color::kGray));
        all.append(std::move(each[i]));
    }
    return all;
}

// ComponentUtils.formatList(Collection<String>): in the order of the alphabet - String.compareTo, of what is ASCII -, in green.
Text format_names(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    std::vector<Text> each;
    each.reserve(names.size());
    for (const std::string& name : names) each.push_back(Text::literal(name).color(Color::kGreen));
    return format_list(std::move(each));
}

std::vector<u8> encoded(const Text& text) {
    base::ByteBuf out;
    text.encode(out);
    return {out.data, out.data + out.len};
}

// What stands behind a word of a table; its size, if it is none of them.
template <usize N>
u8 place_of(const std::string_view (&names)[N], std::string_view word) {
    return static_cast<u8>(std::find(std::begin(names), std::end(names), word) - std::begin(names));
}

}  // namespace

bool Game::Teams::named(Invocation& in, std::string_view argument, Team& out) {
    const std::string& name = in.value(argument)->text;
    {
        const Scoreboard::Held held(in.game.shared_.scoreboard());
        if (const Team* team = held.team(name)) {
            out = *team;
            return true;
        }
    }
    in.fail(tr("team.notFound").arg(name));
    return false;
}

// ScoreHolder.getFeedbackDisplayName, as it is by now - "displayName.copy().withStyle(style -> style.withHoverEvent(new
// ShowText(Component.literal(getScoreboardName()))))" - and not as it was before it joined a team or left one. (But of an entity
// that is in another dimension: that one's game wrote its name, as it was called when the line was typed.)
Text Game::Teams::called(const Game& g, const std::string& name, const Text& shown) {
    if (encoded(shown) == encoded(Text::literal(name))) return shown;  // (ScoreHolder.forNameOnly: nobody but a name)
    const auto here = [&](u32 row) { return g.display_name(row).hover_text(Text::literal(name)); };
    if (Uuid id; uuid_of_holder(name, id)) {
        const u32 row = const_cast<Game&>(g).ents_.find(id);
        return row != kNone ? here(row) : shown;
    }
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (g.players_[pi].name == name) return here(pi);
    Text away = shown;
    g.others_.each([&](const Roster::Row& row) {
        if (row.name == name) away = g.player_display_name(row.name, row.uuid).hover_text(Text::literal(name));
    });
    return away;
}

i32 Game::Teams::command(Invocation& in, u32 self) {
    Game& g = in.game;
    Scoreboard& board = g.shared_.scoreboard();
    const std::string_view what = in.steps[1].name;
    // ComponentArgument.getResolvedComponent. False: it is no text of a team here - more than kMostTeamText bytes, or nested
    // deeper than a client reads -, and the source has been told. (What in it stands for a score is the scoreboard's to put in
    // its place: Scores::resolved, server/records/scores.hpp.)
    const auto text_of = [&](std::string_view argument, std::vector<u8>& out) {
        out = in.value(argument)->tag;
        return fits_a_line(out, kMostTeamText) || in.fail(Text::literal("That text is too large for this server"));
    };
    const auto teams = [&] {  // getPlayerTeams().size()
        i32 n = 0;
        Scoreboard::Held(board).each_team([&](const Team&) { ++n; });
        return n;
    };

    if (what == "leave") {  // leaveTeam
        std::vector<ScoreHolder> members;
        if (!score_holders(in, "members", true, members)) return 0;
        i32 left = 0;
        const ScoreHolder* only = nullptr;
        {
            Scoreboard::Held held(board);
            for (const ScoreHolder& member : members)
                if (held.leave_team(member.name)) ++left, only = &member;
        }
        if (left != 0) written(g);
        in.success(left == 1 ? tr("commands.team.leave.success.single").arg(called(g, only->name, only->shown))
                             : tr("commands.team.leave.success.multiple").arg(left));
        return left;
    }
    if (what == "add") {  // createTeam
        std::vector<u8> shown;
        if (in.value("displayName") && !text_of("displayName", shown)) return 0;
        Team made;
        made.name = in.value("team")->text;
        // (It stands wherever the team is named, twice beside what it is called: it is held to what its texts are.)
        if (made.name.size() > kMostTeamText) return in.fail(Text::literal("That name is too large for this server"));
        made.display_name = encoded(Text::literal(made.name));
        bool is_new;
        {
            Scoreboard::Held held(board);
            is_new = held.add_team(made);
            if (!shown.empty()) made.display_name = shown;
            // "team.setDisplayName(displayName)": a change of its own, whatever it is called
            if (is_new) held.change_team(made.name, [&](Team& team) { team.display_name = made.display_name; });
        }
        if (!is_new) return in.fail(tr("commands.team.add.duplicate"));
        written(g);
        in.success(tr("commands.team.add.success").arg(team_shown(made)));
        return teams();
    }
    if (what == "list" && !in.value("team")) {  // listTeams
        std::vector<Team> all;  // (what is made of them is made when nobody waits for the scoreboard any more)
        Scoreboard::Held(board).each_team([&](const Team& team) { all.push_back(team); });
        std::vector<Text> names;
        names.reserve(all.size());
        for (const Team& team : all) names.push_back(team_shown(team));
        const i32 n = static_cast<i32>(names.size());
        in.success(n == 0 ? tr("commands.team.list.teams.empty")
                          : tr("commands.team.list.teams.success").arg(n).arg(format_list(std::move(names))),
                   false);
        return n;
    }

    Team team;
    if (!named(in, "team", team)) return 0;
    if (what == "list") {  // listMembers
        std::vector<std::string> members = Scoreboard::Held(board).members(team.name);
        const i32 n = static_cast<i32>(members.size());
        in.success(
            n == 0 ? tr("commands.team.list.members.empty").arg(team_shown(team))
                   : tr("commands.team.list.members.success").arg(team_shown(team)).arg(n).arg(format_names(std::move(members))),
            false);
        return n;
    }
    if (what == "remove") {  // deleteTeam
        Scoreboard::Held(board).remove_team(team.name);
        written(g);
        in.success(tr("commands.team.remove.success").arg(team_shown(team)));
        return teams();
    }
    if (what == "empty") {  // emptyTeam
        i32 n = 0;
        {
            Scoreboard::Held held(board);
            for (const std::string& member : held.members(team.name)) n += held.leave_team(member);
        }
        if (n == 0) return in.fail(tr("commands.team.empty.unchanged"));
        written(g);
        in.success(tr("commands.team.empty.success").arg(n).arg(team_shown(team)));
        return n;
    }
    if (what == "join") {  // joinTeam
        std::vector<ScoreHolder> members;
        if (in.value("members")) {
            if (!score_holders(in, "members", true, members)) return 0;
        } else {
            const u32 row = g.ents_.by_slot(self);
            members.push_back({holder(g, row), g.display_name(row)});
        }
        i32 joined = 0;
        const ScoreHolder* only = nullptr;
        {
            Scoreboard::Held held(board);
            for (const ScoreHolder& member : members)
                if (held.join_team(member.name, team.name)) ++joined, only = &member;
        }
        if (joined != 0) written(g);
        in.success(joined == 1
                       ? tr("commands.team.join.success.single").arg(called(g, only->name, only->shown)).arg(team_shown(team))
                       : tr("commands.team.join.success.multiple").arg(joined).arg(team_shown(team)));
        return joined;
    }

    // ---- modify: what is that already is an error, before anything is written - but for what goes before a name and behind it
    const std::string_view of = in.steps[3].name;
    const auto change = [&](const std::function<void(Team&)>& write) {
        write(team);  // (what is said of it is said as it is by then)
        Scoreboard::Held(board).change_team(team.name, write);
        written(g);
    };
    if (of == "displayName") {  // setDisplayName
        std::vector<u8> name;
        if (!text_of("displayName", name)) return 0;
        if (team.display_name == name) return in.fail(tr("commands.team.option.name.unchanged"));
        change([&](Team& t) { t.display_name = name; });
        in.success(tr("commands.team.option.name.success").arg(team_shown(team)));
        return 0;
    }
    if (of == "color") {
        const cmd::Value* value = in.value("value");  // setColor - clearColor, of `reset`
        const u8 color = value ? static_cast<u8>(value->integer) : Team::kNoColor;
        if (team.color == color) return in.fail(tr("commands.team.option.color.unchanged"));
        change([color](Team& t) { t.color = color; });
        in.success(value ? tr("commands.team.option.color.success").arg(team_shown(team)).arg(value->text)
                         : tr("commands.team.option.color.clear.success").arg(team_shown(team)));
        return 0;
    }
    if (of == "friendlyFire" || of == "seeFriendlyInvisibles") {  // setFriendlyFire, setFriendlySight
        const bool fire = of == "friendlyFire", allowed = in.boolean("allowed");
        const std::string key = fire ? "commands.team.option.friendlyfire." : "commands.team.option.seeFriendlyInvisibles.";
        if ((fire ? team.friendly_fire : team.see_friendly_invisibles) == allowed)
            return in.fail(tr(key, allowed ? "alreadyEnabled" : "alreadyDisabled"));
        change([fire, allowed](Team& t) { (fire ? t.friendly_fire : t.see_friendly_invisibles) = allowed; });
        in.success(tr(key, allowed ? "enabled" : "disabled").arg(team_shown(team)));
        return 0;
    }
    if (of == "nametagVisibility" || of == "deathMessageVisibility" || of == "collisionRule") {
        // setNameTagVisibility, setDeathMessageVisibility, setCollision
        const bool collision = of == "collisionRule";
        const std::string_view word = in.steps[4].name;
        const u8 to = collision ? place_of(kCollisionNames, word) : place_of(kVisibilityNames, word);
        u8 Team::* const field = collision                   ? &Team::collision
                                 : of == "nametagVisibility" ? &Team::name_tags
                                                             : &Team::death_messages;
        const std::string key = "commands.team.option." + std::string(of);
        if (team.*field == to) return in.fail(tr(key, ".unchanged"));
        change([field, to](Team& t) { t.*field = to; });
        in.success(tr(key, ".success").arg(team_shown(team)).arg(tr(collision ? "team.collision." : "team.visibility.", word)));
        return 0;
    }
    // setPrefix, setSuffix: said as it was given, and to nobody else
    const bool before = of == "prefix";
    std::vector<u8> given;
    if (!text_of(before ? "prefix" : "suffix", given)) return 0;
    change([&](Team& t) { (before ? t.prefix : t.suffix) = given; });
    in.success(
        tr(before ? "commands.team.option.prefix.success" : "commands.team.option.suffix.success").arg(Text::encoded(given)),
        false);
    return 1;
}

}  // namespace server
