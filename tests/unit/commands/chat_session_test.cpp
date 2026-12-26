// SPDX-License-Identifier: GPL-3.0-or-later
// Secure chat (server/chat_session.hpp, crypto/rsa.hpp, server/login/services_keys.hpp): keys made here, signed here by OpenSSL
// over bytes that are written out by hand from the 26.3 jar's layouts; and what a game keeps for its clients held against the
// jar's own classes, written down plainly (LastSeenMessagesValidator, MessageSignatureCache).
#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "crypto/rsa.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/chat_session.hpp"
#include "server/login/services_keys.hpp"

using namespace proto;
using namespace server;

namespace {

using Bytes = std::vector<u8>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes be32(u32 v) { return {static_cast<u8>(v >> 24), static_cast<u8>(v >> 16), static_cast<u8>(v >> 8), static_cast<u8>(v)}; }
Bytes be64(u64 v) { return be32(static_cast<u32>(v >> 32)) + be32(static_cast<u32>(v)); }
Bytes text(std::string_view s) { return {s.begin(), s.end()}; }

// A private key, and what OpenSSL signs with it.
struct Key {
    EVP_PKEY* key;
    explicit Key(unsigned bits) : key(EVP_RSA_gen(bits)) {}
    ~Key() { EVP_PKEY_free(key); }
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    Bytes der() const {
        unsigned char* p = nullptr;
        const int n = i2d_PUBKEY(key, &p);
        Bytes out(p, p + n);
        OPENSSL_free(p);
        return out;
    }
    Bytes sign(const Bytes& message, const EVP_MD* md) const {
        Bytes out(static_cast<usize>(EVP_PKEY_get_size(key)));
        size_t n = out.size();
        EVP_MD_CTX* ctx = EVP_MD_CTX_new();
        EXPECT_EQ(EVP_DigestSignInit(ctx, nullptr, md, nullptr, key), 1);
        EXPECT_EQ(EVP_DigestSign(ctx, out.data(), &n, message.data(), message.size()), 1);
        EVP_MD_CTX_free(ctx);
        out.resize(n);
        return out;
    }
};
const Key& players() {  // (made once: a tenth of a second)
    static const Key key(2048);
    return key;
}

const Uuid kSteve{0x0102030405060708ull, 0x1112131415161718ull}, kSession{0x2122232425262728ull, 0x3132333435363738ull};
constexpr i64 kNow = 1'800'000'000'000ll;  // (what the clock says, wherever one is asked for)

// chat_session_update as a client sends it, with this key and this signature of Mojang's.
struct Update {
    Bytes key, signature;
    sb::ChatSessionUpdate u;
    Update(Uuid session, i64 expires, Bytes k, Bytes s) : key(std::move(k)), signature(std::move(s)) {
        u.session = session, u.expires_at = expires, u.key = key, u.signature = signature;
    }
};
chat::Session session_of(const Key& key) {
    const Update update(kSession, kNow + 1000, key.der(), Bytes(512, 1));
    return chat::Session(kSteve, update.u, crypto::RsaPublicKey::parse(update.key));
}

chat::Signature noise(std::mt19937_64& rng) {
    chat::Signature s;
    for (u8& b : s) b = static_cast<u8>(rng());
    return s;
}

}  // namespace

// ---------------------------------------------------------------------------- keys

TEST(ChatKeys, ASignatureIsTheKeysOfThoseBytesByThatDigest) {
    const Key other(2048), mojang(4096);
    for (const Key* key : {&players(), &mojang}) {
        const auto pub = crypto::RsaPublicKey::parse(key->der());
        ASSERT_NE(pub, nullptr);
        for (const Bytes& message : {text("hello"), Bytes(6000, 7), Bytes()}) {
            const Bytes sha1 = key->sign(message, EVP_sha1()), sha256 = key->sign(message, EVP_sha256());
            EXPECT_TRUE(pub->verify(crypto::Digest::kSha1, message, sha1));
            EXPECT_TRUE(pub->verify(crypto::Digest::kSha256, message, sha256));
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, sha1));
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha1, message, sha256));
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message + Bytes{0}, sha256));
            for (const usize at : {usize{0}, usize{100}, sha256.size() - 1}) {
                Bytes wrong = sha256;
                wrong[at] ^= 1;
                EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, wrong)) << at;
            }
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, Bytes(sha256.begin(), sha256.end() - 1)));
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, sha256 + Bytes{0}));
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, Bytes(sha256.size(), 0xFF)));  // (more than its modulus)
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, Bytes(sha256.size(), 0)));
            EXPECT_FALSE(pub->verify(crypto::Digest::kSha256, message, {}));
        }
    }
    const auto its = crypto::RsaPublicKey::parse(other.der());
    ASSERT_NE(its, nullptr);
    EXPECT_FALSE(its->verify(crypto::Digest::kSha256, text("hello"), players().sign(text("hello"), EVP_sha256())));
}

TEST(ChatKeys, WhatIsNoRsaKeyIsNone) {
    EXPECT_EQ(crypto::RsaPublicKey::parse({}), nullptr);
    EXPECT_EQ(crypto::RsaPublicKey::parse(Bytes(294, 0)), nullptr);
    const Bytes der = players().der();
    EXPECT_EQ(der.size(), 294u);
    for (const usize n : {usize{1}, usize{20}, der.size() - 1})
        EXPECT_EQ(crypto::RsaPublicKey::parse(std::span(der).first(n)), nullptr) << n;
    EXPECT_EQ(crypto::RsaPublicKey::parse(der + Bytes{0}), nullptr);  // (a byte behind it)
    EVP_PKEY* const ec = EVP_EC_gen("P-256");
    unsigned char* p = nullptr;
    const int n = i2d_PUBKEY(ec, &p);
    EXPECT_EQ(crypto::RsaPublicKey::parse({p, static_cast<usize>(n)}), nullptr);
    OPENSSL_free(p);
    EVP_PKEY_free(ec);
}

TEST(ChatKeys, Base64) {
    Bytes out;
    const auto read = [&](std::string_view s) {
        return crypto::base64_decode(s, out) ? std::string(out.begin(), out.end()) : std::string("-");
    };
    EXPECT_EQ(read(""), "");
    EXPECT_EQ(read("aGk="), "hi");
    EXPECT_EQ(read("aGk"), "hi");
    EXPECT_EQ(read("aGV5"), "hey");
    EXPECT_EQ(read("aA=="), "h");
    EXPECT_EQ(read("+/8A"), std::string("\xFB\xFF\0", 3));
    for (const std::string_view wrong : {"a", "aGk==", "aG k", "aGk=\n", "====", "aA=", "-_8A"})
        EXPECT_EQ(read(wrong), "-") << wrong;
}

