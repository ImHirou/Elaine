// SPDX-License-Identifier: GPL-3.0-or-later
// Teams, but for the store they lie in: whose team who is in a slot of the entity table is of (entity/teams.hpp), what the two
// teams' rules say of a push and of a death that is told, how a team shows a name (server/records/teams.hpp), and the two types
// of argument /team has. What is expected is the 26.3 jar's: EntitySelector.pushableBy, ServerPlayer.die, PlayerTeam; the tags
// are written out by hand (nbt_bytes.hpp).
#include <gtest/gtest.h>

#include <string>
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

using Named = std::vector<std::pair<Uuid, u16>>;

// ---------------------------------------------------------------------------- whose team who is in a slot is of

TEST(TeamsBySlot, NobodyIsOfOneUntilSomebodyIs) {
    entity::Teams teams;
    std::vector<u16> had;
    EXPECT_TRUE(teams.none());
    EXPECT_EQ(teams.of(0), 0u);
    EXPECT_EQ(teams.of(100000), 0u);  // (a slot nobody was ever of a team in)
    teams.enter(3, Uuid{0, 9});
    teams.leave(3, Uuid{0, 9});
    EXPECT_TRUE(teams.gone.empty());

    teams.begin(false, {}, had);
    EXPECT_FALSE(teams.none());
    teams.put(7, 2);
    EXPECT_EQ(teams.of(7), 2u);
    EXPECT_EQ(teams.of(6), 0u);
    EXPECT_EQ(teams.of(8), 0u);
    teams.put(7, 0);
    EXPECT_EQ(teams.of(7), 0u);
}

// The teams are others: everybody is of none until they are put anew, and what they were is handed back.
TEST(TeamsBySlot, OtherTeamsBeginAnew) {
    entity::Teams teams;
    std::vector<u16> had;
    teams.begin(false, Named{{Uuid{1, 1}, u16{1}}}, had);
    teams.enter(4, Uuid{1, 1});
    teams.put(2, 3);
    EXPECT_EQ(teams.of(4), 1u);
    teams.begin(false, Named{{Uuid{1, 2}, u16{5}}}, had);
    ASSERT_GE(had.size(), 5u);
    EXPECT_EQ(had[2], 3u);
    EXPECT_EQ(had[4], 1u);
    EXPECT_EQ(teams.of(2), 0u);
    EXPECT_EQ(teams.of(4), 0u);
    teams.enter(4, Uuid{1, 1});  // (who is named no more)
    EXPECT_EQ(teams.of(4), 0u);
    teams.enter(4, Uuid{1, 2});
    EXPECT_EQ(teams.of(4), 5u);
    teams.begin(true, {}, had);
    EXPECT_TRUE(teams.none());
    EXPECT_EQ(teams.of(4), 0u);
}

// Many who are named, by UUIDs whose halves are as alike as the ones a tag writes ([I;0,0,0,n]): each finds its own.
TEST(TeamsBySlot, EachIsFoundAmongMany) {
    entity::Teams teams;
    std::vector<u16> had;
    Named named;
    for (u32 i = 0; i < 3000; ++i) named.emplace_back(Uuid{i % 3, i}, static_cast<u16>(1 + i % 700));
    teams.begin(false, Named(named), had);
    for (u32 i = 0; i < 3000; ++i) {
        teams.enter(i, named[i].first);
        ASSERT_EQ(teams.of(i), named[i].second) << i;
    }
    teams.enter(5, Uuid{7, 7});
    EXPECT_EQ(teams.of(5), 0u);
}

// The entity table enters who comes, by the UUID it has - the one it is given later, too (a tag's) - and says who is no more: but
// no player, who is of its team by its name.
TEST(TeamsBySlot, TheTableEntersAndStrikesOff) {
    entity::Store s{2};
    entity::Store::Moves mv;
    std::vector<u16> had;
    s.teams.begin(false, Named{{Uuid{0, 1}, u16{4}}, {Uuid{0, 2}, u16{6}}, {Uuid{0, 3}, u16{8}}}, had);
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
    s.teams.put(s.slot[s.resolve(player)], 4);
    const u32 seat = s.slot[s.resolve(player)];
    s.destroy(s.resolve(player), mv);
    EXPECT_EQ(s.teams.of(seat), 0u);
    EXPECT_TRUE(s.teams.gone.empty());

    const u32 slot = s.slot[s.resolve(cow)];
    s.destroy(s.resolve(cow), mv);
    EXPECT_EQ(s.teams.of(slot), 0u);
    ASSERT_EQ(s.teams.gone.size(), 1u);
    EXPECT_EQ(s.teams.gone[0], (Uuid{0, 2}));
    // (One that is taken off its team first - it leaves with its chunk - is nobody who is no more.)
    s.teams.put(s.slot[s.resolve(pig)], 0);
    s.destroy(s.resolve(pig), mv);
    EXPECT_EQ(s.teams.gone.size(), 1u);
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
