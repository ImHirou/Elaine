// SPDX-License-Identifier: GPL-3.0-or-later
#include "crypto/session_keys.hpp"

#include <openssl/err.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "crypto/hmac.hpp"

namespace crypto {

namespace {

// SEQUENCE { SEQUENCE { OID 1.3.101.110 (X25519), or .111 (X448) }, BIT STRING { the key } } (RFC 8410)
constexpr u8 kX25519Head[] = {0x30, 0x2A, 0x30, 0x05, 0x06, 0x03, 0x2B, 0x65, 0x6E, 0x03, 0x21, 0x00};
constexpr u8 kX448Head[] = {0x30, 0x42, 0x30, 0x05, 0x06, 0x03, 0x2B, 0x65, 0x6F, 0x03, 0x39, 0x00};
constexpr usize kX25519Bytes = 32, kX448Bytes = 56;
static_assert(sizeof kX25519Head + kX25519Bytes == std::tuple_size_v<X25519Public>);

bool begins(std::span<const u8> der, std::span<const u8> head, usize key) {
    return der.size() == head.size() + key && std::memcmp(der.data(), head.data(), head.size()) == 0;
}

// What is hashed or signed, piece by piece.
struct Pieces {
    std::string bytes;
    Pieces& add(std::string_view s) { return bytes += s, *this; }
    Pieces& add(std::span<const u8> s) { return add({reinterpret_cast<const char*>(s.data()), s.size()}); }
    Pieces& byte(u8 b) { return bytes += static_cast<char>(b), *this; }
    Pieces& be32(u32 v) {
        u8 b[4];
        store_be32(b, v);
        return add(std::span<const u8>(b));
    }
    Pieces& be64(u64 v) {
        u8 b[8];
        store_be64(b, v);
        return add(std::span<const u8>(b));
    }
    std::span<const u8> span() const { return {reinterpret_cast<const u8*>(bytes.data()), bytes.size()}; }
};
constexpr u8 kSeparator = 43;  // SessionKeys.DIGEST_SEPARATOR

std::string_view text(const std::array<u8, 32>& key) { return {reinterpret_cast<const char*>(key.data()), key.size()}; }

// Base32 with the digits of base 16 and on, "0" to "V" (commons-codec's Base32, setHexEncodeTable(true)): of whole groups of
// five bytes, which have no padding.
std::string base32_hex(std::span<const u8> in) {
    DCHECK(in.size() % 5 == 0);
    std::string out;
    u32 bits = 0, held = 0;
    for (const u8 b : in) {
        bits = bits << 8 | b;
        for (held += 8; held >= 5;) {
            held -= 5;
            out += "0123456789ABCDEFGHIJKLMNOPQRSTUV"[bits >> held & 31];
        }
    }
    return out;
}

// java.util.Random, as far as StreamCryptoUtils.IVGenerator asks it: "new Random(Arrays.hashCode(seed))", then nextBytes.
class IvGenerator {
  public:
    explicit IvGenerator(std::span<const u8> seed) {
        i32 hash = 1;
        for (const u8 b : seed) hash = java_add(java_mul(hash, 31), static_cast<i8>(b));
        state_ = (static_cast<u64>(static_cast<i64>(hash)) ^ 0x5DEECE66D) & kMask;
    }
    void next(std::array<u8, 16>& iv) {
        for (usize i = 0; i < iv.size(); i += 4) {
            state_ = (state_ * 0x5DEECE66D + 0xB) & kMask;
            store_le<u32>(iv.data() + i, static_cast<u32>(state_ >> 16));
        }
    }

