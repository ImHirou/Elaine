// SPDX-License-Identifier: GPL-3.0-or-later
// AES-128-CFB8, the protocol's stream cipher (key == IV == shared secret), on AES-NI.
//
// CFB8 costs one AES block per *byte*, and encryption is serial per stream (each byte's
// keystream depends on the previous ciphertext byte), so a single stream is latency-bound
// at ~40 cycles/byte. Two things get the throughput back:
//   * decrypt(): the feedback is ciphertext we already have, so 8 blocks run in parallel.
//   * Cfb8Lanes: up to 8 independent streams (connections) interleaved, filling the AES unit's
//     pipeline. This is what a reactor sends through (net::Reactor::encipher).
#pragma once

#include <emmintrin.h>  // __m128i; the AES-NI intrinsics are cfb8.cpp's (<immintrin.h> is 0.7 s a file)

#include <span>

#include "base/types.hpp"

namespace crypto {

struct Cfb8 {
    __m128i rk[11];  // AES-128 encryption round keys (CFB only ever uses the forward cipher)
    __m128i sr;      // shift register: the last 16 ciphertext bytes

    void init(const u8 key[16]);  // IV = key, as the protocol specifies
    void encrypt(u8* data, usize n);
    void decrypt(u8* data, usize n);
};

// Streams side by side, for whoever has more of them than the pipeline holds and will not wait for the last to have the first:
// a lane that is free is given a stream (add), and run() takes all that are in one on by the same number of bytes. So a stream
// waits for none that is longer: its lane is another's as soon as it is through.
class Cfb8Lanes {
  public:
    static constexpr u32 kLanes = 8;
    struct Lane {
        Cfb8* state;
        u8* at;  // enciphered in place, up to here
        usize left;
        u32 who;  // the caller's: whose it is
    };

    u32 count() const { return count_; }
    bool full() const { return count_ == kLanes; }
    const Lane& operator[](u32 lane) const { return lane_[lane]; }

    // Not of a stream that is in a lane already, and not when full().
    void add(Cfb8* state, u8* data, usize n, u32 who = 0) {
        DCHECK(!full());
        lane_[count_++] = {state, data, n, who};
    }
    // Takes a stream out, through or not: its state is that behind the last byte that was enciphered. The last lane is this one
    // from here on.
    void drop(u32 lane) {
        DCHECK(lane < count_);
        lane_[lane] = lane_[--count_];
    }
    // Every stream goes on by as many bytes as the one that has the least left, or by `most` if that is less. Returned is by
    // how many.
    usize run(usize most);

  private:
    Lane lane_[kLanes];
    u32 count_ = 0;
};

struct Cfb8Job {
    Cfb8* state;
    u8* data;
    usize n;
};

// In-place encryption of many independent streams. Equivalent to calling encrypt() per job.
// Every job must reference a distinct Cfb8 state.
void cfb8_encrypt_batch(std::span<Cfb8Job> jobs);

}  // namespace crypto
