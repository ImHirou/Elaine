// SPDX-License-Identifier: GPL-3.0-or-later
// Which tests are to run, how often each, and which of them together (RetryOptions, GameTestInfo before it is anywhere,
// GameTestBatch, GameTestBatchFactory of net.minecraft.gametest.framework): what a line of `/test` hands to the runner
// (server/tests/runner.hpp). It knows of no game.
#pragma once

#include <vector>

#include "base/types.hpp"
#include "proto/wire.hpp"
#include "server/tests/registry.hpp"

namespace server {

// RetryOptions
struct TestRetries {
    i32 tries = 1;  // less than one: for as long as it takes
    bool halts = true;
    bool unlimited() const { return tries < 1; }
    bool any() const { return tries != 1; }
    bool left(i64 attempts, i64 successes) const {
        const bool failed = attempts != successes;
        return (unlimited() || attempts < tries) && (!failed || !halts);
    }
};

// GameTestInfo, before it is anywhere: which test, turned how far beside its own turn, in which dimension, how often.
struct PlannedTest {
    const TestInstance* test = nullptr;
    u32 rotation = 0;
    TestRetries retries;
    u8 dimension = 0;
    bool stands = false;  // it has a test instance block already, `at`
    proto::BlockPos at{};
    u32 report = 0;  // whose attempts are counted together: a place in TestRun::reports
};

struct TestBatch {
    std::vector<PlannedTest> tests;  // never empty; one environment, one dimension
    i32 index = 0;
};
// GameTestBatchFactory.fromGameTestInfo(most).batch(tests): those of one environment and one dimension, `most` at a time.
std::vector<TestBatch> batches_of(const std::vector<PlannedTest>& tests, usize most);

}  // namespace server
