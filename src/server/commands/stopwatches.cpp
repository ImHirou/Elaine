// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/stopwatches.hpp"

namespace server {

std::optional<double> Stopwatches::elapsed(std::string_view) const { return std::nullopt; }

}  // namespace server
