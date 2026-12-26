// SPDX-License-Identifier: GPL-3.0-or-later
// The registry `minecraft:test_instance` (net.minecraft.gametest.framework of the 26.3 jar: GameTestInstance, TestData): the
// tests there are, by name, and what each says of itself. So far those of the jar, which is one; a data pack's come behind them.
// docs/conventions/game-tests.md.
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "base/types.hpp"
#include "text/text.hpp"

namespace server {

struct TestInstance {
    std::string id;
    std::string function;     // FunctionGameTestInstance.function; empty: a BlockBasedTestInstance
    std::string environment;  // TestData.environment: by which tests go together (GameTestInstance.batch)
    std::string dimension, structure;
    i32 max_ticks = 1, setup_ticks = 0;
    bool required = true;
    u32 rotation = 0;  // Rotation's index
    bool manual_only = false;
    i32 max_attempts = 1, required_successes = 1;
    bool sky_access = false;
    i32 padding = 0;  // 0 to 128: room about its structure that is its own as well
};

// By an identifier in full; null: there is none.
const TestInstance* find_test(std::string_view id);
std::span<const TestInstance> all_tests();

// GameTestInstance.describe: what a test instance block's screen shows of it.
text::Text describe(const TestInstance& test);

}  // namespace server
