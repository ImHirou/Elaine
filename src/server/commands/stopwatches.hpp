// SPDX-License-Identifier: GPL-3.0-or-later
// Stopwatches (net.minecraft.world.Stopwatches, 26.3): `/stopwatch` makes one, `/execute if stopwatch` asks how long it has
// run. The server has one set of them, whichever dimension asks, behind a mutex of its own (server::Shared). They go by the
// clock and not by ticks: one runs on in a game that is frozen, and stands while the server does. world.json keeps how long
// each has run (WorldKept::stopwatches), as vanilla's saved data `stopwatches` does.
#pragma once

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server {

// One as it is kept over a restart (Stopwatches.pack): for how long it had run.
struct KeptStopwatch {
    std::string id;
    i64 elapsed_ms = 0;
};

class Stopwatches {
  public:
    Stopwatches() = default;
    explicit Stopwatches(const std::vector<KeptStopwatch>& kept);  // Stopwatches.unpack: they go on from here
    Stopwatches(const Stopwatches&) = delete;
    Stopwatches& operator=(const Stopwatches&) = delete;

    // Seconds since it was made or restarted; none: there is none of that name.
    std::optional<double> elapsed(std::string_view id) const;
    // False: there is one of that name already.
    bool add(std::string_view id);
    // False: there is none.
    bool restart(std::string_view id);
    bool remove(std::string_view id);

    std::vector<std::string> ids() const;
    std::vector<KeptStopwatch> kept() const;

  private:
    struct Stopwatch {
        i64 created_ms = 0;      // creationTime, by Util.getMillis: a clock that only goes on, and begins with the machine
        i64 accumulated_ms = 0;  // accumulatedElapsedTime: from before the server was started
        // (A file may say any number: Java's sum wraps.)
        i64 elapsed(i64 now) const { return java_add(accumulated_ms, java_sub(now, created_ms)); }
    };

    mutable std::mutex mutex_;
    std::map<std::string, Stopwatch, std::less<>> all_;
};

}  // namespace server
