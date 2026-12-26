// SPDX-License-Identifier: GPL-3.0-or-later
// HMAC-SHA256, and the comparison that goes with it: whoever has the key has said it (server/login/forwarding.hpp). Cold.
#pragma once

#include <array>
#include <span>
#include <string_view>

#include "base/types.hpp"

namespace crypto {

std::array<u8, 32> hmac_sha256(std::string_view key, std::span<const u8> data);

// Whether the two are the same - in a time that does not tell how much of them is: for what nobody is to find out byte by
// byte. (That they are not of one length, it tells.)
bool same_secret(std::span<const u8> a, std::span<const u8> b);

}  // namespace crypto
