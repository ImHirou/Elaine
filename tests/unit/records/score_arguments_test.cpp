// SPDX-License-Identifier: GPL-3.0-or-later
// The arguments of /scoreboard, /trigger and /team that no other command has: how each is read, what is said where it is none and
// where the cursor stands then, what a client is sent of them, what is suggested.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "proto/gen/current.hpp"
#include "proto/packets.hpp"
#include "proto/wire.hpp"
#include "server/commands/command.hpp"
#include "server/records/scoreboard.hpp"

using namespace server;

#include PROTO_GEN_COMMAND_DATA_HPP

namespace {

i32 nothing(cmd::Invocation&) { return 1; }

cmd::Registry commands() {
    cmd::Registry r;
    r.add("board players set <targets:score_holders> <objective:objective> <score:int>", cmd::kAll, &nothing);
    r.add("board players get <target:score_holder> <objective:objective>", cmd::kAll, &nothing);
    r.add("board add <objective:word> <criteria:criteria>", cmd::kAll, &nothing);
    r.add("board show <slot:display_slot>", cmd::kAll, &nothing);
    r.add("board does <operation:operation>", cmd::kAll, &nothing);
    r.add("board style <style:style>", cmd::kAll, &nothing);
    r.add("trigger <objective:trigger_objective>", cmd::kAll, &nothing);
    return r;
}

// "ok", or what is said and where.
std::string read(std::string_view line, cmd::Value* out = nullptr, u8 level = cmd::kGamemasters) {
    static const cmd::Registry r = commands();
    cmd::Parsed p;
    r.parse(line, level, p);
    if (!p.run) return p.error.message.plain() + " @" + std::to_string(p.error.cursor);
    if (out)
        for (const cmd::Parsed::Step& s : p.steps)
            if (s.has_value) {
                *out = s.value;
                if (s.value.type != cmd::Type::kWord) break;
            }
    return "ok";
}

}  // namespace

TEST(ScoreArguments, AScoreHolderIsAnything) {
    cmd::Value v;
    EXPECT_EQ(read("board players set * kills 1", &v), "ok");
    EXPECT_EQ(v.text, "*");
    EXPECT_FALSE(v.selector.uses_selector || v.selector.by_name || v.selector.by_uuid);
    EXPECT_EQ(read("board players set #fake:1/x kills 1", &v), "ok");
    EXPECT_EQ(v.text, "#fake:1/x");
    EXPECT_FALSE(v.selector.by_name);
    EXPECT_EQ(read("board players set A.name_that-is+longer-than-sixteen kills 1", &v), "ok");
    EXPECT_TRUE(v.selector.by_name && v.selector.name == "A.name_that-is+longer-than-sixteen");
    EXPECT_EQ(read("board players set 11111111-2222-3333-4444-555555555555 kills 1", &v), "ok");
    EXPECT_TRUE(v.selector.by_uuid);
    EXPECT_EQ(v.text, "11111111-2222-3333-4444-555555555555");
    EXPECT_EQ(read("board players set @e[type=pig,limit=3] kills 1", &v), "ok");
    EXPECT_TRUE(v.selector.uses_selector && v.selector.includes_entities);
    // One alone: the error stands behind the selector.
    EXPECT_EQ(read("board players get @s kills", &v), "ok");
    EXPECT_EQ(read("board players get @e kills"),
              "Only one entity is allowed, but the provided selector allows more than one @20");
    EXPECT_EQ(read("board players set @e kills 1", nullptr, cmd::kAll), "Selector not allowed @18");
}

TEST(ScoreArguments, ErrorsAndWhereTheyStand) {
    cmd::Value v;
    EXPECT_EQ(read("board add a minecraft.custom:minecraft.jump", &v), "ok");
    EXPECT_EQ(static_cast<criterion::Id>(v.integer), stat::custom(stat::gen::kJump));
    EXPECT_EQ(read("board add a nonsense"), "Unknown criterion 'nonsense' @12");
    EXPECT_EQ(read("board add a minecraft.mined:Stone"),
              "Could not parse command: Non [a-z0-9/._-] character in path of location: minecraft:Stone @33");
    EXPECT_EQ(read("board show sidebar.team.light_purple", &v), "ok");
    EXPECT_EQ(static_cast<u32>(v.integer), display_slot::kTeam + 13);
    EXPECT_EQ(read("board show belowName"), "Unknown display slot 'belowName' @20");
    for (u32 op = 0; op < std::size(cmd::kOperations); ++op) {
        EXPECT_EQ(read("board does " + std::string(cmd::kOperations[op]), &v), "ok");
        EXPECT_EQ(static_cast<u32>(v.integer), op);
    }
    EXPECT_EQ(read("board does =="), "Invalid operation @-1");
    EXPECT_EQ(read("board style {color:\"red\",bold:true}", &v), "ok");
    EXPECT_EQ(v.tag.empty() ? 0 : v.tag[0], 10);
    EXPECT_EQ(read("board style {color:\"mauve\"}").rfind("Invalid style: ", 0), 0u);
    EXPECT_EQ(read("board style 5").rfind("Invalid style: ", 0), 0u);
}

