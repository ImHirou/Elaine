// SPDX-License-Identifier: GPL-3.0-or-later
// Somebody else's RSA key: what a player signs its chat with, and what Mojang signs players' keys with (OpenSSL's
// libcrypto). Not hot: one check a line of chat, one or two a login (bench: "chat: a signature checked").
#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace crypto {

enum class Digest : u8 {
    kSha1,    // "SHA1withRSA": MinecraftServicesKeyInfo.signature, of a player's key
    kSha256,  // "SHA256withRSA": ProfilePublicKey.createSignatureValidator, of a message
};

class RsaPublicKey {
  public:
    // X.509 SubjectPublicKeyInfo, as Crypt.byteToPublicKey reads it. Null: it is none, or no key of RSA, or one of less than the
    // 512 bits that Java takes.
    static std::shared_ptr<const RsaPublicKey> parse(std::span<const u8> der);
    ~RsaPublicKey();
    RsaPublicKey(const RsaPublicKey&) = delete;
    RsaPublicKey& operator=(const RsaPublicKey&) = delete;

    // Is `signature` this key's of `message` (PKCS#1 v1.5)? One that is not as long as the key is none. Any thread, several at
    // once.
    bool verify(Digest digest, std::span<const u8> message, std::span<const u8> signature) const;

  private:
    explicit RsaPublicKey(void* pkey) : pkey_(pkey) {}
    void* pkey_;  // EVP_PKEY*
};

// Base64 as java.util.Base64.getDecoder reads it: the standard letters, with its padding or without. False: it is none.
bool base64_decode(std::string_view text, std::vector<u8>& out);

}  // namespace crypto