// {"playerCertificateKeys": [{"publicKey": ...}]}, as https://api.minecraftservices.com/publickeys answers.
TEST(ChatKeys, MojangsAnswer) {
    const auto entry = [](const Bytes& der) {
        std::string s((der.size() + 2) / 3 * 4 + 1, '\0');
        s.resize(static_cast<usize>(EVP_EncodeBlock(reinterpret_cast<u8*>(s.data()), der.data(), static_cast<int>(der.size()))));
        return "{\"publicKey\":\"" + s + "\"}";
    };
    const Key other(2048);
    const std::string a = entry(players().der()), b = entry(other.der());
    ServicesKeys::Keys keys;
    ASSERT_TRUE(ServicesKeys::parse(
        "{\"profilePropertyKeys\":[" + b + "],\"playerCertificateKeys\":[" + a + "," + b + "],\"authenticationKeys\":[]}", keys));
    ASSERT_EQ(keys.size(), 2u);
    EXPECT_TRUE(keys[0]->verify(crypto::Digest::kSha1, text("x"), players().sign(text("x"), EVP_sha1())));
    EXPECT_TRUE(keys[1]->verify(crypto::Digest::kSha1, text("x"), other.sign(text("x"), EVP_sha1())));
    // A list that is not there is empty; one key that is none, and nothing of the answer counts.
    keys.clear();
    EXPECT_TRUE(ServicesKeys::parse("{\"profilePropertyKeys\":[" + a + "]}", keys));
    EXPECT_TRUE(keys.empty());
    for (const std::string& wrong :
         {std::string(), std::string("no"), std::string("[]"), std::string("{\"playerCertificateKeys\":3}"),
          "{\"playerCertificateKeys\":[" + a + ",{\"publicKey\":\"aGk=\"}]}", "{\"playerCertificateKeys\":[" + a + ",{}]}",
          "{\"playerCertificateKeys\":[" + a + "],\"profilePropertyKeys\":[{\"publicKey\":\"?\"}]}"}) {
        keys.clear();
        EXPECT_FALSE(ServicesKeys::parse(wrong, keys)) << wrong.substr(0, 40);
        EXPECT_TRUE(keys.empty());
    }
}

// RetryableFetch: five minutes times two to the number of failures before, six at the most; and a day.
TEST(ChatKeys, WhenMojangIsAskedAgain) {
    u32 failures = 0;
    for (const u32 minutes : {5u, 10u, 20u, 40u, 80u, 160u, 320u, 320u, 320u})
        EXPECT_EQ(ServicesKeys::minutes_to_the_next(false, failures), minutes);
    EXPECT_EQ(ServicesKeys::minutes_to_the_next(true, failures), 24u * 60);
}

TEST(ChatKeys, NobodyIsAskedWhereNobodyIsToBe) {
    const ServicesKeys keys;
    EXPECT_TRUE(keys.answered());
    bool told = false;
    keys.when_answered([&] { told = true; });
    EXPECT_TRUE(told);  // (nobody waits for what will not come)
    EXPECT_FALSE(keys.any());
    EXPECT_EQ(keys.look(), nullptr);
    Settings s;
    s.online_mode = s.enforce_secure_profile = true;
    EXPECT_FALSE(enforces_secure_profile(s, keys));  // DedicatedServer.enforceSecureProfile: not without Mojang's keys
}

#if !defined(_WIN32)
namespace {

// A server on this machine: the nth connection is answered by `answers[n]`, and what is behind the last as that; "" - it is
// taken, and nothing said.
struct Mojang {
    int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    std::string url;
    std::atomic<u32> asked{0};
    std::vector<std::string> answers;
    std::vector<int> open;
    std::thread thread;

    explicit Mojang(std::vector<std::string> a) : answers(std::move(a)) {
        sockaddr_in at{};
        at.sin_family = AF_INET, at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t n = sizeof at;
        EXPECT_EQ(::bind(listener, reinterpret_cast<sockaddr*>(&at), sizeof at), 0);
        EXPECT_EQ(::listen(listener, 8), 0);
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&at), &n);
        url = "http://127.0.0.1:" + std::to_string(ntohs(at.sin_port));
        thread = std::thread([this] {
            for (int c; (c = ::accept(listener, nullptr, nullptr)) >= 0;) {
                const std::string& answer = answers[std::min<usize>(asked, answers.size() - 1)];
                char request[2048];
                [[maybe_unused]] const auto got = ::recv(c, request, sizeof request, 0);
                if (!answer.empty()) ::send(c, answer.data(), answer.size(), MSG_NOSIGNAL);
                ++asked;
                if (answer.empty())
                    open.push_back(c);
                else
                    ::close(c);
            }
        });
    }
    ~Mojang() {
        ::shutdown(listener, SHUT_RDWR);
        thread.join();
        ::close(listener);
        for (const int c : open) ::close(c);
    }
    static std::string says(const char* status, const std::string& body) {
        return std::string("HTTP/1.1 ") + status + "\r\nContent-Length: " + std::to_string(body.size()) +
               "\r\nConnection: close\r\n\r\n" + body;
    }
};
template <class F>
bool comes(F&& yes) {
    for (u32 i = 0; i < 4000 && !yes(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return yes();
}

}  // namespace

// The first answer is no use, and whoever waited for it goes on without: nothing is enforced. Then the keys come, under players
// who are here already, and it is.
TEST(ChatKeys, TheyComeAtTheSecondAsking) {
    std::string key((players().der().size() + 2) / 3 * 4 + 1, '\0');
    const Bytes der = players().der();
    key.resize(static_cast<usize>(EVP_EncodeBlock(reinterpret_cast<u8*>(key.data()), der.data(), static_cast<int>(der.size()))));
    Mojang mojang({Mojang::says("500 Internal Server Error", "no"),
                   Mojang::says("200 OK", "{\"playerCertificateKeys\":[{\"publicKey\":\"" + key + "\"}]}")});
    Settings s;
    s.online_mode = s.enforce_secure_profile = true;
    std::atomic<u32> told{0};
    ServicesKeys keys;
    keys.open(mojang.url + "/", 100);  // (five of its minutes: half a second)
    keys.when_answered([&] { ++told; });
    ASSERT_TRUE(comes([&] { return told == 1; }));
    EXPECT_TRUE(keys.answered());
    EXPECT_EQ(mojang.asked, 1u);
    EXPECT_FALSE(enforces_secure_profile(s, keys));
    keys.when_answered([&] { ++told; });
    EXPECT_EQ(told, 2u);
    ASSERT_TRUE(comes([&] { return keys.any(); }));
    EXPECT_EQ(mojang.asked, 2u);
    ASSERT_NE(keys.look(), nullptr);
    EXPECT_EQ(keys.look()->size(), 1u);
    EXPECT_TRUE(enforces_secure_profile(s, keys));
    EXPECT_EQ(told, 2u);  // (once each)
}

// A server that takes the question and says nothing: whoever stops does not wait for it, and whoever waited is told nothing.
TEST(ChatKeys, AStopWaitsForNobody) {
    Mojang mojang({""});
    std::atomic<u32> told{0};
    ServicesKeys keys;
    keys.open(mojang.url);
    keys.when_answered([&] { ++told; });
    ASSERT_TRUE(comes([&] { return mojang.asked == 1; }));
    EXPECT_FALSE(keys.answered());
    const auto began = std::chrono::steady_clock::now();
    keys.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - began,
              std::chrono::seconds(5));  // (a second at the most, on a machine that is not busy)
    EXPECT_EQ(told, 0u);
}
#endif  // !_WIN32

