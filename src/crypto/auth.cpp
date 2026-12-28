// SPDX-License-Identifier: GPL-3.0-or-later
#include "crypto/auth.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstdlib>

namespace crypto {

Uuid offline_uuid(std::string_view name) {
    std::string in = "OfflinePlayer:";
    in += name;
    u8 md[EVP_MAX_MD_SIZE];
    unsigned mdlen = 0;
    EVP_Digest(in.data(), in.size(), md, &mdlen, EVP_md5(), nullptr);
    md[6] = static_cast<u8>((md[6] & 0x0F) | 0x30);  // version 3
    md[8] = static_cast<u8>((md[8] & 0x3F) | 0x80);  // IETF variant
    return {load_be64(md), load_be64(md + 8)};
}

void random_bytes(u8* out, usize n) {
    if (RAND_bytes(out, static_cast<int>(n)) != 1) std::abort();
}

Uuid random_uuid() {
    u8 b[16];
    random_bytes(b, 16);
    b[6] = static_cast<u8>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<u8>((b[8] & 0x3F) | 0x80);
    return {load_be64(b), load_be64(b + 8)};
}

std::string uuid_to_string(Uuid u) {
    static const char kHex[] = "0123456789abcdef";
    u8 b[16];
    store_be64(b, u.hi);
    store_be64(b + 8, u.lo);
    std::string s;
    s.reserve(36);
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s += '-';
        s += kHex[b[i] >> 4];
        s += kHex[b[i] & 15];
    }
    return s;
}

bool uuid_from_string(std::string_view s, Uuid& out) {
    u8 b[16];
    int nibbles = 0;
    for (char c : s) {
        if (c == '-') continue;
        int v;
        if (c >= '0' && c <= '9')
            v = c - '0';
        else if (c >= 'a' && c <= 'f')
            v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            v = c - 'A' + 10;
        else
            return false;
        if (nibbles >= 32) return false;
        if (nibbles & 1)
            b[nibbles >> 1] = static_cast<u8>(b[nibbles >> 1] | v);
        else
            b[nibbles >> 1] = static_cast<u8>(v << 4);
        ++nibbles;
    }
    if (nibbles != 32) return false;
    out = {load_be64(b), load_be64(b + 8)};
    return true;
}

}  // namespace crypto
