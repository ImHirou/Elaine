// SPDX-License-Identifier: GPL-3.0-or-later
// The tests there are and what a pack says of them (server/tests/registry.hpp, server/packs/tests.hpp), and which run together
// (server/tests/plan.hpp).
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>

#include "nbt/snbt.hpp"
#include "server/game_mode.hpp"
#include "server/game_rules.hpp"
#include "server/packs/tests.hpp"
#include "server/tests/plan.hpp"

using namespace server;

namespace {

// Every environment there is to name.
using Named = std::map<std::string, std::shared_ptr<const TestEnvironment>, std::less<>>;
std::shared_ptr<const TestEnvironment> named(void* ctx, std::string_view id) {
    const Named& all = *static_cast<const Named*>(ctx);
    const auto at = all.find(id);
    return at == all.end() ? nullptr : at->second;
}

struct Tag {
    explicit Tag(std::string_view snbt) {
        u32 at = 0;
        nbt::SnbtError err;
        EXPECT_TRUE(nbt::read_snbt(snbt, at, bytes, err)) << snbt;
        EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    }
    base::ByteBuf bytes;
    nbt::Doc doc;
};
bool environment(std::string_view snbt, TestEnvironment& out, std::string& why, Named all = {}) {
    return packs::read_environment(Tag(snbt).doc.root(), out, &named, &all, why);
}
bool test(std::string_view snbt, TestInstance& out, std::string& why, Named all = {}) {
    return packs::read_test(Tag(snbt).doc.root(), out, &named, &all, why);
}
u32 rule(std::string_view name) {
    return static_cast<u32>(std::ranges::find(kGameRules, name, &GameRuleRow::name) - std::begin(kGameRules));
}

}  // namespace

TEST(GameTests, TheJarHasOne) {
    const TestInstance* const t = find_test("minecraft:always_pass");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->function, "minecraft:always_pass");
    EXPECT_EQ(t->environment, "minecraft:default");
    EXPECT_EQ(t->with->kind, TestEnvironment::kAllOf);
    EXPECT_TRUE(t->with->all.empty());
    EXPECT_FALSE(t->required);
    EXPECT_FALSE(find_test("always_pass"));
}

// FilenameUtils.wildcardMatch, of a pattern that is minecraft's where it names nobody's.
TEST(GameTests, APatternTakesNames) {
    EXPECT_TRUE(test_matches("minecraft:always_pass", "*"));
    EXPECT_TRUE(test_matches("minecraft:always_pass", "always_*"));
    EXPECT_TRUE(test_matches("minecraft:always_pass", "*:*"));
    EXPECT_TRUE(test_matches("minecraft:always_pass", "min*:*ways?pass"));
    EXPECT_FALSE(test_matches("my:always_pass", "*"));  // ("minecraft:*")
    EXPECT_TRUE(test_matches("my:a/b", "*:a/?"));
    EXPECT_FALSE(test_matches("my:a/b", "*:a/??"));
    EXPECT_TRUE(test_matches("my:aab", "my:*ab"));
    EXPECT_FALSE(test_matches("my:aab", "my:"));
    EXPECT_TRUE(test_matches("my:aab", "my:***"));
    // (Many stars over a long name end all the same.)
    EXPECT_FALSE(test_matches("my:" + std::string(2000, 'a'), "my:" + std::string(200, '*') + "b"));
}

