// SPDX-License-Identifier: GPL-3.0-or-later
// The registries `minecraft:test_instance` and `minecraft:test_environment` (net.minecraft.gametest.framework of the 26.3 jar:
// GameTestInstance, TestData, TestEnvironmentDefinition): the tests there are, by name, what each says of itself, and what the
// world is to be like while it runs. The jar's, which are one of each, and those of the packs that are on as the server starts
// (server/packs/tests.cpp): a `/reload` changes none of it. docs/conventions/game-tests.md.
#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "text/text.hpp"

namespace server {

// TestEnvironmentDefinition, one of its seven kinds.
struct TestEnvironment {
    enum Kind : u8 { kAllOf, kClockTime, kDifficulty, kFunctions, kGameRules, kTimelines, kWeather };
    enum Weather : u8 { kClear, kRain, kThunder };  // TestEnvironmentDefinition.Weather.Type
    Kind kind = kAllOf;
    std::string name;  // "my:night"; empty: it is written out where it is named (Holder.Direct)
    std::vector<std::shared_ptr<const TestEnvironment>> all;  // kAllOf: `definitions`, in their order
    u32 clock = 0;                                            // kClockTime: by reg::world_clock
    i32 time = 0;
    u8 difficulty = 0;                       // kDifficulty: Difficulty's number
    std::string setup, teardown;             // kFunctions: identifiers in full; empty: none
    std::vector<std::pair<u32, i32>> rules;  // kGameRules: rows of kGameRules, and what each is set to
    std::vector<u32> timelines;              // kTimelines: by reg::timeline, in their order
    Weather weather = kClear;                // kWeather
    u32 of_all = 1;                          // it and all it is made of: what one comes to has an end (kMostInOne)
    static constexpr u32 kMostInOne = 4096;
};
// All it says, in words of ours, those that have a name by that: two that are written out where they are named are one if these
// are (a record of a record; of a Holder.Reference it is the reference).
std::string written_out(const TestEnvironment& e);

struct TestInstance {
    std::string id;
    std::string function;     // FunctionGameTestInstance.function; empty: a BlockBasedTestInstance
    std::string environment;  // TestData.environment, what it is called (Holder.getRegisteredName)
    u32 batch = 0;  // ...and which it is: tests of one go together (GameTestBatchFactory.BatchKey, beside the dimension)
    std::string dimension, structure;
    i32 max_ticks = 1, setup_ticks = 0;
    bool required = true;
    u32 rotation = 0;  // Rotation's index
    bool manual_only = false;
    i32 max_attempts = 1, required_successes = 1;
    bool sky_access = false;
    i32 padding = 0;  // 0 to 128: room about its structure that is its own as well
    std::shared_ptr<const TestEnvironment> with = std::make_shared<TestEnvironment>();  // never null
};
inline constexpr std::string_view kUnregistered = "[unregistered]";  // Holder.Direct.getRegisteredName

// By an identifier in full; null: there is none. What these return stays where it is for as long as the server runs.
const TestInstance* find_test(std::string_view id);
std::span<const TestInstance> all_tests();  // in the registry's order: by the path, then the namespace
// ResourceSelectorArgument.matches: "FilenameUtils.wildcardMatch(id.toString(), pattern)" of commons-io 2.20.0 - `*` is any
// number of characters, `?` one, and behind a star it ends that -, the pattern being minecraft's where it names no namespace.
bool test_matches(std::string_view id, std::string_view pattern);

// Numbers for environments, each its own: by its name, or by written_out where it has none.
class BatchNumbers {
  public:
    u32 of(std::string_view name, const TestEnvironment& e);

  private:
    std::unordered_map<std::string, u32> all_;
};

// Those of the packs as well: before the world is opened, by the thread that opens it, and never again (a test aside).
void set_tests(std::vector<TestInstance> all);

// GameTestInstance.describe: what a test instance block's screen shows of it.
text::Text describe(const TestInstance& test);

}  // namespace server
