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
#include "server/packs/allowance.hpp"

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
    const std::string score = "{type:from_int,input:{type:score,target:{type:context,target:target_entity},score:a}}";
    EXPECT_EQ(read("compute entity " + score), "ok");
    EXPECT_EQ(read("compute default " + score), "not valid");
    EXPECT_EQ(read("slots container.*"), "ok");
    EXPECT_EQ(read("slots {type:slot_range,source:this,slots:\"container.0\"}"), "ok");
    EXPECT_EQ(read("slots {type:slot_range,source:attacker,slots:\"container.0\"}"), "not valid");
}

// ProblemReporter.Collector.getReport: where it is, by the names of the fields that lead there, and what is not there. Each of
// these paths is that of the class's `validate`.
TEST(LootValidation, SaysWhereItIs) {
    const auto why = [](std::string_view line) {
        cmd::Parsed p;
        lines().parse(line, cmd::kOwners, p);
        return p.error.detail;
    };
    const auto lacks = [](const std::string& at, const std::string& key) {
        return " at " + at + ": Parameters [<parameter minecraft:" + key + ">] are not provided in this context";
    };
    // What the line is a name of (RootElementPathElement), an entry's child, its modifier, which is a list.
    EXPECT_EQ(
        why("chest minecraft:blocks/coal_ore"),
        lacks("{minecraft:blocks/coal_ore@minecraft:loot_table}.pools[0].entries[0].children[1].modifier.functions[0]", "tool"));
    EXPECT_EQ(
        why("chest {pools:[{rolls:1,entries:[{type:empty},{type:loot_table,value:'blocks/coal_ore'}]}]}"),
        lacks(".pools[0].entries[1].value[0]->{minecraft:blocks/coal_ore@minecraft:loot_table}.pools[0].entries[0].children[1]"
              ".modifier.functions[0]",
              "tool"));
    const std::string level = "{type:enchantment_level,amount:1}";
    EXPECT_EQ(why("chest {pools:[{rolls:1,bonus_rolls:" + level + ",entries:[{type:empty}]}]}"),
              lacks(".pools[0].bonus_rolls", "enchantment_level"));
    EXPECT_EQ(why("modify {type:copy_name,source:attacker}"), lacks("", "attacking_entity"));
    EXPECT_EQ(why("modify {type:copy_custom_data,source:attacker,ops:[{source:a,target:b,op:replace}]}"),
              lacks(".source", "attacking_entity"));
    EXPECT_EQ(why("modify {type:filtered,item_filter:{},on_fail:{type:copy_name,source:attacker}}"),
              lacks(".on_fail", "attacking_entity"));
    EXPECT_EQ(why("modify {type:set_item,item:stone,condition:{type:float_value_check,value:1,test:{max:" + level + "}}}"),
              lacks(".condition.range.max", "enchantment_level"));
    EXPECT_EQ(why("compute default {type:max,inputs:[1," + level + "]}"), lacks(".inputs[1]", "enchantment_level"));
    EXPECT_EQ(why("compute default {type:sub,left:1,right:{type:abs,input:" + level + "}}"),
              lacks(".right.input", "enchantment_level"));
    EXPECT_EQ(why("compute default {type:from_int,input:{type:score,target:{type:context,target:attacker},score:a}}"),
              lacks(".input.target", "attacking_entity"));
    EXPECT_EQ(
        why("slots [{type:empty},{type:filtered,item_filter:{},slot_source:{type:slot_range,source:attacker,slots:'weapon'}}]"),
        lacks(".terms[1].slot_source", "attacking_entity"));
}

namespace {

// Lines about loot that packs have a name for, of as many stages as one likes, and what it takes to read them: the steps that
// whoever reads packs pays for (packs::Allowance).
struct OfPacks {
    std::shared_ptr<packs::Loot> loot = loot_of_packs();
    std::shared_ptr<const packs::Library> library;
    packs::Allowance may;
    cmd::Registry registry;

