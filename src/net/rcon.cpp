// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/rcon.hpp"

#include <openssl/sha.h>

#include <algorithm>
#include <iterator>

#include "crypto/auth.hpp"

namespace net::rcon {

namespace {
i32 le32(const u8* p) { return static_cast<i32>(load_le<u32>(p)); }
}  // namespace

Read read(std::span<const u8> in, u32 most, Request& out, usize& used) {
    if (in.size() < 4) return Read::kMore;
    // (As it is written: 2147483647 and -1 are more than anybody may send.) Vanilla takes ten bytes, whose type it would have to
    // find in the packet before; of less than an id and a type nothing is made here.
    const u32 size = load_le<u32>(in.data());
    if (size < 8 || size > most) return Read::kBad;
    if (in.size() - 4 < size) return Read::kMore;
    used = 4 + usize{size};
    out.id = le32(in.data() + 4);
    out.type = le32(in.data() + 8);
    out.has_text = size > 8;
    out.text = {};
    if (out.has_text) {
        // PktUtils.stringFromByteArray(b, 12, length): "while (0 != b[i] && i < length - 1) ++i"
        const std::string_view body(reinterpret_cast<const char*>(in.data()) + 12, size - 8 - 1);
        out.text = body.substr(0, body.find('\0'));
    }
    return Read::kPacket;
}

void put(std::string& out, i32 id, i32 type, std::string_view text) {
    u8 head[12];
    store_le<u32>(head, static_cast<u32>(text.size()) + 10);
    store_le<i32>(head + 4, id);
    store_le<i32>(head + 8, type);
    out.append(reinterpret_cast<const char*>(head), sizeof head);
    out.append(text);
    out.append(2, '\0');
}

void put_answer(std::string& out, i32 id, std::string_view text) {
    do {
        usize end = 0;
        for (u32 units = 0; end < text.size();) {
            const u8 lead = static_cast<u8>(text[end]);
            const u32 wide = lead >= 0xF0 ? 2 : 1;
            if (units + wide > kMostInAnswer) break;
            units += wide;
            // (To the next byte that begins a letter.)
            for (++end; end < text.size() && (static_cast<u8>(text[end]) & 0xC0) == 0x80;) ++end;
        }
        put(out, id, kResponseValue, text.substr(0, end));
        text.remove_prefix(end);
    } while (!text.empty());
}

bool same_secret(std::string_view given, std::string_view kept) {
    if (given.empty() || kept.empty()) return false;
    volatile u8 differs = given.size() != kept.size();
    for (usize i = 0, k = 0; i < given.size(); ++i) {
        differs = differs | static_cast<u8>(given[i] ^ kept[k]);
        k = k + 1 == kept.size() ? 0 : k + 1;
    }
    return differs == 0;
}

// (::ffff:0:0/96 is IPv4.)
Uuid network_of(const Uuid& address) { return address.hi == 0 && (address.lo >> 32) == 0xFFFF ? address : Uuid{address.hi, 0}; }

u64 Door::opens_at(const Uuid& address) const {
    const Uuid from = network_of(address);
    for (const Tried& t : tried_)
        if (t.from == from) return std::max(t.opens, shut_until_);
    return shut_until_;
}

void Door::wrong(const Uuid& address, std::string_view given, u64 now) {
    const Uuid from = network_of(address);
    u8 made[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const u8*>(given.data()), given.size(), made);
    const u64 digest = load_be64(made) | 1;
    std::erase_if(tried_, [&](const Tried& t) { return now > t.last && now - t.last > kForgottenNs; });
    auto at = std::find_if(tried_.begin(), tried_.end(), [&](const Tried& t) { return t.from == from; });
    if (at != tried_.end() && std::find(std::begin(at->known), std::end(at->known), digest) != std::end(at->known)) return;
    if (now - second_ >= 1'000'000'000ull) second_ = now, in_second_ = 0;
    if (++in_second_ >= kMostASecond) shut_until_ = second_ + 1'000'000'000ull;
    if (at == tried_.end()) {
        if (tried_.size() >= kMostKept)
            tried_.erase(
                std::min_element(tried_.begin(), tried_.end(), [](const Tried& a, const Tried& b) { return a.last < b.last; }));
        tried_.push_back({from});
        at = tried_.end() - 1;
    }
    std::rotate(std::begin(at->known), std::end(at->known) - 1, std::end(at->known));
    at->known[0] = digest;
    at->last = now;
    if (++at->wrong < kFree) return;
    const u32 doubled = std::min(at->wrong - kFree, 4u);  // (1, 2, 4, 8, 16 seconds)
    at->wrong = std::min(at->wrong, kFree + 4);
    at->opens = now + std::min(kFirstWaitNs << doubled, kLongestWaitNs);
}

void Door::right(const Uuid& address) {
    std::erase_if(tried_, [from = network_of(address)](const Tried& t) { return t.from == from; });
}

}  // namespace net::rcon

namespace net::query {

Question read(std::span<const u8> in) {
    Question q;
    // (Vanilla answers a question of three bytes, with four of whoever asked before; here the ident has to be there.)
    if (in.size() < 7 || in[0] != 0xFE || in[1] != 0xFD) return q;
    std::copy_n(in.data() + 3, 4, q.ident);
    if (in[2] == 9) {
        q.asks = Asks::kChallenge;
    } else if (in[2] == 0 && in.size() >= 11) {  // (without a token: "return 0", which is nobody's)
        q.asks = in.size() == 15 ? Asks::kRules : Asks::kStatus;
        q.token = static_cast<i32>(load_be32(in.data() + 7));
    }
    return q;
}

namespace {

// NetworkDataOutputStream
struct Out {
    std::string bytes;
    void byte(u8 b) { bytes += static_cast<char>(b); }
    void ident(const u8 (&i)[4]) { bytes.append(reinterpret_cast<const char*>(i), sizeof i); }
    // writeString: its bytes and a nought. (One inside it would end it where it stands, and what follows would be another field.)
    void text(std::string_view s) {
        bytes.append(s.substr(0, s.find('\0')));
        bytes += '\0';
    }
    void number(u64 n) { text(std::to_string(n)); }
};

}  // namespace

std::string challenge(const u8 (&ident)[4], i32 token) {
    Out o;
    o.byte(9);
    o.ident(ident);
    o.text(std::to_string(token));
    return std::move(o.bytes);
}

std::string status(const u8 (&ident)[4], const Server& s, usize online) {
    Out o;
    o.byte(0);
    o.ident(ident);
    o.text(s.motd);
    o.text("SMP");
    o.text(s.world);
    o.number(online);
    o.number(s.max_players);
    o.byte(static_cast<u8>(s.port));  // writeShort(Short.reverseBytes): the one number that is little endian
    o.byte(static_cast<u8>(s.port >> 8));
    o.text(s.host_ip);
    return std::move(o.bytes);
}

std::string rules(const u8 (&ident)[4], const Server& s, const std::vector<std::string>& names) {
    Out o;
    o.byte(0);
    o.ident(ident);
    o.text("splitnum");
    o.byte(128);
    o.byte(0);
    o.text("hostname");
    o.text(s.motd);
    o.text("gametype");
    o.text("SMP");
    o.text("game_id");
    o.text("MINECRAFT");
    o.text("version");
    o.text(s.version);
    o.text("plugins");
    o.text(s.plugins);
    o.text("map");
    o.text(s.world);
    o.text("numplayers");
    o.number(names.size());
    o.text("maxplayers");
    o.number(s.max_players);
    o.text("hostport");
    o.number(s.port);
    o.text("hostip");
    o.text(s.host_ip);
    o.byte(0);
    o.byte(1);
    o.text("player_");
    o.byte(0);
    for (const std::string& name : names) {
        if (o.bytes.size() + name.size() + 2 > kMostAnswer) break;
        o.text(name);
    }
    o.byte(0);
    return std::move(o.bytes);
}

Tokens::Tokens() { crypto::random_bytes(secret_, sizeof secret_); }

i32 Tokens::at(const Uuid& address, u16 port, u64 step) const {
    u8 what[sizeof secret_ + 26];
    std::copy_n(secret_, sizeof secret_, what);
    store_be64(what + 32, address.hi);
    store_be64(what + 40, address.lo);
    store_be64(what + 48, step);
    store_be16(what + 56, port);
    u8 made[SHA256_DIGEST_LENGTH];
    SHA256(what, sizeof what, made);
    return static_cast<i32>(load_be32(made) & 0xFFFFFF);  // "nextInt(16777216)"
}

}  // namespace net::query
