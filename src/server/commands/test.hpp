// SPDX-License-Identifier: GPL-3.0-or-later
// `/test`: TestCommand, TestFinder (net.minecraft.gametest.framework of the 26.3 jar). What runs the tests it finds is
// server/tests/runner.hpp. docs/conventions/game-tests.md.
//
// A line is carried out in the game of its source's level, where every test instance block it looks for by a place is; `locate`
// alone looks in every dimension, and a run goes where its tests are.
#pragma once

#include <vector>

#include "server/commands/command.hpp"
#include "server/tests/instance.hpp"
#include "server/tests/runner.hpp"

namespace server {

struct Game::Testing {
    static void enter(cmd::Registry& r);

  private:
    // Which tests a line means: by a pattern, those that failed, or those whose blocks stand somewhere (TestFinder.Builder).
    enum Where { kNear, kNearest, kLookedAt, kAbout };
    static constexpr i32 kNearby = 15, kFar = 250, kFarthest = 1024;  // TEST_NEARBY_SEARCH_RADIUS, TEST_FULL_.., MAX_CLEAR_RADIUS

    static i32 run(cmd::Invocation& in);
    static i32 verify(cmd::Invocation& in);
    static i32 locate(cmd::Invocation& in);
    static i32 reset(cmd::Invocation& in);
    static i32 clear(cmd::Invocation& in);
    static i32 stop(cmd::Invocation& in);
    static i32 pos(cmd::Invocation& in);
    static i32 create(cmd::Invocation& in);

    static bool selected(cmd::Invocation& in, std::vector<const TestInstance*>& out);  // those of `tests`
    static bool with_structure(cmd::Invocation& in, const std::vector<const TestInstance*>& tests, i64 times, usize most,
                               std::vector<const TestInstance*>& out);
    static bool dimension_of(cmd::Invocation& in, const TestInstance& test, u32& out);
    static std::vector<proto::BlockPos> blocks_about(Game& g, proto::BlockPos center, i32 radius);
    static bool places(cmd::Invocation& in, Where where, i32 radius, std::vector<proto::BlockPos>& out);
    static bool block_at(Game& g, proto::BlockPos at, TestBlockData& out);
    static bool planned(cmd::Invocation& in, proto::BlockPos at, PlannedTest& out);
    static bool too_much(cmd::Invocation& in, const std::vector<proto::BlockPos>& at);
    static i32 threw(cmd::Invocation& in, std::string_view what);

    // What a player looks along, and at: Entity.pick, of it or of what it looks through.
    struct Look {
        Uuid player{};
        bool through_camera = false, there = false;
        double from[3] = {}, along[3] = {};
        proto::BlockPos at{};  // the block ten blocks of its look end at
    };
    static void look_there(Game& g, Look& look);
    static Look look_of(Game& g, const cmd::Source& source, bool through_camera);
};

}  // namespace server