// ---------------------------------------------------------------------------- a session, and the chain of what it says

TEST(ChatChain, WhatMojangSignsOfAKey) {
    const Update update(kSession, 0x0A0B0C0D0E0F1011ll, {1, 2, 3}, {9});
    EXPECT_EQ(chat::key_payload(kSteve, update.u),
              (be64(kSteve.hi) + be64(kSteve.lo) + be64(0x0A0B0C0D0E0F1011ull) + Bytes{1, 2, 3}));
}

TEST(ChatChain, WhatAPlayerSigns) {
    chat::Signed m;
    m.sender = kSteve, m.session = kSession, m.index = 258;
    m.sent_ms = 1'700'000'000'999ll, m.salt = -2;
    m.content = "h\xC3\xA9";
    m.seen.resize(2);
    m.seen[0].fill(0xAA), m.seen[1].fill(0xBB);
    // PlayerChatMessage.updateSignature: a 1; the link; the body - its time in whole seconds.
    EXPECT_EQ(m.payload(), (be32(1) + be64(kSteve.hi) + be64(kSteve.lo) + be64(kSession.hi) + be64(kSession.lo) + be32(258) +
                            be64(static_cast<u64>(-2)) + be64(1'700'000'000ull) + be32(3) + Bytes{'h', 0xC3, 0xA9} + be32(2) +
                            Bytes(256, 0xAA) + Bytes(256, 0xBB)));
    EXPECT_FALSE(m.expired(m.sent_ms + 300'000));
    EXPECT_TRUE(m.expired(m.sent_ms + 300'001));
    m.sent_ms = INT64_MIN;
    EXPECT_TRUE(m.expired(kNow));
    m.sent_ms = INT64_MAX;
    EXPECT_FALSE(m.expired(kNow));
}

namespace {

// What a client does: the `index`th message of its session, signed. (The bytes by hand, as above.)
Bytes signed_by(const Key& key, u32 index, std::string_view content, i64 ms, i64 salt = 5, const Bytes& seen = {},
                Uuid session = kSession) {
    return key.sign(be32(1) + be64(kSteve.hi) + be64(kSteve.lo) + be64(session.hi) + be64(session.lo) + be32(index) +
                        be64(static_cast<u64>(salt)) + be64(static_cast<u64>(ms / 1000)) +
                        be32(static_cast<u32>(content.size())) + text(content) + be32(static_cast<u32>(seen.size() / 256)) + seen,
                    EVP_sha256());
}
chat::Signed message(std::string_view content, i64 ms, i64 salt = 5) {
    chat::Signed m;
    m.content = content, m.sent_ms = ms, m.salt = salt;
    return m;
}

}  // namespace

TEST(ChatChain, OneMessageBehindTheOther) {
    using chat::Fault;
    chat::Session s = session_of(players());
    chat::Signed a = message("one", kNow);
    EXPECT_EQ(s.unpack(a, signed_by(players(), 0, "one", kNow).data(), kNow), Fault::kNothing);
    EXPECT_EQ(a.sender, kSteve);
    EXPECT_EQ(a.session, kSession);
    EXPECT_EQ(a.index, 0);
    // Said in the same millisecond, and of what it had seen: "isBefore" is not "is".
    chat::Signed b = message("two", kNow, -9);
    b.seen.resize(3);
    for (u32 i = 0; i < 3; ++i) b.seen[i].fill(static_cast<u8>(i + 1));
    EXPECT_EQ(s.unpack(b, signed_by(players(), 1, "two", kNow, -9, Bytes(256, 1) + Bytes(256, 2) + Bytes(256, 3)).data(), kNow),
              Fault::kNothing);
    EXPECT_EQ(b.index, 1);
    // Without a signature it is told so, and nothing has happened.
    chat::Signed c = message("three", kNow);
    EXPECT_EQ(s.unpack(c, nullptr, kNow), Fault::kMissingKey);
    EXPECT_EQ(s.unpack(c, signed_by(players(), 2, "three", kNow).data(), kNow), Fault::kNothing);
    // The key has expired: neither is its chain broken by that.
    chat::Signed d = message("four", kNow + 1001);
    const Bytes four = signed_by(players(), 3, "four", kNow + 1001);
    EXPECT_EQ(s.unpack(d, four.data(), kNow + 1001), Fault::kExpiredKey);
    EXPECT_EQ(s.unpack(d, four.data(), kNow + 1000), Fault::kNothing);
}

TEST(ChatChain, ALieEndsIt) {
    using chat::Fault;
    const auto after = [](chat::Session& s, u32 index) {  // what is said behind it, as it should be
        chat::Signed m = message("on", kNow + 5000);
        return s.unpack(m, signed_by(players(), index, "on", kNow + 5000).data(), kNow);
    };
    struct Case {
        const char* what;
        Bytes signature;
    };
    const Key other(2048);
    const Case cases[] = {
        {"another text", signed_by(players(), 0, "hallo", kNow)},
        {"another place in the chain", signed_by(players(), 1, "hello", kNow)},
        {"another time", signed_by(players(), 0, "hello", kNow - 1000)},
        {"another salt", signed_by(players(), 0, "hello", kNow, 6)},
        {"something seen", signed_by(players(), 0, "hello", kNow, 5, Bytes(256, 4))},
        {"another session", signed_by(players(), 0, "hello", kNow, 5, {}, kSteve)},
        {"another key", signed_by(other, 0, "hello", kNow)},
        {"noise", Bytes(256, 0x55)},
    };
    for (const Case& c : cases) {
        chat::Session s = session_of(players());
        chat::Signed m = message("hello", kNow);
        EXPECT_EQ(s.unpack(m, c.signature.data(), kNow), Fault::kInvalidSignature) << c.what;
        EXPECT_EQ(after(s, 0), Fault::kChainBroken) << c.what;
    }
    // Before the last one, by however little; and before the first there is the epoch.
    chat::Session s = session_of(players());
    chat::Signed m = message("a", kNow);
    ASSERT_EQ(s.unpack(m, signed_by(players(), 0, "a", kNow).data(), kNow), Fault::kNothing);
    m = message("b", kNow - 1);
    EXPECT_EQ(s.unpack(m, signed_by(players(), 1, "b", kNow - 1).data(), kNow), Fault::kOutOfOrder);
    EXPECT_EQ(after(s, 1), Fault::kChainBroken);
    chat::Session t = session_of(players());
    m = message("a", -1);
    EXPECT_EQ(t.unpack(m, Bytes(256, 0).data(), kNow), Fault::kOutOfOrder);
    chat::Session u = session_of(players());
    u.break_chain();
    EXPECT_EQ(after(u, 0), Fault::kChainBroken);
}

TEST(ChatChain, ASessionAsItIsTold) {
    const Update update(kSession, kNow, Bytes(294, 7), Bytes(512, 9));
    const chat::Session s(kSteve, update.u, nullptr);
    const Bytes told(s.told().begin(), s.told().end());
    EXPECT_EQ(told, (be64(kSession.hi) + be64(kSession.lo) + be64(kNow) + Bytes{0xA6, 0x02} + Bytes(294, 7) + Bytes{0x80, 0x04} +
                     Bytes(512, 9)));
    EXPECT_EQ(chat::session_id(told), kSession);
    EXPECT_EQ(chat::session_id({}), Uuid{});
    // ServerPlayer.getChatSession: none, once its key has expired.
    EXPECT_EQ(chat::session_now(told, kNow).size(), told.size());
    EXPECT_TRUE(chat::session_now(told, kNow + 1).empty());
    EXPECT_TRUE(chat::session_now({}, kNow).empty());
    // The same key under another session's id is the same key (Data.equals); with another time, key or signature it is not.
    EXPECT_TRUE(s.has_key_of(Update(kSteve, kNow, Bytes(294, 7), Bytes(512, 9)).u));
    EXPECT_FALSE(s.has_key_of(Update(kSession, kNow + 1, Bytes(294, 7), Bytes(512, 9)).u));
    EXPECT_FALSE(s.has_key_of(Update(kSession, kNow, Bytes(294, 8), Bytes(512, 9)).u));
    EXPECT_FALSE(s.has_key_of(Update(kSession, kNow, Bytes(294, 7), Bytes(512, 8)).u));
    EXPECT_FALSE(s.has_key_of(Update(kSession, kNow, Bytes(294, 7), Bytes(511, 9)).u));
}

// ---------------------------------------------------------------------------- what a client says it has seen

namespace {

// LastSeenMessagesValidator, as it stands in the jar.
struct PlainWindow {
    struct Entry {
        chat::Signature signature;
        bool pending;
    };
    std::vector<std::optional<Entry>> tracked = std::vector<std::optional<Entry>>(20);
    std::optional<chat::Signature> last;

    void add_pending(const chat::Signature& s) {
        if (last == s) return;
        tracked.push_back(Entry{s, true});
        last = s;
    }
    bool apply_offset(i32 offset) {
        const i32 most = static_cast<i32>(tracked.size()) - 20;
        if (offset < 0 || offset > most) return false;
        tracked.erase(tracked.begin(), tracked.begin() + offset);
        return true;
    }
    static u8 checksum(const std::vector<chat::Signature>& seen) {  // LastSeenMessages.computeChecksum
        i32 sum = 1;
        for (const chat::Signature& s : seen) {
            i32 hash = 1;  // Arrays.hashCode(byte[])
            for (const u8 b : s) hash = java_add(java_mul(31, hash), static_cast<i8>(b));
            sum = java_add(java_mul(31, sum), hash);
        }
        const u8 low = static_cast<u8>(sum);
        return low == 0 ? 1 : low;
    }
    bool apply_update(const sb::LastSeenUpdate& u, std::vector<chat::Signature>& seen) {
        seen.clear();
        if (!apply_offset(static_cast<i32>(u.offset))) return false;
        if (u.acknowledged >> 20) return false;
        for (u32 i = 0; i < 20; ++i) {
            auto& entry = tracked[i];
            if (u.acknowledged >> i & 1) {
                if (!entry) return false;
                entry->pending = false;
                seen.push_back(entry->signature);
            } else {
                if (entry && !entry->pending) return false;
                entry.reset();
            }
        }
        return u.checksum == 0 || u.checksum == checksum(seen);
    }
};

}  // namespace

TEST(ChatWindow, IsVanillas) {
    std::mt19937_64 rng(20261226);
    u32 good = 0, bad = 0;
    for (u32 round = 0; round < 150; ++round) {
        chat::Signatures pool;
        chat::Window window;
        PlainWindow plain;
        std::vector<chat::Signature> said;
        for (u32 step = 0; step < 120; ++step) {
            const u32 what = static_cast<u32>(rng() % 10);
            if (what < 6) {
                // Now and then what came last once more: a whisper to oneself.
                if (said.empty() || rng() % 6) said.push_back(noise(rng));
                const u32 id = pool.hold(said.back());
                window.add_pending(id, pool);
                pool.let_go(id);
                plain.add_pending(said.back());
            } else if (what == 6) {
                const u32 offset = static_cast<u32>(rng() % (plain.tracked.size() - 20 + (rng() % 20 == 0 ? 3 : 1)));
                const bool ok = plain.apply_offset(static_cast<i32>(offset));
                ASSERT_EQ(window.apply_offset(offset, pool), ok);
                if (!ok) break;
            } else {
                // What a client would say - all of its window that is there -, less what it has not shown, and seldom something
                // wrong.
                sb::LastSeenUpdate u;
                u.offset = static_cast<u32>(rng() % 3 ? plain.tracked.size() - 20 : rng() % (plain.tracked.size() - 19));
                PlainWindow then = plain;
                ASSERT_TRUE(then.apply_offset(static_cast<i32>(u.offset)));
                std::vector<chat::Signature> seen, got;
                for (u32 i = 0; i < 20; ++i)
                    if (then.tracked[i] && (!then.tracked[i]->pending || rng() % 8)) {
                        u.acknowledged |= 1u << i;
                        seen.push_back(then.tracked[i]->signature);
                    }
                u.checksum = rng() % 4 ? PlainWindow::checksum(seen) : 0;
                if (rng() % 25 == 0) u.acknowledged ^= 1u << rng() % 24;
                if (rng() % 40 == 0) ++u.checksum;
                if (rng() % 40 == 0) u.offset = rng() % 2 ? 0x80000000u : u.offset + 1;
                const bool ok = plain.apply_update(u, seen);
                chat::SeenIds ids;
                ASSERT_EQ(window.apply_update(u, pool, ids), ok) << round << " " << step;
                ++(ok ? good : bad);
                if (!ok) break;
                for (u32 i = 0; i < ids.n; ++i) got.push_back(pool.bytes(ids.id[i]));
                ASSERT_EQ(got, seen);
            }
            ASSERT_EQ(window.tracked(), plain.tracked.size());
            // Nothing is held that nobody has a use for: what is tracked, and what came last.
            std::set<chat::Signature> held;
            for (const auto& e : plain.tracked)
                if (e) held.insert(e->signature);
            if (plain.last) held.insert(*plain.last);
            ASSERT_EQ(pool.held(), held.size());
        }
        window.clear(pool);
        ASSERT_EQ(pool.held(), 0u);
        ASSERT_EQ(window.tracked(), 20u);
    }
    EXPECT_GT(good, 500u);
    EXPECT_GT(bad, 25u);
}

// ---------------------------------------------------------------------------- a line, and who reads it

namespace {

// MessageSignatureCache, as it stands in the jar: a client's own.
struct PlainCache {
    std::array<std::optional<chat::Signature>, 128> entries{};
    i32 pack(const chat::Signature& s) const {
        for (usize i = 0; i < entries.size(); ++i)
            if (entries[i] == s) return static_cast<i32>(i);
        return -1;
    }
    void push(const std::vector<chat::Signature>& seen, const chat::Signature& s) {
        std::deque<chat::Signature> queue(seen.begin(), seen.end());
        queue.push_back(s);
        const std::set<chat::Signature> fresh(queue.begin(), queue.end());
        for (usize i = 0; !queue.empty() && i < entries.size(); ++i) {
            const std::optional<chat::Signature> entry = entries[i];
            entries[i] = queue.back();
            queue.pop_back();
            if (entry && !fresh.contains(*entry)) queue.push_front(*entry);
        }
    }
};

constexpr u32 kPlayerChat = static_cast<u32>(cb::PlayerChatTail::kId), kDisguised = static_cast<u32>(cb::DisguisedChat::kId);

// The one packet in `out`.
Bytes body_of(const base::ByteBuf& out) {
    std::span<const u8> body;
    u32 used = 0;
    EXPECT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, body, used), FrameStatus::Ok);
    EXPECT_EQ(used, out.len);
    return {body.begin(), body.end()};
}

// A client: what ClientPacketListener.handlePlayerChat does with what it is sent.
struct Reading {
    struct Line {
        u32 id = 0;
        Uuid sender{};
        i32 index = 0;
        std::optional<chat::Signature> signature;
        std::string content;
        i64 sent_ms = 0, salt = 0;
        std::vector<chat::Signature> seen;
        u32 numbers = 0;  // how many of those came as numbers
    };
    chat::Listener listener;
    PlainCache cache;
    PlainWindow window;
    base::ByteBuf out;
    u32 next = 0;

    std::optional<Line> read() {
        if (out.len == 0) return std::nullopt;
        const Bytes body = body_of(out);
        out.clear();
        Reader r(body.data(), body.size());
        Line line;
        line.id = r.varint();
        if (line.id != kPlayerChat) return line;
        EXPECT_EQ(r.varint(), next++);
        line.sender = r.uuid();
        line.index = static_cast<i32>(r.varint());
        const auto one = [&] {
            chat::Signature s{};
            const auto b = r.bytes(256);
            if (b.size() == 256) std::copy(b.begin(), b.end(), s.begin());
            return s;
        };
        if (r.boolean()) line.signature = one();
        line.content = r.utf(256);
        line.sent_ms = static_cast<i64>(r.be64());
        line.salt = static_cast<i64>(r.be64());
        const u32 seen = r.varint();
        EXPECT_LE(seen, 20u);
        for (u32 i = 0; i < seen && r.ok; ++i) {
            const u32 number = r.varint();
            if (number == 0) {
                line.seen.push_back(one());
                EXPECT_EQ(cache.pack(line.seen.back()), -1) << "a signature in full that its client has by number";
                continue;
            }
            EXPECT_LE(number, 128u);
            line.seen.push_back(cache.entries[(number - 1) % 128].value_or(chat::Signature{}));
            ++line.numbers;
        }
        EXPECT_FALSE(r.boolean());         // nothing shown instead
        EXPECT_EQ(r.varint(), 0u);         // PASS_THROUGH
        EXPECT_EQ(r.varint(), 1u);         // the type
        EXPECT_EQ(r.bytes(3).size(), 3u);  // the name, a component that is an empty string
        EXPECT_FALSE(r.boolean());
        EXPECT_TRUE(r.done());
        if (line.signature) {
            cache.push(line.seen, *line.signature);
            window.add_pending(*line.signature);
        }
        return line;
    }
};

const u8 kNoName[] = {8, 0, 0};
cb::PlayerChatTail tail_of(const chat::Signed& m) {
    cb::PlayerChatTail t{m.sender, m.content, m.sent_ms, {}, {0, kNoName}};
    t.index = static_cast<u32>(m.index), t.signature = m.signature.data(), t.salt = m.salt;
    return t;
}
using Reach = chat::Relay::Reach;
// The line is begun in this game, said by who sits in `seat` and has the session it is signed in.
void begin(chat::Relay& game, const chat::Signed& m, u32 seat, Reach reach) {
    game.begin(tail_of(m), &m);
    game.said_by({seat, m.session}, reach);
}

}  // namespace

// Everything there is at once: players that come and go, speak to all and to one, say what they have seen, and change between two
// games, between which what is said crosses as a record. Every client reads what was said, by the numbers it has itself.
TEST(ChatRelay, EveryClientReadsWhatWasSigned) {
    std::mt19937_64 rng(777);
    chat::Relay games[2];
    struct Player {
        std::unique_ptr<Reading> client = std::make_unique<Reading>();
        u32 game = 0;
        Uuid id{}, session{};
        i32 said = 0;
        u32 seat = 0;
    };
    std::vector<Player> players;
    u64 people = 0, numbers = 0, whole = 0, lines = 0;
    const auto join = [&] {
        Player p;
        p.game = static_cast<u32>(rng() % 2);
        ++people;
        p.id = {people, 1}, p.session = {people, 2};
        while (std::ranges::any_of(players, [&](const Player& other) { return other.seat == p.seat; })) ++p.seat;
        players.push_back(std::move(p));
    };
    for (u32 i = 0; i < 10; ++i) join();
    for (u32 step = 0; step < 800; ++step) {
        const u32 what = static_cast<u32>(rng() % 100);
        const usize at = rng() % players.size();
        if (what < 2 && players.size() < 20) {
            join();
        } else if (what < 3 && players.size() > 4) {
            games[players[at].game].forget(players[at].client->listener);
            players.erase(players.begin() + static_cast<std::ptrdiff_t>(at));
        } else if (what < 8) {
            Player& p = players[at];
            const chat::Carried carried = games[p.game].pack(p.client->listener, p.seat);
            games[p.game].forget(p.client->listener);
            p.game ^= 1;
            games[p.game].unpack(carried, p.client->listener);
            for (const chat::Carried::Heard& heard : carried.heard) games[p.game].heard(heard, p.seat);
            p.client->listener.catching_up = false;
        } else {
            Player& p = players[at];
            // It says what it has seen, and then something: what its game makes of that is what goes along.
            PlainWindow& mine = p.client->window;
            sb::LastSeenUpdate u;
            u.offset = static_cast<u32>(mine.tracked.size()) - 20;
            for (u32 i = 0; i < 20; ++i)
                if (mine.tracked[i + u.offset]) u.acknowledged |= 1u << i;
            chat::Signed m;
            ASSERT_TRUE(mine.apply_update(u, m.seen));
            chat::SeenIds ids;
            ASSERT_TRUE(p.client->listener.window.apply_update(u, games[p.game].signatures(), ids));
            ASSERT_EQ(ids.n, m.seen.size());
            for (u32 i = 0; i < ids.n; ++i) ASSERT_EQ(games[p.game].signatures().bytes(ids.id[i]), m.seen[i]);
            m.sender = p.id, m.session = p.session, m.index = p.said++;
            m.sent_ms = kNow + step, m.salt = static_cast<i64>(rng());
            m.content = "line " + std::to_string(step);
            m.signature = noise(rng);
            const auto check = [&](Player& to) {
                const auto line = to.client->read();
                ASSERT_TRUE(line.has_value());
                ASSERT_EQ(line->id, kPlayerChat);
                EXPECT_EQ(line->sender, m.sender);
                EXPECT_EQ(line->index, m.index);
                EXPECT_EQ(line->signature, m.signature);
                EXPECT_EQ(line->content, m.content);
                EXPECT_EQ(line->sent_ms, m.sent_ms);
                EXPECT_EQ(line->salt, m.salt);
                ASSERT_EQ(line->seen, m.seen);
                numbers += line->numbers, whole += line->seen.size() - line->numbers;
                ASSERT_EQ(to.client->listener.window.tracked(), to.client->window.tracked.size());
            };
            ++lines;
            if (what < 85) {
                begin(games[p.game], m, p.seat, Reach::kEverybody);
                const Bytes record(games[p.game].record().begin(), games[p.game].record().end());
                ASSERT_TRUE(games[p.game ^ 1].begin(record));
                games[p.game ^ 1].said_by({p.seat, m.session}, Reach::kEverybody);
                for (Player& to : players) {
                    ASSERT_TRUE(games[to.game].tell(to.client->listener, to.seat, to.client->out, -1));
                    ASSERT_NO_FATAL_FAILURE(check(to));
                }
            } else {  // to one, and back to who says it: the same signature twice where that is the same
                Player& to = players[rng() % players.size()];
                for (Player* one : {&p, &to}) {
                    begin(games[one->game], m, p.seat, Reach::kSome);
                    ASSERT_TRUE(games[one->game].tell(one->client->listener, one->seat, one->client->out, -1));
                    ASSERT_NO_FATAL_FAILURE(check(*one));
                }
            }
        }
    }
    EXPECT_GT(lines, 650u);
    EXPECT_GT(numbers, 20 * whole);  // (nearly all of it: that is what the numbers are for)
    EXPECT_GT(whole, 100u);
    // When everybody has gone, nothing is held but of the last line.
    for (Player& p : players) games[p.game].forget(p.client->listener);
    for (chat::Relay& game : games) {
        EXPECT_EQ(game.lists(), 1u);
        const cb::PlayerChatTail plain{kSteve, "x", 1, {}, {0, kNoName}};
        game.begin(plain, nullptr);
        EXPECT_EQ(game.signatures().held(), 0u);
    }
}

// Players who joined one after the other, a line between: as many lists as players, each the front part of the one before it -
// until the last of them has been sent a hundred and twenty-eight lines, and then one.
TEST(ChatRelay, WhoWasSentTheSameHasTheSameList) {
    std::mt19937_64 rng(3);
    chat::Relay game;
    std::vector<std::unique_ptr<Reading>> all;
    i32 index = 0;
    const auto say = [&] {
        chat::Signed m = message("x", kNow);
        m.sender = kSteve, m.session = kSession, m.index = index++;
        m.signature = noise(rng);
        begin(game, m, 0, Reach::kEverybody);
        for (u32 i = 0; i < all.size(); ++i) {
            ASSERT_TRUE(game.tell(all[i]->listener, i, all[i]->out, -1));
            EXPECT_EQ(all[i]->read()->id, kPlayerChat);
        }
    };
    for (u32 i = 0; i < 50; ++i) {
        all.push_back(std::make_unique<Reading>());
        say();
    }
    EXPECT_EQ(game.lists(), 51u);  // (with the empty one)
    for (u32 i = 0; i < 77; ++i) say();
    EXPECT_EQ(game.lists(), 51u);  // (the first is of 127, the last of 78)
    for (u32 i = 0; i < 50; ++i) say();
    EXPECT_EQ(game.lists(), 2u);
}

// What is not signed is the same for all, is counted, and nobody has to say that it has seen it.
TEST(ChatRelay, WhatIsNotSigned) {
    chat::Relay game;
    Reading a;
    const cb::PlayerChatTail plain{kSteve, "hello", kNow, {}, {0, kNoName}};
    base::ByteBuf whole;
    whole.commit(plain.encode(whole.reserve(plain.bound())));
    for (u8 i = 0; i < 3; ++i) {
        game.begin(plain, nullptr);
        game.said_by({4, {}}, Reach::kEverybody);
        ASSERT_TRUE(game.tell(a.listener, 0, a.out, -1));
        EXPECT_EQ(body_of(a.out), Bytes({static_cast<u8>(kPlayerChat), i}) + Bytes(whole.data, whole.data + whole.len));
        const auto line = a.read();
        ASSERT_TRUE(line);
        EXPECT_FALSE(line->signature);
    }
    EXPECT_EQ(a.listener.window.tracked(), 20u);
    EXPECT_EQ(a.listener.list, 0u);
    EXPECT_EQ(game.signatures().held(), 0u);
}

// A client that says nothing of what it has seen: the 4077th line is the first that makes it more than 4096 with the twenty
// places it began with.
TEST(ChatRelay, WhoNeverSaysWhatItHasSeen) {
    std::mt19937_64 rng(5);
    chat::Relay game;
    Reading a;
    u32 told = 0;
    for (bool goes_on = true; goes_on && told < 5000; ++told) {
        chat::Signed m = message("x", kNow);
        m.index = static_cast<i32>(told);
        m.signature = noise(rng);
        begin(game, m, 0, Reach::kEverybody);
        goes_on = game.tell(a.listener, 0, a.out, -1);
        a.out.clear();
    }
    EXPECT_EQ(told, 4077u);
    EXPECT_EQ(a.listener.window.tracked(), 4097u);
}

namespace {

// What a client thinks of a line (SignedMessageValidator.KeyBased, of a session it was told of): the last one of each player's;
// false: an error, and all of that player's is from then on.
struct PlainChain {
    std::map<Uuid, std::pair<i32, chat::Signature>,
             decltype([](const Uuid& a, const Uuid& b) { return std::tie(a.hi, a.lo) < std::tie(b.hi, b.lo); })>
        last;
    bool takes(const Reading::Line& line) {
        const auto [at, is_new] = last.try_emplace(line.sender, line.index, *line.signature);
        if (is_new || line.index > at->second.first || line.signature == at->second.second) {
            at->second = {line.index, *line.signature};
            return true;
        }
        return false;
    }
};
chat::Signed numbered(std::mt19937_64& rng, i32 index, Uuid sender = kSteve, Uuid session = kSession) {
    chat::Signed m = message("n" + std::to_string(index), kNow);
    m.sender = sender, m.session = session, m.index = index;
    m.signature = noise(rng);
    return m;
}

}  // namespace

// The rule: whatever order lines come in, by which road, twice, to players who come from another game with a list of what they
// missed in any order - no client is told one that is not behind what it was told of that player. And where nothing was overtaken
// everything is signed.
TEST(ChatRelay, NoClientIsToldALineBehindALaterOne) {
    std::mt19937_64 rng(4242);
    u64 signed_ = 0, stripped = 0;
    for (u32 round = 0; round < 60; ++round) {
        const u32 disorder = round % 4;  // 0: none
        chat::Relay games[2];
        struct Reader {
            std::unique_ptr<Reading> client = std::make_unique<Reading>();
            PlainChain chain;
            u32 game = 0;
        };
        std::vector<Reader> readers(12);
        for (Reader& r : readers) r.game = static_cast<u32>(rng() % 2);
        constexpr u32 kSpeakers = 5;
        i32 index[kSpeakers] = {};
        const auto who = [](u32 speaker) { return Uuid{speaker + 1, 7}; };
        const Uuid same{5, 5};  // (every client says that this is its session's id: that is its own business)
        struct Late {
            chat::Signed m;
            u32 speaker;
            Reach reach;
            u32 game;
            u32 to;
        };
        std::vector<Late> on_the_way;
        const auto tell = [&](const Late& line) {
            chat::Relay& game = games[line.game];
            begin(game, line.m, line.speaker, line.reach);
            for (u32 i = 0; i < readers.size(); ++i) {
                Reader& r = readers[i];
                if (r.game != line.game || (line.reach == Reach::kSome && i != line.to)) continue;
                ASSERT_TRUE(game.tell(r.client->listener, i, r.client->out, -1));
                const auto read = r.client->read();
                ASSERT_TRUE(read);
                const bool proven = read->id == kPlayerChat;
                ++(proven ? signed_ : stripped);
                if (proven) {
                    ASSERT_TRUE(r.chain.takes(*read)) << "round " << round;
                }
                if (disorder == 0) {
                    ASSERT_TRUE(proven);
                }
            }
        };
        for (u32 step = 0; step < 300; ++step) {
            const u32 what = static_cast<u32>(rng() % 20);
            if (what == 0) {  // one goes to the other game, and is told what it missed, or did not: any of what was said
                const u32 i = static_cast<u32>(rng() % readers.size());
                Reader& r = readers[i];
                chat::Carried carried = games[r.game].pack(r.client->listener, i);
                games[r.game].forget(r.client->listener);
                r.game ^= 1;
                chat::Relay& game = games[r.game];
                game.unpack(carried, r.client->listener);
                for (const chat::Carried::Heard& heard : carried.heard) game.heard(heard, i);
                if (disorder) {
                    game.catch_up(&carried);
                    for (u32 n = static_cast<u32>(rng() % 6); n > 0 && !on_the_way.empty(); --n) {
                        const Late& line = on_the_way[rng() % on_the_way.size()];
                        const chat::Signed m = rng() % 3 ? line.m : numbered(rng, index[line.speaker]++, who(line.speaker), same);
                        begin(game, m, line.speaker, Reach::kLate);
                        ASSERT_TRUE(game.tell(r.client->listener, i, r.client->out, -1));
                        const auto read = r.client->read();
                        if (read && read->id == kPlayerChat) {
                            ASSERT_TRUE(r.chain.takes(*read)) << "round " << round << ", late";
                        }
                    }
                    game.catch_up(nullptr);
                }
                r.client->listener.catching_up = false;
                continue;
            }
            const u32 speaker = static_cast<u32>(rng() % kSpeakers);
            const chat::Signed m = numbered(rng, index[speaker]++, who(speaker), same);
            const Reach reach = what < 12 ? Reach::kEverybody : Reach::kSome;
            const u32 to = static_cast<u32>(rng() % readers.size());
            for (u32 game = 0; game < 2; ++game) {
                if (reach == Reach::kSome && readers[to].game != game) continue;
                // (A whisper is told where its reader is as it is told: by an errand, or as it is said.)
                const Late line{m, speaker, reach, game, to};
                if (disorder && rng() % 5 < disorder)
                    on_the_way.push_back(line);
                else
                    ASSERT_NO_FATAL_FAILURE(tell(line));
            }
            while (on_the_way.size() > 12 || (!on_the_way.empty() && rng() % 3 == 0)) {
                const usize at = rng() % on_the_way.size();
                const Late line = on_the_way[at];
                if (rng() % 8) on_the_way.erase(on_the_way.begin() + static_cast<std::ptrdiff_t>(at));  // (or it comes once more)
                ASSERT_NO_FATAL_FAILURE(tell(line));
            }
        }
    }
    EXPECT_GT(signed_, 40'000u);
    EXPECT_GT(stripped, 2'000u);
}

// A whisper that was overtaken by another of the same player's is known by that, whoever else said something to that reader in
// between - and it takes the proof off nobody else's lines.
TEST(ChatRelay, AWhisperThatWasOvertaken) {
    std::mt19937_64 rng(9);
    chat::Relay game;
    Reading readers[10];
    const Uuid bob{8, 8};
    const auto proven = [&](u32 reader, const chat::Signed& m, u32 speaker, Reach reach) {
        begin(game, m, speaker, reach);
        EXPECT_TRUE(game.tell(readers[reader].listener, reader, readers[reader].out, -1));
        const auto line = readers[reader].read();
        EXPECT_TRUE(line);
        return line && line->id == kPlayerChat;
    };
    const chat::Signed four = numbered(rng, 4), five = numbered(rng, 5), six = numbered(rng, 6);
    EXPECT_TRUE(proven(1, six, 0, Reach::kSome));                     // Steve to Alice,
    EXPECT_TRUE(proven(1, numbered(rng, 90, bob), 2, Reach::kSome));  // Bob to her,
    EXPECT_FALSE(proven(1, five, 0, Reach::kSome));                   // and what Steve said before
    EXPECT_TRUE(proven(3, five, 0, Reach::kSome));                    // ...which to Carol is news
    EXPECT_TRUE(proven(1, six, 0, Reach::kSome));                     // (the very same again: an echo)
    // To everybody, and late for Alice alone: disguised_chat, the text as a component, the type as it was.
    begin(game, five, 0, Reach::kEverybody);
    for (const u32 reader : {1u, 4u}) EXPECT_TRUE(game.tell(readers[reader].listener, reader, readers[reader].out, -1));
    EXPECT_EQ(body_of(readers[1].out), Bytes({static_cast<u8>(kDisguised), 8, 0, 2, 'n', '5', 1, 8, 0, 0, 0}));
    EXPECT_EQ(readers[4].read()->id, kPlayerChat);
    readers[1].out.clear();
    // Behind what everybody has heard: nobody's, to who has never heard anything too - it may have.
    EXPECT_FALSE(proven(5, four, 0, Reach::kSome));
    // More who were told apart than there is room for: from then on it counts as told to all.
    for (u32 reader = 0; reader < 9; ++reader)
        EXPECT_TRUE(proven(reader, numbered(rng, 10 + static_cast<i32>(reader)), 0, Reach::kSome));
    EXPECT_FALSE(proven(9, numbered(rng, 9), 0, Reach::kSome));
    EXPECT_TRUE(proven(9, numbered(rng, 30), 0, Reach::kSome));
}

// A session's id is its client's to choose. Another's, with an index far ahead, is no reason to doubt who has it.
TEST(ChatRelay, AnothersSessionIdIsNobodysBusiness) {
    std::mt19937_64 rng(10);
    chat::Relay game;
    Reading a;
    const Uuid mallory{6, 6};
    for (const auto& [m, seat] :
         {std::pair{numbered(rng, 11), 0u}, std::pair{numbered(rng, 300, mallory), 1u}, std::pair{numbered(rng, 12), 0u}}) {
        begin(game, m, seat, Reach::kEverybody);
        EXPECT_TRUE(game.tell(a.listener, 5, a.out, -1));
        EXPECT_EQ(a.read()->id, kPlayerChat);
    }
    // ...nor where she sat before.
    begin(game, numbered(rng, 0), 1, Reach::kEverybody);
    EXPECT_TRUE(game.tell(a.listener, 5, a.out, -1));
    EXPECT_EQ(a.read()->id, kPlayerChat);
}

// What a client was told of who speaks decides what it may be told: signed only in the session it knows of, while its key is
// good; and without a signature only of who has none - to a client that knows of a session such a line breaks the chain as a
// wrong one does.
TEST(ChatRelay, WhoseSessionItsReadersKnow) {
    std::mt19937_64 rng(12);
    chat::Relay game;
    Reading a;
    const auto told = [&](const chat::Signed* m, const chat::Speaker& by) {
        const cb::PlayerChatTail plain{kSteve, "hi", kNow, {}, {0, kNoName}};
        game.begin(m ? tail_of(*m) : plain, m);
        game.said_by(by, Reach::kEverybody);
        EXPECT_TRUE(game.tell(a.listener, 0, a.out, -1));
        return a.read()->id;
    };
    const chat::Signed m = numbered(rng, 0);
    EXPECT_EQ(told(&m, {3, kSession}), kPlayerChat);
    EXPECT_EQ(told(&m, {3, {1, 1}}), kDisguised);          // it has another by now
    EXPECT_EQ(told(&m, {3, {}}), kDisguised);              // it has none
    EXPECT_EQ(told(&m, {3, kSession, true}), kDisguised);  // its key has run out: who came since was told of none
    EXPECT_EQ(told(&m, {}), kDisguised);                   // it has left
    EXPECT_EQ(told(nullptr, {3, {}}), kPlayerChat);
    EXPECT_EQ(told(nullptr, {3, kSession}), kDisguised);  // said before it showed its key
    EXPECT_EQ(told(nullptr, {}), kDisguised);
    // Nobody has said whose it is: nobody's.
    game.begin(tail_of(m), &m);
    EXPECT_TRUE(game.tell(a.listener, 0, a.out, -1));
    EXPECT_EQ(a.read()->id, kDisguised);
}

// Who comes from another game brings how far it has heard whom, and is told what it missed against that: what it has heard is
// left out, what is older is nobody's, and until that is done it is told nothing signed besides.
TEST(ChatRelay, WhoCatchesUp) {
    std::mt19937_64 rng(13);
    chat::Relay from, to;
    Reading a;
    const chat::Signed five = numbered(rng, 5), six = numbered(rng, 6), seven = numbered(rng, 7), eight = numbered(rng, 8);
    begin(from, six, 0, Reach::kEverybody);
    EXPECT_TRUE(from.tell(a.listener, 4, a.out, -1));
    EXPECT_EQ(a.read()->id, kPlayerChat);
    chat::Carried carried = from.pack(a.listener, 4);
    ASSERT_EQ(carried.heard.size(), 1u);
    EXPECT_EQ(carried.heard[0].index, 6);
    from.forget(a.listener);
    begin(to, seven, 0, Reach::kEverybody);  // (it hears that later)
    to.unpack(carried, a.listener);
    const auto told = [&](const chat::Signed& m, Reach reach) -> u32 {
        begin(to, m, 0, reach);
        EXPECT_TRUE(to.tell(a.listener, 4, a.out, -1));
        const auto line = a.read();
        return line ? line->id : 0;
    };
    EXPECT_EQ(told(eight, Reach::kEverybody), kDisguised);
    to.catch_up(&carried);
    EXPECT_EQ(told(five, Reach::kLate), kDisguised);
    EXPECT_EQ(told(six, Reach::kLate), 0u);
    EXPECT_EQ(told(seven, Reach::kLate), kPlayerChat);
    EXPECT_EQ(told(seven, Reach::kLate), 0u);
    to.catch_up(nullptr);
    a.listener.catching_up = false;
    EXPECT_EQ(told(numbered(rng, 9), Reach::kEverybody), kPlayerChat);
}

TEST(ChatRelay, ARecordThatIsNone) {
    std::mt19937_64 rng(11);
    chat::Relay game, other;
    chat::Signed m = message("hello", kNow);
    m.sender = kSteve, m.session = kSession;
    m.signature = noise(rng);
    m.seen = {noise(rng), noise(rng)};
    game.begin(tail_of(m), &m);
    const Bytes record(game.record().begin(), game.record().end());
    ASSERT_TRUE(other.begin(record));
    EXPECT_EQ(other.sender(), kSteve);
    EXPECT_EQ(other.session(), kSession);
    EXPECT_EQ(Bytes(other.record().begin(), other.record().end()), record);
    for (usize n = 0; n < record.size(); n += n < 60 ? 1 : 37) EXPECT_FALSE(other.begin(std::span(record).first(n))) << n;
    Reading a;
    other.said_by({0, kSession}, Reach::kEverybody);
    EXPECT_TRUE(other.tell(a.listener, 0, a.out, -1));  // (nothing)
    EXPECT_EQ(a.out.len, 0u);
}
