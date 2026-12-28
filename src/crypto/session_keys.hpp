// SPDX-License-Identifier: GPL-3.0-or-later
// The keys of a connection that is enciphered (net.minecraft.util.crypto): the server and its client each have a key pair of
// X25519 and show each other the public half; what the two make together is known to nobody else, and every other key is
// derived from it. Pure but for the key pairs themselves. Cold: once a login.
//
//   server -> client   `key`: a salt, the server's name, its public key
//   client -> server   `key`: its public key, and SessionKeys::integrity - which only who has made the same secret can say, and
//                      which is another one if anything of what either was told was changed on the way
//   client -> Mojang -> server   SessionKeys::authentication: that whoever is at the other end of these very keys is who it says
#pragma once

#include <array>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

#include "base/types.hpp"
#include "crypto/cfb8.hpp"

namespace crypto {

// A public key as it is sent and as it is signed: its X.509 SubjectPublicKeyInfo, twelve bytes that say X25519 and the key.
using X25519Public = std::array<u8, 44>;

enum class PublicKeyIs : u8 {
    kX25519,
    kOtherCurve,  // X448: Java's "XDH" is either, so it is read (ByteBufCodecs.X509_XDH_PUBLIC_KEY), and refused when it is used
    kNone,        // "Malformed public XDH key bytes": the packet it is in cannot be read
};
// (Exact, where Java's reader is not: it takes the same key with its lengths spelled at length, or with a NULL among its
// parameters, and goes on with it as it is written here. Nobody's client writes it otherwise: "key.getEncoded()".)
PublicKeyIs read_public_key(std::span<const u8> der, X25519Public& out);

class X25519KeyPair {
  public:
    static std::shared_ptr<const X25519KeyPair> make();
    static std::shared_ptr<const X25519KeyPair> of(std::span<const u8, 32> private_key);
    ~X25519KeyPair();
    X25519KeyPair(const X25519KeyPair&) = delete;
    X25519KeyPair& operator=(const X25519KeyPair&) = delete;

    const X25519Public& public_key() const { return public_; }
    // The secret that this one and the other make. False: the other's is a point of small order, with which every secret is
    // nought ("Point has small order", XECOperations). Any thread, several at once.
    bool agree(const X25519Public& other, std::array<u8, 32>& secret) const;

  private:
    explicit X25519KeyPair(void* pkey);
    void* pkey_;  // EVP_PKEY*
    X25519Public public_;
};

// The server's key pair (SessionKeyExchange.ServerSideFactory): one for every login of a while, and the first that comes later
// than `period_ms` after it was made has it made anew; with a period of nought each has its own. Any thread: a lock, taken once a
// login.
class ServerKeyPair {
  public:
    explicit ServerKeyPair(i64 period_ms) : period_ms_(period_ms) {}
    std::shared_ptr<const X25519KeyPair> at(i64 now_ms);

  private:
    const i64 period_ms_;
    std::mutex mu_;
    std::shared_ptr<const X25519KeyPair> pair_;
    i64 made_ms_ = 0;
};

// What both sides know (SessionCommonInfo) and what each shows the other (PublicPeerInfo).
struct SessionInfo {
    i32 protocol;
    u64 salt;
    bool authenticates;
};
struct SessionPeer {
    std::string_view name;
    const X25519Public& key;
};
inline constexpr std::string_view kServerName = "server";  // ServerLoginPacketListenerImpl.SERVER_NAME

struct SessionKeys {
    StreamKey to_client, to_server;  // "a_to_b" and "b_to_a": the server is A. With their IVs (StreamCryptoUtils.IVGenerator)
    std::array<u8, 32> integrity;    // computeIntegrityDigest
    std::string authentication;      // computeKeysAuthenticationDigest: the "serverId" that Mojang is asked by
};
SessionKeys session_keys(const std::array<u8, 32>& secret, const SessionInfo& info, const SessionPeer& server,
                         const SessionPeer& client);

}  // namespace crypto
