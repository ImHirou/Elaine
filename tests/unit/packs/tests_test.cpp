// SPDX-License-Identifier: GPL-3.0-or-later
// The tests that packs bring, and the environments they run in (server/packs/read/tests.cpp).
#include <algorithm>

#include "numbers.hpp"
#include "oracle.hpp"
#include "server/game_mode.hpp"
#include "server/game_rules.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/tests/registry.hpp"

using namespace pack_numbers;
using namespace server;

namespace {

struct PackTests : PackNumbers {
    std::vector<TestInstance> tests;
    std::vector<std::pair<std::string, std::string>> wrong;  // each file's identifier, and why

    void read(const Strings& files) {
        put("a", files);
        const auto registries = run({"a"});
        const Resources all = laid({"a"});
        const Numbers numbers;
        Problems problems(all);
        Once made;
        read_tests(Reading{all, numbers, problems, {}}, made);
        wrong.clear();
        for (const Problems::Wrong& w : problems.all()) wrong.emplace_back(w.id, w.what);
        ASSERT_TRUE(made.tests);
        tests = std::move(*made.tests);
    }
    const TestInstance* find(std::string_view id) const {
        const auto at = std::ranges::find(tests, id, &TestInstance::id);
        return at == tests.end() ? nullptr : &*at;
    }
    Strings wrong_ids() const {
        Strings out;
        for (const auto& [id, why] : wrong) out.push_back(id);
        return out;
    }
    // The environment `my:e` of these words, by a test that names it.
    std::shared_ptr<const TestEnvironment> environment(const std::string& words, const Strings& more = {}) {
        Strings files = more;
        files.push_back("my/test_environment/e.json=" + words);
        files.push_back("my/test_instance/t.json=" + test("\"my:e\""));
        read(files);
        const TestInstance* const t = find("my:t");
        return t ? t->with : nullptr;
    }
    static std::string test(const std::string& environment, const std::string& more = {}) {
        return "{\"type\":\"block_based\",\"environment\":" + environment + ",\"structure\":\"my:room\",\"max_ticks\":20" + more +
               "}";
    }
};
u32 rule(std::string_view name) {
    return static_cast<u32>(std::ranges::find(kGameRules, name, &GameRuleRow::name) - std::begin(kGameRules));
}

}  // namespace

// The oracle: of the jar's files comes the program's own.
TEST(PackTestsOracle, OfTheJarsFilesItMakesTheProgramsOwn) {
    oracle::Jar jar;
    Once made;
    read_tests(jar.reading(), made);
    ASSERT_TRUE(made.tests);
    const std::span<const TestInstance> own = all_tests();
    ASSERT_EQ(made.tests->size(), own.size());
    for (usize i = 0; i < own.size(); ++i) {
        const TestInstance &a = (*made.tests)[i], &b = own[i];
        EXPECT_EQ(a.id, b.id);
        EXPECT_EQ(a.function, b.function);
        EXPECT_EQ(a.environment, b.environment);
        EXPECT_EQ(a.batch, b.batch);
        EXPECT_EQ(a.dimension + a.structure, b.dimension + b.structure);
        EXPECT_EQ(a.max_ticks, b.max_ticks);
        EXPECT_EQ(a.setup_ticks, b.setup_ticks);
        EXPECT_EQ(a.required, b.required);
        EXPECT_EQ(a.rotation, b.rotation);
        EXPECT_EQ(a.manual_only, b.manual_only);
        EXPECT_EQ(a.max_attempts, b.max_attempts);
        EXPECT_EQ(a.required_successes, b.required_successes);
        EXPECT_EQ(a.sky_access, b.sky_access);
        EXPECT_EQ(a.padding, b.padding);
        EXPECT_EQ(written_out(*a.with), written_out(*b.with));
    }
}

