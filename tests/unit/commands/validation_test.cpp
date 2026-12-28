// SPDX-License-Identifier: GPL-3.0-or-later
// What a line names of loot is held against the context it is named for as it is read (ValidationWrapper, 26.4;
// server/items/loot_validation.hpp), and what the arguments of 26.4 look up as they are read. Each expectation is worked out from
// `validate`, `getRequiredParams` and `constantValue` of the classes in the jar.
#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

#include "../loot_world.hpp"
#include "proto/gen/current.hpp"
#include "server/commands/command.hpp"
#include "server/items/loot_validation.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP

namespace {

using namespace server;

i32 nothing(cmd::Invocation&) { return 1; }

const cmd::Registry& lines() {
    static const cmd::Registry all = [] {
        cmd::Registry r;
        r.add("chest <table:loot_table> [<then:word=here|there>]", cmd::kAll, &nothing);
        r.add("fish <table:loot_table(fishing)>", cmd::kAll, &nothing);
        r.add("if <predicate:loot_predicate>", cmd::kAll, &nothing);
        r.add("modify <modifier:loot_modifier>", cmd::kAll, &nothing);
        r.add("compute default <provider:float_provider>", cmd::kAll, &nothing);
        r.add("compute block <provider:float_provider(command_compute_position)>", cmd::kAll, &nothing);
        r.add("compute entity <provider:float_provider(command_compute_entity)>", cmd::kAll, &nothing);
        r.add("slots <slots:slot_source>", cmd::kAll, &nothing);
        r.add("time <time:time>", cmd::kAll, &nothing);
        r.add("later <time:time(-2147483648)>", cmd::kAll, &nothing);
        r.add("effect <effect:effect_or_tag>", cmd::kAll, &nothing);
        r.add("recipe <recipe:recipe>", cmd::kAll, &nothing);
        r.add("tests <tests:tests>", cmd::kAll, &nothing);
        return r;
    }();
    return all;
}

std::string read(std::string_view line) {
    cmd::Parsed p;
    lines().parse(line, cmd::kOwners, p);
    if (p.run) return "ok";
    if (p.error.kind == cmd::Error::kNotValid) {
        EXPECT_EQ(p.error.message.plain(), "Argument validation failed, see log file for details");
        EXPECT_EQ(p.error.cursor, -1);  // ("ERROR_VALIDATION_FAILED.create()")
        EXPECT_FALSE(p.error.detail.empty());
        return "not valid";
    }
    return p.error.message.plain() + " @" + std::to_string(p.error.cursor);
}

}  // namespace

TEST(LootValidation, EverySetOfKeysIsKnown) {
    for (const std::string_view name : proto::gen::command::kContextKeySets) EXPECT_NE(loot_key::allowed(name), ~0u) << name;
    EXPECT_EQ(loot_key::allowed("nothing_like_it"), ~0u);
    EXPECT_EQ(loot_key::allowed("chest"), loot_key::kOrigin | loot_key::kThis);
    EXPECT_EQ(loot_key::allowed("fishing"), loot_key::kOrigin | loot_key::kThis | loot_key::kTool);
}

TEST(LootValidation, ATableIsHeldAgainstWhatDrawsIt) {
    EXPECT_EQ(read("chest minecraft:chests/simple_dungeon"), "ok");
    // Its silk touch asks for a tool: a condition that never holds there, and nothing is wrong with it.
    EXPECT_EQ(read("chest minecraft:blocks/stone"), "ok");
    // ...but how much coal there is does (apply_bonus), and how much a zombie leaves asks who killed it.
    EXPECT_EQ(read("chest minecraft:blocks/coal_ore"), "not valid");
    EXPECT_EQ(read("fish minecraft:blocks/coal_ore"), "ok");
    EXPECT_EQ(read("chest minecraft:entities/zombie"), "not valid");
    EXPECT_EQ(read("fish minecraft:entities/zombie"), "not valid");
    EXPECT_EQ(read("fish minecraft:gameplay/fishing"), "ok");
}

TEST(LootValidation, AFunctionThatCannotRunIsPassedOver) {
    const std::string takes = "{type:copy_name,source:attacker";
    const std::string never = "{type:killed_by_player}", perhaps = "{type:random_chance,chance:0.5}";
    const auto with = [&](const std::string& condition) { return read("modify " + takes + ",condition:" + condition + "}"); };
    EXPECT_EQ(read("modify " + takes + "}"), "not valid");
    EXPECT_EQ(read("modify {type:copy_name,source:this}"), "ok");
    EXPECT_EQ(with(never), "ok");
    EXPECT_EQ(with(perhaps), "not valid");
    EXPECT_EQ(with("{type:inverted,term:" + never + "}"), "not valid");
    EXPECT_EQ(with("{type:any_of,terms:[" + never + "," + perhaps + "]}"), "not valid");
    EXPECT_EQ(with("{type:all_of,terms:[" + perhaps + "," + never + "]}"), "ok");
    EXPECT_EQ(with("{type:any_of,terms:[]}"), "ok");
    EXPECT_EQ(with("{type:all_of,terms:[]}"), "not valid");
    // Without a radius everything survives it (ExplosionCondition: true).
    EXPECT_EQ(with("{type:inverted,term:{type:survives_explosion}}"), "ok");
}

