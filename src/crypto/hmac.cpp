// SPDX-License-Identifier: GPL-3.0-or-later
#include "crypto/hmac.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <cstdlib>

namespace crypto {

std::array<u8, 32> hmac_sha256(std::string_view key, std::span<const u8> data) {
    std::array<u8, 32> out{};
    unsigned n = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &n) ||
        n != out.size())
        std::abort();
    return out;
}

bool same_secret(std::span<const u8> a, std::span<const u8> b) {
    return a.size() == b.size() && (a.empty() || CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0);
}

}  // namespace crypto
