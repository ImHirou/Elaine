// SPDX-License-Identifier: GPL-3.0-or-later
#include "crypto/rsa.hpp"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include <cstring>

namespace crypto {

namespace {

// The DigestInfo of PKCS#1 v1.5 in front of the hash itself (RFC 8017, 9.2, note 1).
constexpr u8 kSha1Info[] = {0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2B, 0x0E, 0x03, 0x02, 0x1A, 0x05, 0x00, 0x04, 0x14};
constexpr u8 kSha256Info[] = {0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                              0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
constexpr usize kMostKeyBytes = 2048;  // (OPENSSL_RSA_MAX_MODULUS_BITS: OpenSSL takes none that is longer)

}  // namespace

std::shared_ptr<const RsaPublicKey> RsaPublicKey::parse(std::span<const u8> der) {
    const u8* p = der.data();
    EVP_PKEY* key = der.empty() ? nullptr : d2i_PUBKEY(nullptr, &p, static_cast<long>(der.size()));
    ERR_clear_error();  // (what it did not like is this thread's to keep until somebody asks: nobody does)
    if (!key) return nullptr;
    if (p != der.data() + der.size() || EVP_PKEY_get_base_id(key) != EVP_PKEY_RSA || EVP_PKEY_get_bits(key) < 512) {
        EVP_PKEY_free(key);
        return nullptr;
    }
    return std::shared_ptr<const RsaPublicKey>(new RsaPublicKey(key));
}

RsaPublicKey::~RsaPublicKey() { EVP_PKEY_free(static_cast<EVP_PKEY*>(pkey_)); }

// What the signature holds is taken out of it and held against what it is to be. (EVP_DigestVerify does the same, a little
// quicker - but a system's policy may forbid it to have anything to do with SHA-1 in a signature, as Red Hat's does, and Mojang
// signs players' keys so.)
bool RsaPublicKey::verify(Digest digest, std::span<const u8> message, std::span<const u8> signature) const {
    EVP_PKEY* const key = static_cast<EVP_PKEY*>(pkey_);
    if (signature.size() != static_cast<usize>(EVP_PKEY_get_size(key)) || signature.size() > kMostKeyBytes) return false;
    const bool sha1 = digest == Digest::kSha1;
    const std::span<const u8> info = sha1 ? std::span<const u8>(kSha1Info) : std::span<const u8>(kSha256Info);
    u8 want[sizeof kSha256Info + EVP_MAX_MD_SIZE];
    std::memcpy(want, info.data(), info.size());
    unsigned hash = 0;
    if (EVP_Digest(message.data(), message.size(), want + info.size(), &hash, sha1 ? EVP_sha1() : EVP_sha256(), nullptr) != 1)
        return false;

    u8 got[kMostKeyBytes];
    size_t n = sizeof got;
    EVP_PKEY_CTX* const ctx = EVP_PKEY_CTX_new(key, nullptr);
    const bool opened = ctx && EVP_PKEY_verify_recover_init(ctx) > 0 &&
                        EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_PADDING) > 0 &&
                        EVP_PKEY_verify_recover(ctx, got, &n, signature.data(), signature.size()) > 0;
    EVP_PKEY_CTX_free(ctx);
    if (!opened) {
        ERR_clear_error();
        return false;
    }
    return n == info.size() + hash && std::memcmp(got, want, n) == 0;
}

bool base64_decode(std::string_view text, std::vector<u8>& out) {
    out.clear();
    usize n = text.size();
    for (u32 pad = 0; pad < 2 && n > 0 && text[n - 1] == '='; ++pad) --n;
    if (n != text.size() && text.size() % 4 != 0) return false;
    if (n % 4 == 1) return false;
    out.reserve(n / 4 * 3 + 2);
    u32 bits = 0, held = 0;
    for (usize i = 0; i < n; ++i) {
        const char c = text[i];
        const int v = c >= 'A' && c <= 'Z'   ? c - 'A'
                      : c >= 'a' && c <= 'z' ? c - 'a' + 26
                      : c >= '0' && c <= '9' ? c - '0' + 52
                      : c == '+'             ? 62
                      : c == '/'             ? 63
                                             : -1;
        if (v < 0) return false;
        bits = bits << 6 | static_cast<u32>(v);
        held += 6;
        if (held < 8) continue;
        held -= 8;
        out.push_back(static_cast<u8>(bits >> held));
    }
    return true;
}

}  // namespace crypto