TEST_F(PackTests, EveryKindOfEnvironmentIsRead) {
    auto e = environment("{\"type\":\"clock_time\",\"clock\":\"the_end\",\"time\":18000}");
    ASSERT_TRUE(e) << wrong.at(0).second;
    EXPECT_EQ(e->kind, TestEnvironment::kClockTime);
    EXPECT_EQ(e->clock, 1u);
    EXPECT_EQ(e->time, 18000);
    ASSERT_TRUE(e = environment("{\"type\":\"minecraft:difficulty\",\"difficulty\":\"hard\"}"));
    EXPECT_EQ(e->difficulty, static_cast<u8>(Difficulty::kHard));
    ASSERT_TRUE(e = environment("{\"type\":\"function\",\"setup\":\"my:a\"}"));
    EXPECT_EQ(e->setup, "my:a");
    EXPECT_EQ(e->teardown, "");
    ASSERT_TRUE(
        e = environment("{\"type\":\"game_rules\",\"rules\":{\"random_tick_speed\":100,\"minecraft:mob_griefing\":false}}"));
    using Rules = std::vector<std::pair<u32, i32>>;
    EXPECT_EQ(e->rules, (Rules{{rule("random_tick_speed"), 100}, {rule("mob_griefing"), 0}}));
    ASSERT_TRUE(e = environment("{\"type\":\"timeline_attributes\",\"timelines\":[\"day\",\"minecraft:moon\"]}"));
    EXPECT_EQ(e->timelines, (std::vector<u32>{proto::reg::timeline::kDay, proto::reg::timeline::kMoon}));
    ASSERT_TRUE(e = environment("{\"type\":\"weather\",\"weather\":\"thunder\"}"));
    EXPECT_EQ(e->weather, TestEnvironment::kThunder);
    // One that names another, whose file comes behind it, and has one of its own.
    ASSERT_TRUE(e = environment(
                    "{\"type\":\"all_of\",\"definitions\":[\"my:z\",{\"type\":\"weather\",\"weather\":\"rain\"},\"default\"]}",
                    {"my/test_environment/z.json={\"type\":\"difficulty\",\"difficulty\":\"easy\"}"}));
    ASSERT_EQ(e->all.size(), 3u);
    EXPECT_EQ(e->all[0]->difficulty, static_cast<u8>(Difficulty::kEasy));
    EXPECT_EQ(e->all[1]->weather, TestEnvironment::kRain);
    EXPECT_TRUE(e->all[2]->all.empty());
    EXPECT_EQ(e->of_all, 4u);
}

TEST_F(PackTests, WhatIsNoEnvironmentIsNamed) {
    for (const char* none :
         {"{}", "{\"type\":\"sunshine\"}", "{\"type\":\"clock_time\",\"clock\":\"overworld\"}",
          "{\"type\":\"clock_time\",\"clock\":\"overworld\",\"time\":-1}",
          "{\"type\":\"clock_time\",\"clock\":\"mars\",\"time\":1}", "{\"type\":\"difficulty\",\"difficulty\":\"Hard\"}",
          "{\"type\":\"function\",\"setup\":\"No Name\"}", "{\"type\":\"game_rules\",\"rules\":{\"gravity\":true}}",
          "{\"type\":\"game_rules\",\"rules\":{\"random_tick_speed\":-1}}",
          "{\"type\":\"game_rules\",\"rules\":{\"pvp\":\"on\"}}", "{\"type\":\"game_rules\"}",
          "{\"type\":\"timeline_attributes\",\"timelines\":[\"noon\"]}", "{\"type\":\"weather\",\"weather\":\"snow\"}",
          "{\"type\":\"all_of\"}", "{\"type\":\"all_of\",\"definitions\":[\"my:none\"]}",
          "{\"type\":\"all_of\",\"definitions\":[{\"type\":\"weather\"}]}", "{\"type\":\"all_of\",\"definitions\":[\"my:e\"]}"}) {
        EXPECT_FALSE(environment(none)) << none;
        EXPECT_EQ(wrong_ids(), (Strings{"my:e", "my:t"})) << none;  // (and the test that names it)
        for (const auto& [id, why] : wrong) EXPECT_FALSE(why.empty()) << none;
    }
}

// A rule that is beyond what it may be is refused in the words that 26.4 has for its rules (ExtraCodecs.inRange).
TEST_F(PackTests, ARuleOutOfItsRangeIsSaidToBe) {
    EXPECT_FALSE(environment("{\"type\":\"game_rules\",\"rules\":{\"random_tick_speed\":-1}}"));
    bool said = false;
    for (const auto& [id, why] : wrong) said |= why.find("Value must be within range [0..+\u221e): -1") != std::string::npos;
    EXPECT_TRUE(said) << (wrong.empty() ? "" : wrong.front().second);
    EXPECT_FALSE(environment("{\"type\":\"game_rules\",\"rules\":{\"respawn_radius\":-2}}"));
}

// Two that are made of one another, by way of a third that is written out; and one of two of one of two: 2^n of them.
TEST_F(PackTests, AnEnvironmentHasAnEnd) {
    const auto of = [](const std::string& names) { return "={\"type\":\"all_of\",\"definitions\":[" + names + "]}"; };
    read({"my/test_environment/a.json" + of(of("\"my:b\"").substr(1)), "my/test_environment/b.json" + of("\"my:a\""),
          "my/test_instance/t.json=" + test("\"my:b\"")});
    EXPECT_EQ(wrong.size(), 3u);
    EXPECT_FALSE(find("my:t"));
    Strings files;
    for (u32 i = 0; i < 30; ++i) {
        const std::string last = "\"my:e" + std::to_string(i - 1) + "\"";
        files.push_back("my/test_environment/e" + std::to_string(i) + ".json" + (i == 0 ? of("") : of(last + "," + last)));
        files.push_back("my/test_instance/t" + std::to_string(i) + ".json=" + test("\"my:e" + std::to_string(i) + "\""));
    }
    read(files);
    EXPECT_TRUE(find("my:t11"));   // 4095 of them
    EXPECT_FALSE(find("my:t12"));  // twice as many, and one
    EXPECT_FALSE(find("my:t29"));
}

