// SPDX-License-Identifier: GPL-3.0-or-later
// What the server has one of about tests that run (GameTestTicker.SINGLETON, FailedTestTracker), behind a mutex: in which
// dimension the run is, and which tests failed. Asked by commands, by the screen of a test instance block, and by a run that
// begins, goes to another dimension or ends - never by a tick without one. docs/conventions/game-tests.md, "The runner".
#pragma once

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/types.hpp"

namespace server {

class TestsWord {
  public:
    static constexpr u32 kNowhere = ~0u;
    // The dimension the run is in, or on its way to; and none is the run from here on: one that comes somewhere, or goes on, and
    // is not of the number there is, is over (goes_on).
    u32 stop() {
        std::lock_guard lock(mutex_);
        ++number_;
        return std::exchange(where_, kNowhere);
    }
    bool claim(u32 dimension, u32& number) {  // false: there is one
        std::lock_guard lock(mutex_);
        if (where_ != kNowhere) return false;
        where_ = dimension;
        number = number_;
        return true;
    }
    bool goes_on(u32 number) {
        std::lock_guard lock(mutex_);
        return number == number_;
    }
    bool goes_to(u32 number, u32 dimension) {  // false: it has been stopped
        std::lock_guard lock(mutex_);
        if (number != number_) return false;
        where_ = dimension;
        return true;
    }
    void over(u32 number) {
        std::lock_guard lock(mutex_);
        if (number == number_) where_ = kNowhere;
    }

    // What a run has changed that the server has one of - a rule, the difficulty, a clock - is another in this dimension's copy
    // at once, and in the others' when the hub has passed the word on: `said` is how many such words that dimension had said by
    // then (Game::sets_said_). A batch begins where all of them have been heard (Game::sets_heard_), or it would take for what
    // there was what the batch before it has made of it.
    struct Changed {
        u32 dimension = kNowhere, said = 0;
    };
    void changed(Changed c) {
        std::lock_guard lock(mutex_);
        changed_ = c;
    }
    Changed changed() {
        std::lock_guard lock(mutex_);
        return changed_;
    }

    // FailedTestTracker: each once, in the order they failed (vanilla's is a HashSet's).
    void forget_failed() {
        std::lock_guard lock(mutex_);
        failed_.clear();
        names_.clear();
    }
    void remember_failed(std::string_view id) {
        std::lock_guard lock(mutex_);
        if (names_.emplace(id).second) failed_.emplace_back(id);
    }
    std::vector<std::string> failed() {
        std::lock_guard lock(mutex_);
        return failed_;
    }

  private:
    std::mutex mutex_;
    u32 where_ = kNowhere, number_ = 0;
    Changed changed_;
    std::vector<std::string> failed_;
    std::unordered_set<std::string> names_;  // ...the same, to be found
};

}  // namespace server