    OfPacks() {
        registry.add("done", cmd::kAll, &nothing);
        registry.add("fish <table:loot_table(fishing)>", cmd::kAll, &nothing);
        registry.add("chest <table:loot_table>", cmd::kAll, &nothing);
        registry.redirect("if <predicate:loot_predicate>", cmd::kAll, "");
        registry.names_of(&library, &may);
    }
    void condition(const std::string& id, const std::string& snbt) {
        auto made = std::make_shared<LootCondition>();
        read(snbt, *made, [](auto t, auto& o, auto& w) { return read_loot_condition(t, o, w); });
        put(loot->predicates, id, std::move(made));
    }
    void table(const std::string& id, const std::string& snbt) {
        auto made = std::make_shared<LootTable>();
        read(snbt, *made, [](auto t, auto& o, auto& w) { return read_loot_table(t, o, w); });
        put(loot->tables, id, std::move(made));
    }
    // Another version of the packs, of what was said so far.
    void reload() {
        static u32 versions = 0;
        auto made = std::make_shared<packs::Library>();
        made->version = ++versions, made->loot = std::make_shared<packs::Loot>(*loot);
        library = std::move(made);
    }
    std::string said(const std::string& line) {  // "": it may be run
        cmd::Parsed p;
        registry.parse(line, cmd::kAll, p);
        return p.run ? "" : p.error.kind == cmd::Error::kNotValid ? p.error.detail : p.error.message.plain();
    }
    u64 steps(const std::string& line) {
        const u64 before = may.taken(packs::Allowance::kSteps);
        EXPECT_EQ(said(line), "") << line.substr(0, 60);
        return may.taken(packs::Allowance::kSteps) - before;
    }
    static std::string ifs(const std::string& id, u32 times) {
        std::string line;
        for (u32 i = 0; i < times; ++i) line += "if " + id + " ";
        return line + "done";
    }

  private:
    template <class T, class Read>
    static void read(const std::string& snbt, T& out, Read&& how) {
        std::string why;
        nbt::Doc doc;
        const std::vector<u8> tag = tag_of(snbt);
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << snbt;
        ASSERT_TRUE(how(doc.root(), out, why)) << snbt << ": " << why;
    }
};

// `n` conditions in one.
std::string many(usize n, const std::string& each = "{type:random_chance,chance:0.5}") {
    std::string all = "{type:any_of,terms:[";
    for (usize i = 0; i < n; ++i) all += (i ? "," : "") + each;
    return all + "]}";
}

}  // namespace

// A command block's line may name one great condition in each of a thousand stages, and is read with every tick, as it is too
// large to be kept: it is gone through once for all that these packs last.
TEST(LootValidation, WhatHasANameIsGoneThroughOnce) {
    OfPacks p;
    p.condition("p:big", many(5000));
    p.reload();
    const u64 first = p.steps(p.ifs("p:big", 1000));
    EXPECT_GE(first, 5000u);
    EXPECT_LE(first, 2 * (5000u + 2 * 1000u) + 100);
    EXPECT_LE(p.steps(p.ifs("p:big", 1000)), 2 * 2 * 1000u);  // (the thousand nodes that are its names)
    EXPECT_LE(p.steps(p.ifs("p:big", 1)), 4u);
    // Other packs are asked anew.
    p.reload();
    EXPECT_GE(p.steps(p.ifs("p:big", 1)), 5000u);
}

// One purse for all of a line - each of these is worth a sixth of what one line may go through -, and the same line comes to the
// same whether what it names is known by then or not.
TEST(LootValidation, OneLineHasOnePurse) {
    OfPacks p;
    p.condition("p:c", many(360));
    p.condition("p:b", many(360, "'p:c'"));
    std::string few, all;
    for (char c = '0'; c < '8'; ++c) {
        const std::string id = std::string("p:a") + c;
        p.condition(id, "{type:all_of,terms:['p:b',{type:weather_check,raining:true}]}");
        (c < '4' ? few : all) += "if " + id + " ";
    }
    all = few + all + "done", few += "done";
    p.reload();
    EXPECT_EQ(p.said(all), "It is more than one line may ask for");
    EXPECT_EQ(p.said(few), "");
    EXPECT_EQ(p.said(all), "It is more than one line may ask for");
    // (By then it is a matter of looking them up.)
    EXPECT_LE(p.may.taken(packs::Allowance::kSteps), 2 * 2000u);
}

