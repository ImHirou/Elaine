// SPDX-License-Identifier: GPL-3.0-or-later
// Many streams enciphered at once, from the first to the last: what the flush of a tick did before the reactors did it
// (net::Reactor::encipher), and the measure of what a tick's bytes cost.
#pragma once

#include <vector>

#include "crypto/cfb8.hpp"

namespace benchmark {

struct CipherJob {
    crypto::Cfb8* state;  // of a stream that no other job is of
    u8* data;
    usize n;
};

inline void encipher_all(const std::vector<CipherJob>& jobs) {
    crypto::Cfb8Lanes lanes;
    for (usize next = 0;;) {
        for (; next < jobs.size() && !lanes.full(); ++next)
            if (jobs[next].n) lanes.add(jobs[next].state, jobs[next].data, jobs[next].n);
        if (lanes.count() == 0) return;
        lanes.run(~usize{0});
        for (u32 l = 0; l < lanes.count();) {
            if (lanes[l].left == 0)
                lanes.drop(l);  // (the one that is in its place now is looked at next)
            else
                ++l;
        }
    }
}

}  // namespace benchmark
