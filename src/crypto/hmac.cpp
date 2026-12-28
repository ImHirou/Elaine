// SPDX-License-Identifier: GPL-3.0-or-later
#include "crypto/hmac.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <cstdlib>
#include <string>

namespace crypto {

std::array<u8, 32> hmac_sha256(std::string_view key, std::span<const u8> data) {
    std::array<u8, 32> out{};
    unsigned n = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &n) ||
        n != out.size())
        std::abort();
    return out;
}

void hkdf_expand_sha256(std::string_view extracted, std::string_view info, std::span<u8> out) {
    DCHECK(out.size() <= 255 * 32);
    std::string block;  // T(n - 1), info, n
    for (u8 n = 1; !out.empty(); ++n) {
        block.append(info).push_back(static_cast<char>(n));
        const std::array<u8, 32> t = hmac_sha256(extracted, {reinterpret_cast<const u8*>(block.data()), block.size()});
        const usize part = std::min(out.size(), t.size());
        std::copy_n(t.begin(), part, out.begin());
        out = out.subspan(part);
        block.assign(reinterpret_cast<const char*>(t.data()), t.size());
    }
}

bool same_secret(std::span<const u8> a, std::span<const u8> b) {
    return a.size() == b.size() && (a.empty() || CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0);
}

}  // namespace crypto
