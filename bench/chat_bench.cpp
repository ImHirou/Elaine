// SPDX-License-Identifier: GPL-3.0-or-later
// A line of chat (server/chat_session.hpp): what it costs to tell it to five hundred players - unsigned, which is the same bytes
// for each, and signed, which is other bytes for each - and what it costs to check that its player said it.
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include <memory>
#include <random>
#include <vector>

#include "bench.hpp"

#include "crypto/rsa.hpp"
#include "server/chat_session.hpp"

namespace benchmark {

namespace {

using namespace server;
constexpr u32 kPlayers = 500;

chat::Signature noise(std::mt19937_64& rng) {
    chat::Signature s;
    for (u8& b : s) b = static_cast<u8>(rng());
    return s;
}

// Five hundred who were sent the same lines, or each another one more - so that no two have the same list.
struct Crowd {
    std::mt19937_64 rng{1};
    chat::Relay relay;
    std::vector<chat::Listener> all{kPlayers};
    std::vector<std::unique_ptr<base::ByteBuf>> out;
    std::vector<chat::Signature> seen;  // what whoever speaks has seen: the last twenty
    i32 index = 0;
    static constexpr u8 kName[] = {8, 0, 5, 'S', 't', 'e', 'v', 'e'};

    explicit Crowd(bool each_its_own) {
        for (u32 i = 0; i < kPlayers; ++i) out.push_back(std::make_unique<base::ByteBuf>(1 << 14));
        for (u32 i = 0; i < 200; ++i) say(true);
        for (u32 i = 0; each_its_own && i < kPlayers; ++i) {
            const chat::Signed m = message();
            relay.begin(tail(&m), &m);
            relay.said_by({0, m.session}, chat::Relay::Reach::kSome);
            relay.tell(all[i], i, *out[i], 256);
        }
    }
    chat::Signed message() {
        chat::Signed m;
        m.session = {1, 2}, m.index = index++;
        m.content = "hello there, is anybody at the spawn?";
        m.signature = noise(rng);
        m.seen = seen;
        return m;
    }
    static proto::cb::PlayerChatTail tail(const chat::Signed* m) {
        proto::cb::PlayerChatTail t{{3, 4}, "hello there, is anybody at the spawn?", 5, {}, {0, kName}};
        if (m) t.index = static_cast<u32>(m->index), t.signature = m->signature.data();
        return t;
    }
    void say(bool is_signed) {
        const chat::Signed m = is_signed ? message() : chat::Signed();
        relay.begin(tail(is_signed ? &m : nullptr), is_signed ? &m : nullptr);
        relay.said_by({0, m.session}, chat::Relay::Reach::kEverybody);
        for (u32 i = 0; i < kPlayers; ++i) {
            out[i]->clear();
            relay.tell(all[i], i, *out[i], 256);
        }
        g_sink += out[0]->len;
        if (!is_signed) return;
        // (Everybody says now and then what it has seen: their windows are moved on as they are told.)
        for (chat::Listener& l : all)
            if (l.window.tracked() > chat::kSeen + 64)
                l.window.apply_offset(l.window.tracked() - chat::kSeen, relay.signatures());
        seen.push_back(m.signature);
        if (seen.size() > chat::kSeen) seen.erase(seen.begin());
    }
};

}  // namespace

void chat_benchmarks() {
    if (!selected("chat: an unsigned line to 500") && !selected("chat: a signed line to 500") &&
        !selected("chat: a signed line to 500, a list each") && !selected("chat: a signature checked"))
        return;
    {
        Crowd crowd(false);
        bench("chat: an unsigned line to 500", kPlayers, "M players/s", [&] { crowd.say(false); });
        bench("chat: a signed line to 500", kPlayers, "M players/s", [&] { crowd.say(true); });
    }
    {
        Crowd crowd(true);
        // (Those who have had the same lines since have the same list again: every line goes to one more alone.)
        u32 one = 0;
        bench("chat: a signed line to 500, a list each", kPlayers, "M players/s", [&] {
            const chat::Signed m = crowd.message();
            crowd.relay.begin(Crowd::tail(&m), &m);
            crowd.relay.said_by({0, m.session}, chat::Relay::Reach::kSome);
            crowd.relay.tell(crowd.all[one % kPlayers], one % kPlayers, *crowd.out[0], 256);
            ++one;
            crowd.say(true);
        });
        report("chat: ...how many lists that were", crowd.relay.lists(), "lists");
    }
    EVP_PKEY* const key = EVP_RSA_gen(2048);
    unsigned char* der = nullptr;
    const int n = i2d_PUBKEY(key, &der);
    const auto pub = crypto::RsaPublicKey::parse({der, static_cast<usize>(n)});
    std::mt19937_64 rng(2);
    chat::Signed m;
    m.content = "hello there, is anybody at the spawn?";
    for (u32 i = 0; i < chat::kSeen; ++i) m.seen.push_back(noise(rng));
    const std::vector<u8> payload = m.payload();
    EVP_MD_CTX* const ctx = EVP_MD_CTX_new();
    size_t length = m.signature.size();
    EVP_DigestSignInit(ctx, nullptr, EVP_sha256(), nullptr, key);
    EVP_DigestSign(ctx, m.signature.data(), &length, payload.data(), payload.size());
    bench("chat: a signature checked", 1000, "k lines/s",
          [&] { g_sink += pub->verify(crypto::Digest::kSha256, m.payload(), m.signature); });
    EVP_MD_CTX_free(ctx);
    OPENSSL_free(der);
    EVP_PKEY_free(key);
}

}  // namespace benchmark