TEST(GameTests, EveryKindOfEnvironmentIsRead) {
    TestEnvironment e;
    std::string why;
    ASSERT_TRUE(environment("{type:\"clock_time\",clock:\"minecraft:the_end\",time:18000}", e, why)) << why;
    EXPECT_EQ(e.kind, TestEnvironment::kClockTime);
    EXPECT_EQ(e.clock, 1u);
    EXPECT_EQ(e.time, 18000);
    ASSERT_TRUE(environment("{type:\"minecraft:difficulty\",difficulty:\"hard\"}", e, why)) << why;
    EXPECT_EQ(e.difficulty, static_cast<u8>(Difficulty::kHard));
    ASSERT_TRUE(environment("{type:\"function\",setup:\"my:a\"}", e, why)) << why;
    EXPECT_EQ(e.setup, "my:a");
    EXPECT_EQ(e.teardown, "");
    ASSERT_TRUE(
        environment("{type:\"game_rules\",rules:{\"minecraft:random_tick_speed\":100,\"minecraft:mob_griefing\":0b}}", e, why))
        << why;
    using Rules = std::vector<std::pair<u32, i32>>;
    EXPECT_EQ(e.rules, (Rules{{rule("random_tick_speed"), 100}, {rule("mob_griefing"), 0}}));
    ASSERT_TRUE(environment("{type:\"timeline_attributes\",timelines:[\"day\",\"minecraft:moon\"]}", e, why)) << why;
    EXPECT_EQ(e.timelines, 0b101u);
    ASSERT_TRUE(environment("{type:\"weather\",weather:\"thunder\"}", e, why)) << why;
    EXPECT_EQ(e.weather, TestEnvironment::kThunder);

    const auto night = std::make_shared<TestEnvironment>(e);
    ASSERT_TRUE(environment("{type:\"all_of\",definitions:[\"my:night\",{type:\"weather\",weather:\"rain\"}]}", e, why,
                            {{"my:night", night}}))
        << why;
    ASSERT_EQ(e.all.size(), 2u);
    EXPECT_EQ(e.all[0], night);
    EXPECT_EQ(e.all[1]->weather, TestEnvironment::kRain);
    EXPECT_EQ(e.of_all, 3u);
}

TEST(GameTests, WhatIsNoEnvironmentIsRefused) {
    TestEnvironment e;
    std::string why;
    for (const char* none :
         {"{}", "{type:\"sunshine\"}", "{type:\"clock_time\",clock:\"overworld\"}",
          "{type:\"clock_time\",clock:\"overworld\",time:-1}", "{type:\"clock_time\",clock:\"mars\",time:1}",
          "{type:\"difficulty\",difficulty:\"Hard\"}", "{type:\"function\",setup:\"No Name\"}",
          "{type:\"game_rules\",rules:{\"minecraft:gravity\":1b}}",
          "{type:\"game_rules\",rules:{\"minecraft:random_tick_speed\":-1}}",
          "{type:\"game_rules\",rules:{\"minecraft:pvp\":\"on\"}}", "{type:\"timeline_attributes\",timelines:[\"noon\"]}",
          "{type:\"weather\",weather:\"snow\"}", "{type:\"all_of\"}", "{type:\"all_of\",definitions:[\"my:none\"]}"}) {
        why.clear();
        EXPECT_FALSE(environment(none, e, why)) << none;
        EXPECT_FALSE(why.empty()) << none;
    }
    // One of two, of two, of two: it is not made of a million.
    Named all;
    all["my:0"] = std::make_shared<TestEnvironment>();
    u32 i = 1;
    for (; i < 40; ++i) {
        const std::string last = "\"my:" + std::to_string(i - 1) + "\"";
        auto made = std::make_shared<TestEnvironment>();
        if (!environment("{type:\"all_of\",definitions:[" + last + "," + last + "]}", *made, why, all)) break;
        all["my:" + std::to_string(i)] = made;
    }
    EXPECT_EQ(i, 12u);  // 8191 are more than 4096
}

