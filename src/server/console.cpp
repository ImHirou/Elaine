// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/console.hpp"

#include <pthread.h>

#include <cstring>

#include "base/log.hpp"

namespace server {

Console::Console() = default;

Console::~Console() {
    if (running_) {
        in_.stop();
        pthread_join(thread_, nullptr);
    }
}

void Console::start(base::Bell* bell) {
    bell_ = bell;
    if (!in_.ok()) return;
    auto start = [](void* self) -> void* {
        base::set_thread_name("console");
        static_cast<Console*>(self)->run();
        return nullptr;
    };
    const int err = pthread_create(&thread_, nullptr, start, this);
    running_ = err == 0;
    if (!running_) LOG_WARN("console: no thread to read it (%s); the server goes on without one", std::strerror(err));
}

void Console::run() {
    std::string pending;
    char buf[4096];
    bool overlong = false;  // the line being read has outgrown kMaxLine: skip to its end
    while (true) {
        const isize n = in_.read(buf, sizeof buf);
        if (n <= 0) return;  // end of input, not ours to read (a background job), or told to stop
        // The lines of one read are handed over together: what was written at once - a command
        // and the mark behind it (tools/vanilla/pace.py) - is read by one loop of the game,
        // never the first line by one and the second by the next. (The hub passes them on as it
        // finds them: together.)
        bool any = false;
        for (isize i = 0; i < n; ++i) {
            const char c = buf[i];
            if (c != '\n') {
                if (pending.size() < kMaxLine)
                    pending += c;
                else
                    overlong = true;
                continue;
            }
            if (!pending.empty() && pending.back() == '\r') pending.pop_back();
            if (!overlong && !pending.empty()) {
                // A full ring means nobody reads the console: the line is dropped.
                if (u8* p = lines_.alloc(static_cast<u32>(pending.size()))) {
                    std::memcpy(p, pending.data(), pending.size());
                    lines_.commit();
                    any = true;
                }
            }
            pending.clear();
            overlong = false;
        }
        if (any) {
            lines_.publish();
            if (bell_) bell_->ring();
        }
    }
}

bool Console::at_rest() {
    if (!running_) return true;
    const u8* payload;
    u32 n;
    return in_.at_rest() && !lines_.front(payload, n);  // (in this order: a line is in the ring before its thread comes for more)
}

bool Console::next(std::string& line) {
    const u8* payload;
    u32 n;
    if (!lines_.front(payload, n)) return false;
    line.assign(reinterpret_cast<const char*>(payload), n);
    lines_.pop(n);
    lines_.release();
    return true;
}

}  // namespace server
