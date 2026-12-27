// SPDX-License-Identifier: GPL-3.0-or-later
// What the server has one of about tests that run (GameTestTicker.SINGLETON, FailedTestTracker), behind a mutex: in which
// dimension the run is, and which tests failed. Asked by commands, by the screen of a test instance block, and by a run that
// begins, goes to another dimension or ends - never by a tick without one. docs/conventions/game-tests.md, "The runner".
#pragma once

#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server {

class TestsWord {
  public:
    static constexpr u32 kNowhere = ~0u;
    u32 where() {  // the dimension that has the run there is
        std::lock_guard lock(mutex_);
        return where_;
    }
    bool claim(u32 dimension) {  // false: there is one
        std::lock_guard lock(mutex_);
        if (where_ != kNowhere) return false;
        where_ = dimension;
        return true;
    }
    void moves(u32 dimension) {  // the one there is; kNowhere: it is over
        std::lock_guard lock(mutex_);
        where_ = dimension;
    }

    // FailedTestTracker: each once, in the order they failed (vanilla's is a HashSet's).
    void forget_failed() {
        std::lock_guard lock(mutex_);
        failed_.clear();
    }
    void remember_failed(std::string_view id) {
        std::lock_guard lock(mutex_);
        for (const std::string& one : failed_)
            if (one == id) return;
        failed_.emplace_back(id);
    }
    std::vector<std::string> failed() {
        std::lock_guard lock(mutex_);
        return failed_;
    }

  private:
    std::mutex mutex_;
    u32 where_ = kNowhere;
    std::vector<std::string> failed_;
};

}  // namespace server