// ScoreHolderArgument.Info: a byte, whose first bit says any number of them; both ask the server for suggestions, as the
// objective of `/trigger` does and no other.
TEST(ScoreArguments, WhatAClientIsSentOfThem) {
    namespace argument = proto::gen::command::argument;
    cmd::Registry r;
    r.add("a <many:score_holders>", cmd::kAll, &nothing);
    r.add("b <one:score_holder>", cmd::kAll, &nothing);
    r.add("c <objective:objective>", cmd::kAll, &nothing);
    r.add("d <objective:trigger_objective>", cmd::kAll, &nothing);
    base::ByteBuf out;
    r.encode_tree(cmd::kAll, out);
    proto::Reader rd(out.data, out.len);
    rd.varint();
    ASSERT_EQ(rd.varint(), 9u);
    rd.u8v();
    for (u32 n = rd.varint(); n > 0; --n) rd.varint();
    for (const char* name : {"a", "b", "c", "d"}) {
        EXPECT_EQ(rd.u8v(), 1);
        ASSERT_EQ(rd.varint(), 1u);
        rd.varint();
        EXPECT_EQ(rd.str(9), name);
    }
    constexpr u8 kArgument = 2, kRuns = 4, kSuggests = 16;
    const auto node = [&](std::string_view name, u8 suggests, u32 type) {
        EXPECT_EQ(rd.u8v(), kArgument | kRuns | suggests);
        EXPECT_EQ(rd.varint(), 0u);
        EXPECT_EQ(rd.str(99), name);
        EXPECT_EQ(rd.varint(), type);
    };
    node("many", kSuggests, argument::kScoreHolder);
    EXPECT_EQ(rd.u8v(), 1);
    EXPECT_EQ(rd.varint(), proto::gen::command::suggestion::kAskServer);
    node("one", kSuggests, argument::kScoreHolder);
    EXPECT_EQ(rd.u8v(), 0);
    EXPECT_EQ(rd.varint(), proto::gen::command::suggestion::kAskServer);
    node("objective", 0, argument::kObjective);
    node("objective", kSuggests, argument::kObjective);
    EXPECT_EQ(rd.varint(), proto::gen::command::suggestion::kAskServer);
    EXPECT_EQ(rd.varint(), 0u);
    EXPECT_TRUE(rd.ok && rd.remaining() == 0);
}

TEST(ScoreArguments, WhatIsSuggested) {
    const cmd::Registry r = commands();
    const auto ask = [](void*, const cmd::Registry::Asked& a, std::vector<std::string>& out) {
        if (a.type == cmd::Type::kObjective) out = {"kills", "Deaths", "team_kills"};
        if (a.type == cmd::Type::kTriggerObjective) out = {"home"};
        if (a.type == cmd::Type::kScoreHolder || a.type == cmd::Type::kScoreHolders) out = {"Steve", "alex"};
    };
    const auto suggest = [&](std::string_view line, u8 level = cmd::kGamemasters) {
        cmd::Registry::Suggestions s;
        r.suggest(line, level, ask, nullptr, s);
        EXPECT_TRUE(s.tips.empty() || s.tips.size() == s.texts.size());
        std::string out = std::to_string(s.start) + "+" + std::to_string(s.length) + ":";
        for (const std::string& t : s.texts) out += " " + t;
        return out;
    };
    // Who is online, and the selectors - which only who may use them is offered.
    EXPECT_EQ(suggest("board players set "), "18+0: @a @e @n @p @r @s alex Steve");
    EXPECT_EQ(suggest("board players set ", cmd::kAll), "18+0: alex Steve");
    EXPECT_EQ(suggest("board players set s"), "18+1: Steve");
    EXPECT_EQ(suggest("board players set @"), "18+1: @a @e @n @p @r @s");
    EXPECT_EQ(suggest("board players set @e"), "20+0: [");
    EXPECT_EQ(suggest("board players set @e[so"), "21+2: sort=");
    EXPECT_EQ(suggest("board players set @e[sort="), "26+0: arbitrary furthest nearest random");
    EXPECT_EQ(suggest("board players set @e[sort=f"), "26+1: furthest");
    EXPECT_EQ(suggest("board players set @e[sort=random"), "32+0: , ]");
    EXPECT_EQ(suggest("board players set @a[gamemode=!c"), "30+2: !creative");
    EXPECT_EQ(suggest("board players set @s[l"), "21+1: level=");                 // (one that names its own entity has no limit)
    EXPECT_EQ(suggest("board players set @e[type=!minecraft:pig"), "40+0: , ]");  // (that is one)
    const std::string pigs = suggest("board players set @e[type=!minecraft:pigl");
    EXPECT_NE(pigs.find(" !minecraft:piglin"), std::string::npos) << pigs;
    // Names, by what begins with it: the name, or a part of it behind a '_'.
    EXPECT_EQ(suggest("board players set Steve k"), "24+1: kills team_kills");
    EXPECT_EQ(suggest("board players set Steve d"), "24+1: Deaths");
    EXPECT_EQ(suggest("trigger "), "8+0: home");
    EXPECT_EQ(suggest("board add a teamkill.dark_a"), "12+15: teamkill.dark_aqua");
    EXPECT_EQ(suggest("board show sidebar.team.y"), "11+14: sidebar.team.yellow");
    EXPECT_EQ(suggest("board does >"), "11+1: ><");
}

// ClientboundCommandSuggestionsPacket.Entry: the text, and whether something is said of it - a component.
TEST(ScoreArguments, ASuggestionMaySayWhatItIs) {
    const std::vector<std::string> texts = {"a", "bc"};
    const std::vector<std::vector<u8>> tips = {{}, {8, 0, 1, 'x'}};
    const proto::cb::CommandSuggestions packet{7, 3, 1, texts, tips};
    std::vector<u8> out(packet.bound() + 64);
    out.resize(static_cast<usize>(packet.encode(out.data()) - out.data()));
    EXPECT_LE(out.size(), packet.bound());
    EXPECT_EQ(out, (std::vector<u8>{7, 3, 1, 2, 1, 'a', 0, 2, 'b', 'c', 1, 8, 0, 1, 'x'}));
}
