// SPDX-License-Identifier: GPL-3.0-or-later
// Teams: whose team who is in a slot of the entity table is of (entity/teams.hpp), what a game is handed of them when somebody
// joins, leaves or a team is another (Scoreboard::teams), what the two
// teams' rules say of a push and of a death that is told, how a team shows a name (server/records/teams.hpp), and the two types
// of argument /team has. What is expected is the 26.3 jar's: EntitySelector.pushableBy, ServerPlayer.die, PlayerTeam; the tags
// are written out by hand (nbt_bytes.hpp).
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "../nbt_bytes.hpp"
#include "entity/damage.hpp"
#include "entity/store.hpp"
#include "nbt/nbt.hpp"
#include "proto/gen/current.hpp"
#include "proto/packets.hpp"
#include "server/commands/command.hpp"
#include "server/records/teams.hpp"
#include "text/component.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP
#include PROTO_GEN_ENTITIES_HPP

namespace {

using namespace server;
using namespace nbt_bytes;
using Bytes = nbt_bytes::Bytes;
using text::Text;
namespace et = proto::gen::entity_type;

// Whom a roll names by a UUID.
std::shared_ptr<const entity::UuidTeams> named(std::initializer_list<std::pair<Uuid, u16>> who) {
    auto out = std::make_shared<entity::UuidTeams>();
    for (const auto& [id, team] : who) out->put(id, team);
    return out;
}

// ---------------------------------------------------------------------------- whose team who is in a slot is of

TEST(TeamsBySlot, NobodyIsOfOneUntilSomebodyIs) {
    entity::Teams teams;
    std::vector<u16> had;
    EXPECT_TRUE(teams.none());
    EXPECT_EQ(teams.of(0), 0u);
    EXPECT_EQ(teams.of(100000), 0u);  // (a slot nobody was ever of a team in)
    teams.enter(3, Uuid{0, 9});
    EXPECT_EQ(teams.of(3), 0u);

    teams.begin(false, named({}), had);
    EXPECT_FALSE(teams.none());
    teams.put(7, 2);
    EXPECT_EQ(teams.of(7), 2u);
    EXPECT_EQ(teams.of(6), 0u);
    EXPECT_EQ(teams.of(8), 0u);
    teams.put(7, 0);
    EXPECT_EQ(teams.of(7), 0u);
}

// The teams are counted otherwise: everybody is of none until they are put anew, and what they were is handed back.
TEST(TeamsBySlot, OtherTeamsBeginAnew) {
    entity::Teams teams;
    std::vector<u16> had;
    teams.begin(false, named({{Uuid{1, 1}, u16{1}}}), had);
    teams.enter(4, Uuid{1, 1});
    teams.put(2, 3);
    EXPECT_EQ(teams.of(4), 1u);
    teams.name(Uuid{1, 1}, 9);  // (what was said since is over with it, too)
    teams.begin(false, named({{Uuid{1, 2}, u16{5}}}), had);
    ASSERT_GE(had.size(), 5u);
    EXPECT_EQ(had[2], 3u);
    EXPECT_EQ(had[4], 1u);
    EXPECT_EQ(teams.of(2), 0u);
    EXPECT_EQ(teams.of(4), 0u);
    teams.enter(4, Uuid{1, 1});  // (who is named no more)
    EXPECT_EQ(teams.of(4), 0u);
    teams.enter(4, Uuid{1, 2});
    EXPECT_EQ(teams.of(4), 5u);
    teams.begin(true, named({}), had);
    EXPECT_TRUE(teams.none());
    EXPECT_EQ(teams.of(4), 0u);
}

// Who joins and leaves in between: the last word of each stands, over what the roll says - and where the roll named nobody.
TEST(TeamsBySlot, WhoJoinsSinceIsEntered) {
    entity::Teams teams;
    std::vector<u16> had;
    teams.begin(false, named({}), had);
    teams.name(Uuid{2, 1}, 3);
    teams.enter(1, Uuid{2, 1});
    EXPECT_EQ(teams.of(1), 3u);
    teams.begin(false, named({{Uuid{1, 1}, u16{1}}, {Uuid{1, 2}, u16{2}}}), had);
    teams.name(Uuid{1, 1}, 0);
    teams.name(Uuid{1, 3}, 4);
    teams.name(Uuid{1, 3}, 6);
    for (u32 n = 1; n <= 4; ++n) teams.enter(n, Uuid{1, n});
    EXPECT_EQ(teams.of(1), 0u);
    EXPECT_EQ(teams.of(2), 2u);
    EXPECT_EQ(teams.of(3), 6u);
    EXPECT_EQ(teams.of(4), 0u);
    EXPECT_EQ(teams.named(), 4u);
}

// Many who are named, by UUIDs whose halves are as alike as the ones a tag writes ([I;0,0,0,n]): each finds its own.
TEST(TeamsBySlot, EachIsFoundAmongMany) {
    entity::UuidTeams who;
    EXPECT_EQ(who.of(Uuid{0, 0}), entity::UuidTeams::kUnnamed);
    const auto team_of = [](u32 i) { return static_cast<u16>(1 + i % 700); };
    for (u32 i = 0; i < 3000; ++i) who.put(Uuid{i % 3, i}, team_of(i));
    who.put(Uuid{0, 3}, 0);
    for (u32 i = 0; i < 3000; ++i) ASSERT_EQ(who.of(Uuid{i % 3, i}), i == 3 ? 0u : team_of(i)) << i;
    EXPECT_EQ(who.of(Uuid{7, 7}), entity::UuidTeams::kUnnamed);
    EXPECT_EQ(who.all().size(), 3000u);
    who.clear();
    EXPECT_EQ(who.of(Uuid{0, 0}), entity::UuidTeams::kUnnamed);
}

// The entity table enters who comes, by the UUID it has - the one it is given later, too (a tag's); no player, who is of its team
// by its name. A slot that is free is nobody's.
TEST(TeamsBySlot, TheTableEntersWhoComes) {
    entity::Store s{2};
    entity::Store::Moves mv;
    std::vector<u16> had;
    s.teams.begin(false, named({{Uuid{0, 1}, u16{4}}, {Uuid{0, 2}, u16{6}}, {Uuid{0, 3}, u16{8}}}), had);
    const entity::Handle pig = s.handle(s.create(et::kPig, false, Uuid{0, 1}, 0, 0, 0, 0, 0, mv));
    const entity::Handle cow = s.handle(s.create(et::kCow, false, Uuid{5, 5}, 0, 0, 0, 0, 0, mv));
    const auto of = [&](entity::Handle h) { return s.teams.of(s.slot[s.resolve(h)]); };
    EXPECT_EQ(of(pig), 4u);
    EXPECT_EQ(of(cow), 0u);
    s.set_uuid(s.resolve(cow), Uuid{0, 2});
    EXPECT_EQ(of(cow), 6u);
    // A player that a team names by a UUID is of none by that; and the rows it moves change nothing.
    const entity::Handle player = s.handle(s.create(et::kPlayer, true, Uuid{0, 3}, 0, 0, 0, 0, 0, mv, 1));
    EXPECT_EQ(of(player), 0u);
    EXPECT_EQ(of(pig), 4u);
    EXPECT_EQ(of(cow), 6u);
    const u32 seat = s.slot[s.resolve(player)], slot = s.slot[s.resolve(cow)];
    s.teams.put(seat, 4);
    s.destroy(s.resolve(player), mv);
    s.destroy(s.resolve(cow), mv);
    EXPECT_EQ(s.teams.of(seat), 0u);
    EXPECT_EQ(s.teams.of(slot), 0u);
}

// ---------------------------------------------------------------------------- what a game is handed of the teams

// A game as follow_teams is one: the roll it was handed, and by name what it was told since.
struct Follower {
    TeamsSeen seen;
    std::unordered_map<std::string, u16> since;
    u32 counted = 0;  // how often it was handed another roll
    void follow(Scoreboard& board) {
        if (board.teams_changed() == seen.changed) return;
        const auto was = seen.view;
        board.teams(seen);
        if (was->roll != seen.view->roll) since.clear(), ++counted;
        for (const TeamChange& c : seen.news) since[c.member] = c.team;
    }
    std::string team_of(const std::string& name) const {
        const auto at = since.find(name);
        const u16 team = at != since.end() ? at->second : seen.view->roll->of(name);
        return team == 0 ? "" : seen.view->teams[team].name;
    }
};

// Whatever is done to the teams, and whenever each of three games looks: it has what the store has, of every name and every team.
TEST(TeamsFollowed, EachGameHasWhatTheStoreHas) {
    Scoreboard board;
    Follower games[3];
    std::vector<std::string> names;
    for (u32 i = 0; i < 40; ++i) {
        char uuid[37];
        std::snprintf(uuid, sizeof uuid, "00000000-0000-%04x-0000-%012x", i % 3, i);
        names.push_back(i % 2 ? "player" + std::to_string(i) : uuid);
    }
    u32 state = 26;
    const auto draw = [&](u32 n) { return (state = state * 1664525u + 1013904223u) / 65536u % n; };
    const auto team = [&] { return "t" + std::to_string(draw(5)); };
    for (u32 step = 0; step < 6000; ++step) {
        {
            Scoreboard::Held held(board);
            const u32 what = draw(40);
            if (what == 0) {
                Team t;
                t.name = team();
                held.add_team(std::move(t));
            } else if (what == 1) {
                held.remove_team(team());
            } else if (what < 5) {
                held.change_team(team(), [&](Team& t) { t.color = static_cast<u8>(draw(16)); });
            } else if (what < 28) {
                held.join_team(names[draw(40)], team());
            } else {
                held.leave_team(names[draw(40)]);
            }
        }
        for (Follower& game : games) {
            if (draw(3) != 0) continue;
            game.follow(board);
            const Scoreboard::Held held(board);
            for (const std::string& name : names) ASSERT_EQ(game.team_of(name), held.team_of(name)) << step << " " << name;
            u32 there = 0;
            held.each_team([&](const Team& t) {
                ++there;
                const auto& all = game.seen.view->teams;
                const auto at = std::find_if(all.begin(), all.end(), [&](const Team& its) { return its.name == t.name; });
                ASSERT_TRUE(at != all.end()) << step << " " << t.name;
                ASSERT_EQ(at->color, t.color) << step << " " << t.name;
            });
            ASSERT_EQ(game.seen.view->teams.size(), there + 1) << step;
        }
    }
}

// Somebody who joins costs nobody a roll: it is made anew when as many have as there are members, or a team comes or goes.
TEST(TeamsFollowed, AJoinIsOneNameAndNoRoll) {
    Scoreboard board;
    Follower game;
    {
        Scoreboard::Held held(board);
        Team t;
        t.name = "mobs";
        held.add_team(std::move(t));
        for (u32 i = 0; i < 1000; ++i) held.join_team("m" + std::to_string(i), "mobs");
    }
    game.follow(board);
    EXPECT_EQ(game.counted, 1u);
    for (u32 i = 0; i < 900; ++i) {
        Scoreboard::Held(board).join_team("n" + std::to_string(i), "mobs");
        game.follow(board);
        ASSERT_EQ(game.seen.news.size(), 1u) << i;
    }
    EXPECT_EQ(game.counted, 1u);
    EXPECT_EQ(game.team_of("n899"), "mobs");
    // A team that is another is no other roll.
    Scoreboard::Held(board).change_team("mobs", [](Team& t) { t.color = 3; });
    game.follow(board);
    EXPECT_EQ(game.counted, 1u);
    EXPECT_EQ(game.seen.view->teams[1].color, 3u);
    EXPECT_TRUE(game.seen.news.empty());
    for (u32 i = 0; i < 400; ++i) {
        Scoreboard::Held(board).leave_team("n" + std::to_string(i));
        game.follow(board);
    }
    EXPECT_EQ(game.counted, 2u);
    EXPECT_EQ(game.team_of("n0"), "");
    EXPECT_EQ(game.team_of("n400"), "mobs");
    // And who names nobody by a UUID is asked for none.
    EXPECT_TRUE(game.seen.view->roll->uuids->empty());
}

// ---------------------------------------------------------------------------- the rules

// EntitySelector.pushableBy over all pairs of rules, for two of one team and for two who are not. A row is the one who pushes, in
// it whom it would: always, never, pushOtherTeams, pushOwnTeam ("x": it does).
TEST(TeamRules, WhoPushesWhom) {
    static constexpr std::string_view kSame[4] = {"x.x.", "....", "x.x.", "...."};
    static constexpr std::string_view kOther[4] = {"x..x", "....", "....", "x..x"};
    for (u8 own = 0; own < 4; ++own)
        for (u8 theirs = 0; theirs < 4; ++theirs) {
            EXPECT_EQ(rules_let_push(own, theirs, true), kSame[own][theirs] == 'x')
                << kCollisionNames[own] << kCollisionNames[theirs];
            EXPECT_EQ(rules_let_push(own, theirs, false), kOther[own][theirs] == 'x')
                << kCollisionNames[own] << kCollisionNames[theirs];
        }
}

// ServerPlayer.die: a death that is told by its team's rule is heard by its team, by the others, by everybody or by nobody.
TEST(TeamRules, WhoHearsOfADeath) {
    EXPECT_TRUE(hears_of_death(Team::kAlways, true) && hears_of_death(Team::kAlways, false));
    EXPECT_FALSE(hears_of_death(Team::kNever, true) || hears_of_death(Team::kNever, false));
    EXPECT_TRUE(hears_of_death(Team::kHideForOtherTeams, true) && !hears_of_death(Team::kHideForOtherTeams, false));
    EXPECT_TRUE(!hears_of_death(Team::kHideForOwnTeam, true) && hears_of_death(Team::kHideForOwnTeam, false));
}

// ---------------------------------------------------------------------------- names

Bytes encoded(const Text& t) {
    base::ByteBuf out;
    t.encode(out);
    return {out.data, out.data + out.len};
}

// A component as a client is sent it, of one that is written out here field by field: what differs is the order of the fields
// alone.
Bytes sent(std::initializer_list<Bytes> fields) {
    const Bytes tag = root(10, compound(fields));
    nbt::Doc doc;
    base::ByteBuf out;
    EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
    EXPECT_EQ(text::transcode(doc.root(), out), text::Result::kOk);
    return {out.data, out.data + out.len};
}

Team reds() {
    Team t;
    t.name = "reds";
    t.display_name = root(8, str("The Reds"));
    return t;
}

// PlayerTeam.formatNameForTeam: "Component.empty().append(playerPrefix).append(teamMemberName).append(playerSuffix)", coloured -
// and the prefix and the suffix are there where they are empty.
TEST(TeamNames, AMembersName) {
    EXPECT_EQ(encoded(name_in_team(nullptr, Text::literal("Bob"))), root(8, str("Bob")));
    Team t = reds();
    EXPECT_EQ(encoded(name_in_team(&t, Text::literal("Bob"))),
              sent({s("text", ""), l("extra", 8, {str(""), str("Bob"), str("")})}));
    t.color = 12;  // red: TextColor's twelfth, and TeamColor's
    t.prefix = root(10, compound({s("text", "["), s("color", "blue")}));
    t.suffix = root(8, str("]"));
    EXPECT_EQ(encoded(name_in_team(&t, Text::literal("Bob"))),
              sent({s("text", ""), s("color", "red"),
                    l("extra", 10,
                      {compound({s("text", "["), s("color", "blue")}), compound({s("", "Bob")}), compound({s("", "]")})})}));
    EXPECT_EQ(name_in_team(&t, Text::literal("Bob")).plain(), "[Bob]");
}

// A prefix that is more than a line has - no command writes one: a file may - is left out, and the name stands.
TEST(TeamNames, WhatFitsNoLineIsNotShown) {
    Team t = reds();
    t.prefix = root(8, str(std::string(kMostTeamText + 1, 'x')));
    EXPECT_EQ(name_in_team(&t, Text::literal("Bob")).plain(), "Bob");
    t.display_name = t.prefix;
    EXPECT_EQ(team_shown(t).plain(), "[reds]");
}

// PlayerTeam.getFormattedDisplayName: in brackets, what it is called by where it is pointed at.
TEST(TeamNames, ATeamsOwn) {
    Team t = reds();
    const Bytes inner = compound(
        {s("text", "The Reds"), s("insertion", "reds"), c("hover_event", {s("action", "show_text"), s("value", "reds")})});
    EXPECT_EQ(encoded(team_shown(t)), sent({s("translate", "chat.square_brackets"), l("with", 10, {inner})}));
    t.color = 0;  // black, which is a colour
    EXPECT_EQ(encoded(team_shown(t)),
              sent({s("translate", "chat.square_brackets"), s("color", "black"), l("with", 10, {inner})}));
}

// Entity.getStringUUID, and nothing that only looks like it: UUID.fromString would take "1-2-3-4-5", and a player may be called
// that.
TEST(TeamNames, AUuidAsAHoldersName) {
    Uuid id;
    ASSERT_TRUE(uuid_of_holder("01234567-89ab-cdef-fedc-ba9876543210", id));
    EXPECT_EQ(id, (Uuid{0x0123456789abcdefull, 0xfedcba9876543210ull}));
    for (const std::string_view no : {"", "Bob", "01234567-89AB-cdef-fedc-ba9876543210", "0123456789abcdeffedcba9876543210",
                                      "1-2-3-4-5", "01234567-89ab-cdef-fedc-ba987654321", "01234567-89ab-cdef-fedc-ba98765432100",
                                      "01234567x89ab-cdef-fedc-ba9876543210", "0123456-789ab-cdef-fedc-ba9876543210"})
        EXPECT_FALSE(uuid_of_holder(no, id)) << no;
}

// ---------------------------------------------------------------------------- the arguments of /team

i32 nothing(cmd::Invocation&) { return 1; }

std::string read(const cmd::Registry& r, std::string_view line) {
    cmd::Parsed p;
    r.parse(line, cmd::kOwners, p);
    if (p.run) return "ok";
    return p.error.message.plain() + " @" + std::to_string(p.error.cursor);
}

cmd::Registry with_teams() {
    cmd::Registry r;
    r.add("team list [<team:team>]", cmd::kGamemasters, &nothing);
    r.add("team modify <team:team> color <value:team_color>", cmd::kGamemasters, &nothing);
    r.add("team modify <team:team> color reset", cmd::kGamemasters, &nothing);
    return r;
}

// TeamArgument.parse is readUnquotedString, and whether there is such a team is asked when the line runs; TeamColorArgument.parse
// knows the sixteen - as they are written, and no other -, its error behind the word.
TEST(TeamArguments, AreRead) {
    const cmd::Registry r = with_teams();
    EXPECT_EQ(read(r, "team list reds"), "ok");
    EXPECT_EQ(read(r, "team list no-such.team+1_2"), "ok");
    EXPECT_NE(read(r, "team list a b"), "ok");
    EXPECT_NE(read(r, "team list \"reds\""), "ok");
    static constexpr std::string_view kColors[16] = {
        "black",     "dark_blue", "dark_green", "dark_aqua", "dark_red", "dark_purple",  "gold",   "gray",
        "dark_gray", "blue",      "green",      "aqua",      "red",      "light_purple", "yellow", "white"};
    for (i32 i = 0; i < 16; ++i) {
        cmd::Parsed p;
        r.parse("team modify reds color " + std::string(kColors[i]), cmd::kOwners, p);
        ASSERT_TRUE(p.run != nullptr) << kColors[i];
        EXPECT_EQ(p.steps.back().value.integer, i) << kColors[i];
        EXPECT_EQ(p.steps.back().value.text, kColors[i]);
    }
    EXPECT_EQ(read(r, "team modify reds color reset"), "ok");
    EXPECT_EQ(read(r, "team modify reds color Red"), "Unknown color 'Red' @26");
    EXPECT_EQ(read(r, "team modify reds color none"), "Unknown color 'none' @27");
}

// ...and suggested: the teams there are are the server's to say, a colour by any word of it.
TEST(TeamArguments, AreSuggested) {
    const cmd::Registry r = with_teams();
    const auto ask = [](void*, const cmd::Registry::Asked& asked, std::vector<std::string>& out) {
        EXPECT_EQ(asked.type, cmd::Type::kTeam);
        out = {"Reds", "blues"};
    };
    const auto offered = [&](std::string_view line) {
        cmd::Registry::Suggestions found;
        r.suggest(line, cmd::kOwners, ask, nullptr, found);
        return found.texts;
    };
    EXPECT_EQ(offered("team list r"), (std::vector<std::string>{"Reds"}));
    EXPECT_EQ(offered("team list ").size(), 2u);
    EXPECT_EQ(offered("team modify reds color pur"), (std::vector<std::string>{"dark_purple", "light_purple"}));
    EXPECT_EQ(offered("team modify reds color re"), (std::vector<std::string>{"dark_red", "red", "reset"}));
}

// What the client is told of them: two types of argument with nothing more to say, and both suggest by themselves.
TEST(TeamArguments, InTheTree) {
    namespace argument = proto::gen::command::argument;
    cmd::Registry r;
    r.add("t <team:team> <value:team_color>", cmd::kAll, &nothing);
    base::ByteBuf out;
    r.encode_tree(cmd::kOwners, out);
    proto::Reader rd(out.data, out.len);
    rd.varint();                 // the packet's id
    ASSERT_EQ(rd.varint(), 4u);  // the root, t, team, value
    for (u32 i = 0; i < 4; ++i) {
        const u32 flags = rd.u8v();
        for (u32 n = rd.varint(); n > 0; --n) rd.varint();
        if (i == 0) continue;
        const std::string name(rd.str(99));
        if (i == 1) {
            EXPECT_EQ(name, "t");
        }
        if (i == 2) {
            EXPECT_EQ(name, "team");
            EXPECT_EQ(flags, 2u);  // an argument
            EXPECT_EQ(rd.varint(), argument::kTeam);
        }
        if (i == 3) {
            EXPECT_EQ(name, "value");
            EXPECT_EQ(flags, 2u | 4u);  // ...that runs
            EXPECT_EQ(rd.varint(), argument::kTeamColor);
        }
    }
    EXPECT_EQ(rd.varint(), 0u);  // the root's place
    EXPECT_TRUE(rd.ok);
}

}  // namespace