  private:
    static constexpr u64 kMask = (u64{1} << 48) - 1;
    u64 state_;
};

}  // namespace

PublicKeyIs read_public_key(std::span<const u8> der, X25519Public& out) {
    if (begins(der, kX448Head, kX448Bytes)) return PublicKeyIs::kOtherCurve;
    if (!begins(der, kX25519Head, kX25519Bytes)) return PublicKeyIs::kNone;
    std::copy(der.begin(), der.end(), out.begin());
    return PublicKeyIs::kX25519;
}

X25519KeyPair::X25519KeyPair(void* pkey) : pkey_(pkey) {
    if (!pkey) std::abort();
    std::copy(std::begin(kX25519Head), std::end(kX25519Head), public_.begin());
    size_t n = kX25519Bytes;
    if (EVP_PKEY_get_raw_public_key(static_cast<EVP_PKEY*>(pkey), public_.data() + sizeof kX25519Head, &n) != 1 ||
        n != kX25519Bytes)
        std::abort();
}

X25519KeyPair::~X25519KeyPair() { EVP_PKEY_free(static_cast<EVP_PKEY*>(pkey_)); }

std::shared_ptr<const X25519KeyPair> X25519KeyPair::make() {
    return std::shared_ptr<const X25519KeyPair>(new X25519KeyPair(EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519")));
}

std::shared_ptr<const X25519KeyPair> X25519KeyPair::of(std::span<const u8, 32> private_key) {
    return std::shared_ptr<const X25519KeyPair>(
        new X25519KeyPair(EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, private_key.data(), private_key.size())));
}

bool X25519KeyPair::agree(const X25519Public& other, std::array<u8, 32>& secret) const {
    EVP_PKEY* const peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, other.data() + sizeof kX25519Head, kX25519Bytes);
    EVP_PKEY_CTX* const ctx = EVP_PKEY_CTX_new(static_cast<EVP_PKEY*>(pkey_), nullptr);
    size_t n = secret.size();
    const bool ok = peer && ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, peer) == 1 &&
                    EVP_PKEY_derive(ctx, secret.data(), &n) == 1 && n == secret.size();
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(peer);
    if (!ok) {
        ERR_clear_error();  // (what it did not like is this thread's to keep until somebody asks: nobody does)
        return false;
    }
    // (OpenSSL refuses a secret of noughts too. That it does is not left to it.)
    u8 any = 0;
    for (const u8 b : secret) any |= b;
    return any != 0;
}

std::shared_ptr<const X25519KeyPair> ServerKeyPair::at(i64 now_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    // "if ((currentTime - this.lastRekeyTimeMs) <= this.minRekeyTimeMs)" it stays; and of a period of nought always anew.
    if (!pair_ || period_ms_ == 0 || now_ms - made_ms_ > period_ms_) {
        pair_ = X25519KeyPair::make();
        made_ms_ = now_ms;
    }
    return pair_;
}

SessionKeys session_keys(const std::array<u8, 32>& secret, const SessionInfo& info, const SessionPeer& server,
                         const SessionPeer& client) {
    // SessionKeyExchange.createSessionKeys: HKDF-SHA256. Its salt is the server's, and SessionKeyExchange.SALT behind it.
    const Pieces salt = Pieces().be64(info.salt).be64(0x2C57D311D9DAF287).be64(0x73382F892C0A48FC).be64(0x5E4AC355533C9A90);
    const std::array<u8, 32> extracted = hmac_sha256(salt.bytes, secret);
    std::string who = "a=";
    who.append(server.name).append(";b=").append(client.name);                   // authParams
    const std::string how = who + ";protocol=" + std::to_string(info.protocol);  // connectionParams

    SessionKeys keys;
    hkdf_expand_sha256(text(extracted), "a_to_b;" + how, keys.to_client.key);
    hkdf_expand_sha256(text(extracted), "b_to_a;" + how, keys.to_server.key);
    std::array<u8, 32> authenticate, verify;
    hkdf_expand_sha256(text(extracted), "authenticate;" + who, authenticate);
    hkdf_expand_sha256(text(extracted), "verify;" + who, verify);

    const Pieces both = Pieces().add(server.key).byte(kSeparator).add(client.key);
    const std::array<u8, 32> said = hmac_sha256(text(authenticate), both.span());
    keys.authentication = base32_hex(std::span(said).first(25));

    Pieces all;  // SessionCommonInfo.addToDigest, then PublicPeerInfo.addToDigest of each
    all.be32(static_cast<u32>(info.protocol)).byte(kSeparator).be64(info.salt).byte(kSeparator).byte(info.authenticates ? 1 : 2);
    for (const SessionPeer* const peer : {&server, &client}) all.byte(kSeparator).add(peer->name).byte(kSeparator).add(peer->key);
    keys.integrity = hmac_sha256(text(verify), all.span());

    IvGenerator ivs(keys.integrity);  // generatePair: "serverToClient", then "clientToServer"
    ivs.next(keys.to_client.iv);
    ivs.next(keys.to_server.iv);
    return keys;
}

}  // namespace crypto
