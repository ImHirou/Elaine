// SPDX-License-Identifier: GPL-3.0-or-later
// Stopwatches (net.minecraft.world.Stopwatches, 26.3): `/stopwatch` makes one, `/execute if stopwatch` asks how long it has
// run. The server has one set of them, whichever dimension asks.
#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server {

class Stopwatches {
  public:
    // Seconds since it was made or restarted; none: there is none of that name.
    std::optional<double> elapsed(std::string_view id) const;

  private:
    mutable std::mutex mutex_;
};

}  // namespace server
