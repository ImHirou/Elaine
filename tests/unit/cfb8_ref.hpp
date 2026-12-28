// SPDX-License-Identifier: GPL-3.0-or-later
// OpenSSL's AES-128-CFB8: what crypto::Cfb8 is held to, and the other end of a connection that is enciphered.
#pragma once

#include <gtest/gtest.h>

#include <openssl/evp.h>

#include <cstring>
#include <vector>

#include "base/types.hpp"
#include "crypto/cfb8.hpp"

struct Cfb8Ref {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    Cfb8Ref(const crypto::StreamKey& with, bool encrypt) {
        EVP_CipherInit_ex(ctx, EVP_aes_128_cfb8(), nullptr, with.key.data(), with.iv.data(), encrypt ? 1 : 0);
    }
    Cfb8Ref(const Cfb8Ref&) = delete;
    Cfb8Ref& operator=(const Cfb8Ref&) = delete;
    ~Cfb8Ref() { EVP_CIPHER_CTX_free(ctx); }
    void run(u8* data, usize n) {
        std::vector<u8> out(n + 32);
        int len = 0;
        EVP_CipherUpdate(ctx, out.data(), &len, data, static_cast<int>(n));
        ASSERT_EQ(static_cast<usize>(len), n);
        copy_bytes(data, out.data(), n);
    }
};
