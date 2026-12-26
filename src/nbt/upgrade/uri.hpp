// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string_view>

namespace nbt::upgrade {

// Does "new URI(s)" (java.net.URI's parser, read from JDK 21) take this address, and is its scheme http or https?
// (TextComponentHoverAndClickEventFix.validateUri; modified UTF-8.)
bool valid_uri(std::string_view s);

}  // namespace nbt::upgrade
