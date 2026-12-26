// SPDX-License-Identifier: GPL-3.0-or-later
// A wake of the reactor's loop (net::Reactor::wake, woken) that meets the loop as it hears the one before: what was pushed is
// seen by the loop then, or the loop is rung again.
#include <gtest/gtest.h>

#if !defined(_WIN32)

#include <immintrin.h>
#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <atomic>
#include <thread>

#include "base/clock.hpp"
#include "net/reactor.hpp"
#include "outbound_rig.hpp"

namespace {

// The thread runs on the `nth` of the processors it may run on, from here to the end of the block. (Two threads on one never do
// anything at once, and that is where a busy machine puts them.)
struct OnProcessor {
    cpu_set_t was;
    explicit OnProcessor(u32 nth) {
        CPU_ZERO(&was);
        pthread_getaffinity_np(pthread_self(), sizeof was, &was);
        for (u32 cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
            if (!CPU_ISSET(cpu, &was) || nth-- != 0) continue;
            cpu_set_t one;
            CPU_ZERO(&one);
            CPU_SET(cpu, &one);
            pthread_setaffinity_np(pthread_self(), sizeof one, &one);
            return;
        }
    }
    ~OnProcessor() { pthread_setaffinity_np(pthread_self(), sizeof was, &was); }
};

}  // namespace

// An owner posts and rings while the loop hears that it was rung, over and over, as nearly at once as it can be had: the loop
// takes a little longer where it saw nothing, and a little less where it saw what was posted. (With a store where the exchange
// is, one in some hundred of these was neither seen nor rung for. A quarter of a second of it: on a machine whose processors are
// taken there are fewer of them, and it is no longer.)
TEST(ReactorWake, NoneIsLost) {
    constexpr u32 kRounds = 400000;
    net::OutboundRig rig(net::OutboundRig::config(1));
    base::ByteBuf buf(16);
    buf.tag = net::buf_tag(net::kHubOwner);
    alignas(64) std::atomic<u32> round{0};
    alignas(64) std::atomic<u32> done{0};
    const auto await = [](const std::atomic<u32>& what, u32 n) {
        for (u32 spins = 0; what.load(std::memory_order_acquire) != n; ++spins) {
            if (spins < 2000)
                _mm_pause();
            else
                std::this_thread::yield();
        }
    };
    constexpr u32 kEnd = ~0u;
    std::thread owner([&] {
        const OnProcessor second(1);
        for (u32 i = 1;; ++i) {
            for (u32 spins = 0; round.load(std::memory_order_acquire) != i; ++spins) {
                if (round.load(std::memory_order_acquire) == kEnd) return;
                if (spins < 2000)
                    _mm_pause();
                else
                    std::this_thread::yield();
            }
            // (For a connection there is none of: the loop gives the buffer back, and that is how it is known to have looked.)
            rig.r.post(net::kHubOwner, {~0u, 0, net::OutKind::Send, 0, &buf});
            rig.r.wake();
            done.store(i, std::memory_order_release);
        }
    });
    const OnProcessor first(0);
    const u64 until = base::now_ns() + 250 * base::kNsPerMs;
    u32 lost = 0, rounds = 0, late = 0;
    while (rounds < kRounds && base::now_ns() < until) {
        ++rounds;
        rig.ring();  // the one that is being heard
        round.store(rounds, std::memory_order_release);
        for (volatile u32 i = 0; i < late; i = i + 1) {}
        rig.hear();
        await(done, rounds);
        base::ByteBuf* back = nullptr;
        const bool seen = rig.r.recycled(net::kHubOwner).pop(back);
        lost += !seen && !rig.rung();
        late = !seen ? std::min(late + 1, 2000u) : late ? late - 1 : 0;
        rig.hear();  // (what was not seen is out of the way of the next round)
        EXPECT_NE(seen, rig.r.recycled(net::kHubOwner).pop(back));
    }
    round.store(kEnd, std::memory_order_release);
    owner.join();
    EXPECT_EQ(lost, 0u) << "of " << rounds;
}

#endif
