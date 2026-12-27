// SPDX-License-Identifier: GPL-3.0-or-later
// The tests there are, by their names (server/tests/registry.hpp), and which run together (server/tests/plan.hpp). What a pack
// says of one: tests/unit/packs/tests_test.cpp.
#include <gtest/gtest.h>

#include <memory>

#include "server/tests/plan.hpp"

using namespace server;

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
    // commons-io's own: behind a star a "?" takes one character, and is the star's end.
    EXPECT_FALSE(test_matches("my:abc", "my:*?"));
    EXPECT_FALSE(test_matches("my:abc", "my:*?c"));
    EXPECT_TRUE(test_matches("my:a", "my:*?"));
    EXPECT_FALSE(test_matches("minecraft:always_pass", "*?pass"));
    EXPECT_TRUE(test_matches("my:abab", "my:*ab"));  // (the first is not the last: it is looked for again)
    EXPECT_TRUE(test_matches("my:abcabd", "my:*ab?"));
    // (Many stars, and many words, over a long name end all the same.)
    std::string words;
    for (u32 i = 0; i < 100; ++i) words += "a*";
    EXPECT_FALSE(test_matches("my:" + std::string(2000, 'a'), "my:" + words + "b"));
    EXPECT_FALSE(test_matches("my:" + std::string(2000, 'a'), "my:" + std::string(200, '*') + "b"));
}

// GameTestBatchFactory: by the environment and the dimension, fifty at a time; an environment that is written out is one with
// another that says the same.
TEST(GameTests, TestsOfOneEnvironmentRunTogether) {
    TestInstance named, rain, rain_too, sun;
    BatchNumbers numbers;
    const auto weather = [&](TestInstance& t, TestEnvironment::Weather w) {
        const auto e = std::make_shared<TestEnvironment>();
        e->kind = TestEnvironment::kWeather, e->weather = w;
        t.environment = kUnregistered, t.with = e, t.batch = numbers.of(t.environment, *e);
    };
    named.environment = "my:day", named.batch = numbers.of(named.environment, *named.with);
    weather(rain, TestEnvironment::kRain), weather(rain_too, TestEnvironment::kRain), weather(sun, TestEnvironment::kClear);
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
