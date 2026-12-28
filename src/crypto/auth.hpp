// SPDX-License-Identifier: GPL-3.0-or-later
// Who somebody is, where nobody else says it, and random bytes (OpenSSL's; cold): the UUIDs of offline mode, new ones, and how
// one is written.
#pragma once

#include <string>
#include <string_view>

#include "base/types.hpp"

namespace crypto {

// UUID.nameUUIDFromBytes("OfflinePlayer:" + name): version-3 (MD5) UUID used in offline mode.
Uuid offline_uuid(std::string_view name);

void random_bytes(u8* out, usize n);
Uuid random_uuid();  // version 4

// "069a79f4-44e9-4726-a5be-fca90e38aaf5"
std::string uuid_to_string(Uuid u);
// Accepts dashed or undashed hex. Returns false if malformed.
bool uuid_from_string(std::string_view s, Uuid& out);

}  // namespace crypto