TEST_F(PackTests, ATestIsReadWithWhatItLeavesOut) {
    const std::string day = "my/test_environment/day.json={\"type\":\"all_of\",\"definitions\":[]}";
    read({day, "my/test_instance/sub/plain.json=" + test("\"my:day\""),
          "my/test_instance/"
          "a.json={\"type\":\"minecraft:function\",\"function\":\"my:own\",\"environment\":{\"type\":\"weather\",\"weather\":"
          "\"rain\"},\"dimension\":\"the_nether\",\"structure\":\"room\",\"max_ticks\":1,\"setup_ticks\":20,\"required\":false,"
          "\"rotation\":"
          "\"180\",\"manual_only\":true,\"max_attempts\":5,\"required_successes\":2,\"sky_access\":true,\"padding\":128}"});
    EXPECT_TRUE(wrong.empty()) << wrong.at(0).second;
    Strings ids;
    for (const TestInstance& t : tests) ids.push_back(t.id);
    EXPECT_EQ(ids, (Strings{"my:a", "minecraft:always_pass", "my:sub/plain"}));  // by the path, then the namespace
    const TestInstance& t = tests[2];
    EXPECT_EQ(t.function, "");
    EXPECT_EQ(t.dimension, "minecraft:overworld");
    EXPECT_EQ(t.structure, "my:room");
    EXPECT_EQ(t.max_ticks, 20);
    EXPECT_EQ(t.setup_ticks, 0);
    EXPECT_TRUE(t.required);
    EXPECT_EQ(t.max_attempts, 1);
    EXPECT_EQ(t.required_successes, 1);
    EXPECT_EQ(t.with->name, "my:day");
    const TestInstance& f = tests[0];
    EXPECT_EQ(f.function, "my:own");
    EXPECT_EQ(f.environment, "[unregistered]");
    EXPECT_NE(f.batch, t.batch);
    EXPECT_EQ(f.with->name, "");
    EXPECT_EQ(f.dimension, "minecraft:the_nether");
    EXPECT_EQ(f.structure, "minecraft:room");
    EXPECT_TRUE(!f.required && f.manual_only && f.sky_access);
    EXPECT_EQ(f.rotation, 2u);
    EXPECT_EQ(f.setup_ticks + f.max_attempts + f.required_successes + f.padding, 20 + 5 + 2 + 128);

    for (const char* more :
         {",\"padding\":129", ",\"padding\":-1", ",\"setup_ticks\":-1", ",\"max_attempts\":0", ",\"required_successes\":0",
          ",\"rotation\":\"90\"", ",\"required\":\"yes\"", ",\"dimension\":\"The End\"", ",\"max_ticks\":0",
          ",\"type\":\"other\"", ",\"structure\":\"A\"", ",\"environment\":\"my:night\"", ",\"type\":\"function\""}) {
        read({day, "my/test_instance/t.json=" + test("\"my:day\"", more)});
        EXPECT_FALSE(find("my:t")) << more;
        EXPECT_EQ(wrong_ids(), (Strings{"my:t"})) << more;
    }
}

// A test that names a large environment in one of its own keeps none of it but the name: ten thousand such are small.
TEST_F(PackTests, WhatIsNamedIsNotWrittenOut) {
    Strings files;
    for (u32 i = 0; i < 12; ++i) {
        const std::string last = "\"my:e" + std::to_string(i - 1) + "\"";
        files.push_back("my/test_environment/e" + std::to_string(i) + ".json={\"type\":\"all_of\",\"definitions\":[" +
                        (i == 0 ? "" : last + "," + last) + "]}");
    }
    const std::string own = "{\"type\":\"all_of\",\"definitions\":[\"my:e10\"]}";
    files.push_back("my/test_instance/a.json=" + test(own));
    files.push_back("my/test_instance/b.json=" + test(own));
    files.push_back("my/test_instance/c.json=" + test("\"my:e10\""));
    read(files);
    ASSERT_TRUE(find("my:a") && find("my:b") && find("my:c"));
    EXPECT_EQ(find("my:a")->with->of_all, 2048u);
    EXPECT_EQ(written_out(*find("my:a")->with), "0(my:e10,)");
    EXPECT_EQ(find("my:a")->batch, find("my:b")->batch);  // (they say the same)
    EXPECT_NE(find("my:a")->batch, find("my:c")->batch);
}