TEST(LootValidation, AnEntryLooksAtItsModifierWhateverItsCondition) {
    const std::string part = "condition:{type:killed_by_player},modifier:{type:copy_name,source:attacker}";
    const auto entry = [&](const std::string& e) { return read("chest {pools:[{rolls:1,entries:[" + e + "]}]}"); };
    // UniformContainerBase.validate, behind LootPoolEntryContainer's.
    EXPECT_EQ(entry("{type:item,name:stone," + part + "}"), "not valid");
    EXPECT_EQ(entry("{type:group,children:[{type:item,name:stone}]," + part + "}"), "ok");
    // A pool that is never drawn from is not looked into.
    EXPECT_EQ(read("chest {pools:[{rolls:1,entries:[{type:item,name:stone,modifier:{type:copy_name,source:attacker}}],"
                   "condition:{type:killed_by_player}}]}"),
              "ok");
}

TEST(LootValidation, NumbersConditionsAndSlots) {
    // A condition is never wrong by itself, whatever it asks for.
    EXPECT_EQ(read("if {type:killed_by_player}"), "ok");
    EXPECT_EQ(read("if {type:match_tool,predicate:{items:stone}}"), "ok");
    const std::string level = "{type:enchantment_level,amount:1}";
    EXPECT_EQ(read("compute default " + level), "not valid");
    EXPECT_EQ(read("compute default {type:conditional,condition:{type:killed_by_player},on_true:" + level + ",on_false:1}"),
              "ok");
    EXPECT_EQ(read("compute default {type:conditional,condition:{type:killed_by_player},on_true:1,on_false:" + level + "}"),
              "not valid");
    const std::string score = "{type:score,target:{type:context,target:target_entity},score:a}";
    EXPECT_EQ(read("compute entity " + score), "ok");
    EXPECT_EQ(read("compute default " + score), "not valid");
    EXPECT_EQ(read("slots container.*"), "ok");
    EXPECT_EQ(read("slots {type:slot_range,source:this,slots:\"container.0\"}"), "ok");
    EXPECT_EQ(read("slots {type:slot_range,source:attacker,slots:\"container.0\"}"), "not valid");
}

// What a client asks to complete is not held against anything (SuggestionContext: ValidationWrapper.Provider.LAZY).
TEST(LootValidation, IsNotAskedWhereOneTypes) {
    cmd::Registry::Suggestions s;
    lines().suggest("chest minecraft:blocks/coal_ore ", cmd::kAll, nullptr, nullptr, s);
    EXPECT_EQ(s.texts, (std::vector<std::string>{"here", "there"}));
}

// TimeArgument.parse: "readDouble()", "Math.round(value * factor)" as a long, the least and the most it may be.
TEST(ArgumentsOf264, ATimeIsADouble) {
    const auto ticks = [](std::string_view line) {
        cmd::Parsed p;
        lines().parse(line, cmd::kAll, p);
        EXPECT_TRUE(p.run) << line;
        return p.run ? p.steps.back().value.integer : -1;
    };
    EXPECT_EQ(ticks("time 16777217"), 16777217);  // (a float has no such number)
    EXPECT_EQ(ticks("time 0.5"), 1);
    EXPECT_EQ(ticks("time 1.5d"), 36000);
    EXPECT_EQ(ticks("time 2147483647t"), INT32_MAX);
    EXPECT_EQ(ticks("later -2147483648"), INT32_MIN);
    EXPECT_EQ(ticks("later -0.5"), 0);
    EXPECT_EQ(read("time 2147483648"), "The tick count must not be greater than 2147483647: found 2147483648 @15");
    EXPECT_EQ(read("time 100000d"), "The tick count must not be greater than 2147483647: found 2400000000 @12");
    EXPECT_EQ(read("time -1"), "The tick count must not be less than 0: found -1 @7");
    EXPECT_EQ(read("later -100000d"), "The tick count must not be less than -2147483648: found -2400000000 @14");
    EXPECT_EQ(read("time "), "Expected double @5");
    EXPECT_EQ(read("time 1x"), "Invalid unit @7");
}

TEST(ArgumentsOf264, WhatIsNamedHasToBeThere) {
    EXPECT_EQ(read("effect speed"), "ok");
    EXPECT_EQ(read("effect minecraft:sped"), "Can't find element 'minecraft:sped' of type 'minecraft:mob_effect' @21");
    EXPECT_EQ(read("effect #x:any"), "Can't find tag 'x:any' of type 'minecraft:mob_effect' @13");
    EXPECT_EQ(read("recipe stick"), "ok");
    EXPECT_EQ(read("recipe sticks"), "Can't find element 'minecraft:sticks' of type 'minecraft:recipe' @13");
    // (Of tests it is the command that says there is none.)
    EXPECT_EQ(read("tests no_such_*"), "ok");
}