// What one name is depends on the keys there are, and on what these packs say of it.
TEST(LootValidation, WhatIsKnownIsOfOneContextAndOfThesePacks) {
    OfPacks p;
    const std::string tool = "{type:apply_bonus,enchantment:fortune,formula:ore_drops}";
    p.table("p:t", "{pools:[{rolls:1,entries:[{type:item,name:stone,modifier:" + tool + "}]}]}");
    p.table("p:of_it", "{pools:[{rolls:1,entries:[{type:loot_table,value:'p:t'}]}]}");
    p.reload();
    const std::string lacks =
        ".pools[0].entries[0].modifier: Parameters [<parameter minecraft:tool>] are not provided in this context";
    for (u32 i = 0; i < 2; ++i) {
        EXPECT_EQ(p.said("fish p:t"), "") << i;
        EXPECT_EQ(p.said("chest p:t"), " at {p:t@minecraft:loot_table}" + lacks) << i;
        EXPECT_EQ(p.said("fish p:of_it"), "") << i;
        EXPECT_EQ(p.said("chest p:of_it"),
                  " at {p:of_it@minecraft:loot_table}.pools[0].entries[0].value[0]->{p:t@minecraft:loot_table}" + lacks)
            << i;
    }
    p.table("p:t", "{pools:[{rolls:1,entries:[{type:item,name:stone}]}]}");
    p.reload();
    EXPECT_EQ(p.said("chest p:t"), "");
    EXPECT_EQ(p.said("chest p:of_it"), "");
}

// Each game has a registry of its own, copied from one that all begin with, and reads with it on its own thread: what one has
// found out is not the other's.
TEST(LootValidation, ACopyOfARegistryKnowsNothingYet) {
    OfPacks p;
    p.condition("p:big", many(5000));
    p.reload();
    EXPECT_GE(p.steps(p.ifs("p:big", 1)), 5000u);
    cmd::Registry other = p.registry;
    packs::Allowance its;
    other.names_of(&p.library, &its);
    cmd::Parsed parsed;
    other.parse(p.ifs("p:big", 1), cmd::kAll, parsed);
    EXPECT_TRUE(parsed.run);
    EXPECT_GE(its.taken(packs::Allowance::kSteps), 5000u);
    EXPECT_LE(p.steps(p.ifs("p:big", 1)), 4u);  // (and it is the first one's still)
    // One that is only copied pays for nobody.
    const u64 before = p.may.taken(packs::Allowance::kSteps);
    other = p.registry;
    other.parse(p.ifs("p:big", 1), cmd::kAll, parsed);
    EXPECT_TRUE(parsed.run);
    EXPECT_EQ(p.may.taken(packs::Allowance::kSteps), before);
}

// Whoever reads packs has so many steps, and what a line of theirs names is among them: beyond that nothing is gone through.
TEST(LootValidation, WhoReadsPacksPaysForIt) {
    OfPacks p;
    p.may = packs::Allowance(nullptr, {1u << 20, 1u << 20, 1000});
    p.condition("p:big", many(5000));
    p.reload();
    EXPECT_NE(p.said(p.ifs("p:big", 1)), "");
    EXPECT_TRUE(p.may.over());
    EXPECT_LE(p.may.taken(packs::Allowance::kSteps), 1000u);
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
    EXPECT_EQ(read("time x"), "Expected double @5");
    EXPECT_EQ(read("time "), "Incorrect argument for command @4");  // (a node is gone into where there is something for it)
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
