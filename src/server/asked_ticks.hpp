// SPDX-License-Identifier: GPL-3.0-or-later
// What asks a test's server for a tick (Settings::tick_on_ping; the other end is Room in tests/integration/mcproto.py): said by
// its clients, counted by the net threads, read by the hub, which begins the ticks (Hub::when_asked). Nobody else has any of it.
//
// What says it is a packet that nobody reads, a pong, by the number in it. A client sends one behind what it has said:
//
//   bits 0-2     what it is, beside the end of what its client said: kPing, that somebody waits for the answer to a ping; kWord,
//   that
//                all is said that the tick is to read; kTime, that somebody waits for something that takes ticks
//   bits 3-15    of a kWord or a kTime, which ends its round: how many of them the round has, itself among them
//   bits 16-31   the round
//
// Two clients are two connections, and what comes on one of them may be read before what was sent earlier on the other. So a word
// is none until its whole round is here: then everything is, that anybody had said before it.
#pragma once

#include <atomic>

#include "base/types.hpp"

namespace server {

class AskedTicks {
  public:
    static constexpr u32 kPing = 1, kWord = 2, kTime = 4;

    struct Count {  // how often each has been asked, ever: another number than a moment ago is a new asking
        u32 pings = 0, words = 0, time = 0;
    };
    Count count() const {
        return {pings_.load(std::memory_order_acquire), words_.load(std::memory_order_acquire),
                time_.load(std::memory_order_acquire)};
    }

    // Any net thread, when what came before it on its connection can be read by its owner.
    void say(u32 number) {
        const u32 ends = number & (kWord | kTime);
        const u64 round = u64{(number >> 16) + 1} << 40;
        u64 was = round_.load(std::memory_order_relaxed), is;
        do {
            is = (was >> 40 == round >> 40 ? was : round) + 1;
            if (ends) is |= u64{ends} << 32 | u64{number >> 3 & 0x1FFF} << 16;
        } while (!round_.compare_exchange_weak(was, is, std::memory_order_acq_rel, std::memory_order_relaxed));
        if (number & kPing) pings_.fetch_add(1, std::memory_order_acq_rel);
        const u32 come = is & 0xFFFF, whole = is >> 16 & 0xFFFF;
        if (come == whole) (is >> 32 & kWord ? words_ : time_).fetch_add(1, std::memory_order_acq_rel);
    }
    // The hub, for what asks without a client: a line of the console, somebody who arrives.
    void wait() { time_.fetch_add(1, std::memory_order_acq_rel); }

  private:
    // The round of the last one that came: its number and one, what ends it, how many it has (0: that is not said yet), how many
    // of them have come.
    CACHE_ALIGNED std::atomic<u64> round_{0};
    std::atomic<u32> pings_{0}, words_{0}, time_{0};
};

}  // namespace server
