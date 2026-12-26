// SPDX-License-Identifier: GPL-3.0-or-later
// Bell: what a thread sleeps on when more than one thing may be there for it - a task its workers
// finished, a record in one of its rings (docs/conventions/dimensions.md, "Rings"). One owner
// sleeps on it; anybody may ring it.
//
// Whoever rings has put what it has into a ring first - published - and rings then. The owner reads
// seen(), looks at everything it could be rung for, and sleeps on what it read: what came before
// the read it has found, and what comes after it changes the count, on which the kernel does not
// sleep - or finds the owner asleep and wakes it. A ring costs a system call only then.
#pragma once

#include <atomic>

#include "base/platform.hpp"
#include "base/types.hpp"

namespace base {

class Bell {
  public:
    Bell() = default;
    Bell(const Bell&) = delete;
    Bell& operator=(const Bell&) = delete;

    // Any thread (and a signal handler: two atomics and a futex).
    void ring() {
        rings_.fetch_add(1, std::memory_order_seq_cst);
        if (UNLIKELY(sleeping_.load(std::memory_order_seq_cst) != 0)) wake_one(rings_);
    }
    // The owner: the count to sleep on, read before it looks at what it could be rung for.
    u32 seen() const { return rings_.load(std::memory_order_seq_cst); }
    // For an owner that has nothing to do until it is: an hour, for the case that a ring was lost, which none is.
    static constexpr u64 kUntilRung = 3600ull * 1'000'000'000ull;
    // The owner: until it is rung or `timeout_ns` have passed - not at all if it was rung since
    // `seen` was read. May return early.
    void sleep(u32 seen, u64 timeout_ns) {
        sleeping_.store(1, std::memory_order_seq_cst);
        wait_on(rings_, seen, timeout_ns);
        sleeping_.store(0, std::memory_order_seq_cst);
    }
    // ...or until now_ns() is `at_ns`: for who sleeps to a moment - a game to its next tick -, which a time from now, worked out
    // before the thread is put aside for something else, would miss.
    void sleep_until(u32 seen, u64 at_ns) {
        sleeping_.store(1, std::memory_order_seq_cst);
        wait_on_until(rings_, seen, at_ns);
        sleeping_.store(0, std::memory_order_seq_cst);
    }

  private:
    CACHE_ALIGNED std::atomic<u32> rings_{0};
    std::atomic<u32> sleeping_{0};
};

}  // namespace base