TEST(GameTests, ATestIsReadWithWhatItLeavesOut) {
    const Named all{{"my:day", std::make_shared<TestEnvironment>()}};
    TestInstance t;
    std::string why;
    ASSERT_TRUE(test("{type:\"block_based\",environment:\"my:day\",structure:\"my:room\",max_ticks:100}", t, why, all)) << why;
    EXPECT_EQ(t.function, "");
    EXPECT_EQ(t.dimension, "minecraft:overworld");
    EXPECT_EQ(t.structure, "my:room");
    EXPECT_EQ(t.max_ticks, 100);
    EXPECT_EQ(t.setup_ticks, 0);
    EXPECT_TRUE(t.required);
    EXPECT_EQ(t.max_attempts, 1);
    EXPECT_EQ(t.required_successes, 1);
    EXPECT_EQ(t.batch, "my:day");
    ASSERT_TRUE(
        test("{type:\"minecraft:function\",function:\"my:own\",environment:{type:\"weather\",weather:\"rain\"},dimension:\"the_"
             "nether\","
             "structure:\"room\",max_ticks:1,setup_ticks:20,required:0b,rotation:\"180\",manual_only:1b,max_attempts:5,required_"
             "successes:2,"
             "sky_access:1b,padding:128}",
             t, why))
        << why;
    EXPECT_EQ(t.function, "my:own");
    EXPECT_EQ(t.environment, "[unregistered]");
    EXPECT_NE(t.batch, t.environment);
    EXPECT_EQ(t.dimension, "minecraft:the_nether");
    EXPECT_EQ(t.structure, "minecraft:room");
    EXPECT_TRUE(!t.required && t.manual_only && t.sky_access);
    EXPECT_EQ(t.rotation, 2u);
    EXPECT_EQ(t.setup_ticks + t.max_attempts + t.required_successes + t.padding, 20 + 5 + 2 + 128);
    const std::string whole = "type:\"block_based\",environment:\"my:day\",structure:\"my:room\",max_ticks:1";
    for (const char* more : {",padding:129", ",padding:-1", ",setup_ticks:-1", ",max_attempts:0", ",required_successes:0",
                             ",rotation:\"90\"", ",required:\"yes\"", ",dimension:\"The End\"", ",max_ticks:0",
                             ",environment:\"my:night\"", ",structure:\"A\"", ",type:\"other\""}) {
        TestInstance none;
        EXPECT_FALSE(test("{" + whole + more + "}", none, why, all)) << more;
    }
    EXPECT_FALSE(test("{type:\"function\",environment:\"my:day\",structure:\"a\",max_ticks:1}", t, why, all));  // (no function)
}

// GameTestBatchFactory: by the environment and the dimension, fifty at a time; an environment that is written out is one with
// another that says the same.
TEST(GameTests, TestsOfOneEnvironmentRunTogether) {
    const Named all{{"my:day", std::make_shared<TestEnvironment>()}};
    TestInstance named, rain, rain_too, sun;
    std::string why;
    const std::string rest = ",structure:\"a\",max_ticks:1}";
    ASSERT_TRUE(test("{type:\"block_based\",environment:\"my:day\"" + rest, named, why, all));
    ASSERT_TRUE(test("{type:\"block_based\",environment:{type:\"weather\",weather:\"rain\"}" + rest, rain, why));
    ASSERT_TRUE(test("{type:\"block_based\",environment:{weather:\"rain\",type:\"minecraft:weather\"}" + rest, rain_too, why));
    ASSERT_TRUE(test("{type:\"block_based\",environment:{type:\"weather\",weather:\"clear\"}" + rest, sun, why));
    std::vector<PlannedTest> plans;
    const auto add = [&](const TestInstance& t, u8 dimension, u32 times) {
        for (u32 i = 0; i < times; ++i) {
            PlannedTest& p = plans.emplace_back();
            p.test = &t, p.dimension = dimension, p.report = static_cast<u32>(plans.size() - 1);
        }
    };
    add(named, 0, 60), add(rain, 0, 1), add(named, 1, 1), add(rain_too, 0, 1), add(sun, 0, 1), add(named, 0, 45);
    const std::vector<TestBatch> batches = batches_of(plans, 50);
    const auto shape = [&] {
        std::vector<std::vector<u32>> out;
        for (const TestBatch& b : batches)
            out.push_back({static_cast<u32>(b.tests.size()), static_cast<u32>(b.index), b.tests[0].dimension, b.tests[0].report});
        return out;
    };
    EXPECT_EQ(shape(), (std::vector<std::vector<u32>>{
                           {50, 0, 0, 0}, {50, 1, 0, 50}, {5, 2, 0, 104}, {2, 0, 0, 60}, {1, 0, 1, 61}, {1, 0, 0, 63}}));
    EXPECT_EQ(batches[1].tests[10].report, 64u);  // (behind the sixtieth, those that came later)
    EXPECT_TRUE(batches_of({}, 50).empty());
}

// RetryOptions.hasTriesLeft
TEST(GameTests, HowOftenATestIsTried) {
    const TestRetries once;
    EXPECT_FALSE(once.any());
    EXPECT_FALSE(once.left(1, 1));
    const TestRetries three{3, false}, until{0, true}, always{0, false};
    EXPECT_TRUE(three.any() && three.left(2, 0) && !three.left(3, 3));
    EXPECT_TRUE(until.unlimited() && until.left(1000, 1000) && !until.left(5, 4));
    EXPECT_TRUE(always.left(1000, 0));
}
