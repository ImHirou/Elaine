// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <random>
#include <vector>

#include "cfb8_ref.hpp"
#include "crypto/auth.hpp"
#include "crypto/cfb8.hpp"
#include "crypto/hmac.hpp"

using namespace crypto;

namespace {

std::vector<u8> random_vec(std::mt19937& rng, usize n) {
    std::vector<u8> v(n);
    for (auto& b : v) b = static_cast<u8>(rng());
    return v;
}

StreamKey random_key(std::mt19937& rng) {
    StreamKey k;
    for (u8& b : k.key) b = static_cast<u8>(rng());
    for (u8& b : k.iv) b = static_cast<u8>(rng());
    return k;
}

}  // namespace

TEST(Cfb8, EncryptMatchesOpenSslAcrossChunkings) {
    std::mt19937 rng(42);
    const StreamKey key = random_key(rng);
    const auto plain = random_vec(rng, 10000);

    auto expect = plain;
    Cfb8Ref ref(key, true);
    ref.run(expect.data(), expect.size());

    for (usize chunk : {1u, 3u, 15u, 16u, 17u, 64u, 1000u, 10000u}) {
        Cfb8 c;
        c.init(key);
        auto got = plain;
        for (usize off = 0; off < got.size(); off += chunk) c.encrypt(got.data() + off, std::min(chunk, got.size() - off));
        EXPECT_EQ(got, expect) << "chunk " << chunk;
    }
}

TEST(Cfb8, DecryptMatchesOpenSslAcrossChunkings) {
    std::mt19937 rng(43);
    const StreamKey key = random_key(rng);
    const auto plain = random_vec(rng, 10000);
    auto cipher = plain;
    Cfb8Ref ref(key, true);
    ref.run(cipher.data(), cipher.size());

    for (usize chunk : {1u, 2u, 7u, 15u, 16u, 17u, 23u, 24u, 25u, 31u, 32u, 33u, 100u, 2048u, 10000u}) {
        Cfb8 c;
        c.init(key);
        auto got = cipher;
        for (usize off = 0; off < got.size(); off += chunk) c.decrypt(got.data() + off, std::min(chunk, got.size() - off));
        EXPECT_EQ(got, plain) << "chunk " << chunk;
    }
}

TEST(Cfb8, MixedChunkSizesDecrypt) {
    std::mt19937 rng(44);
    const StreamKey key = random_key(rng);
    const auto plain = random_vec(rng, 50000);
    auto data = plain;
    Cfb8 enc, dec;
    enc.init(key);
    dec.init(key);
    enc.encrypt(data.data(), data.size());
    for (usize off = 0; off < data.size();) {
        const usize n = std::min<usize>(1 + rng() % 70, data.size() - off);
        dec.decrypt(data.data() + off, n);
        off += n;
    }
    EXPECT_EQ(data, plain);
}

// Streams that come and go in every number of lanes, in parts of every length: each goes on where it was, whatever lies beside it
// and whichever lane it is in by then.
TEST(Cfb8, LanesGoOnWhereTheyWere) {
    std::mt19937 rng(46);
    struct Stream {
        std::vector<u8> bytes, expect;
        Cfb8 state;
        usize done = 0;
    };
    constexpr u32 kStreams = 40;
    std::vector<Stream> streams(kStreams);
    for (Stream& s : streams) {
        const StreamKey key = random_key(rng);
        s.state.init(key);
        s.bytes = random_vec(rng, 1 + rng() % 2000);
        s.expect = s.bytes;
        Cfb8Ref ref(key, true);
        ref.run(s.expect.data(), s.expect.size());
    }
    Cfb8Lanes lanes;
    EXPECT_EQ(lanes.run(100), 0u);
    u32 widths = 0, through = 0;
    bool in[kStreams] = {};
    while (through < kStreams) {
        // As many as there are lanes, or fewer; each for all it has left, or a part.
        for (u32 tries = rng() % 12; tries != 0 && !lanes.full(); --tries) {
            const u32 who = rng() % kStreams;
            Stream& s = streams[who];
            const usize left = s.bytes.size() - s.done;
            if (in[who] || left == 0) continue;
            lanes.add(&s.state, s.bytes.data() + s.done, rng() % 2 ? left : 1 + rng() % left, who);
            in[who] = true;
        }
        if (lanes.count() == 0) continue;
        widths |= 1u << lanes.count();
        usize least = ~usize{0};
        for (u32 l = 0; l < lanes.count(); ++l) least = std::min(least, lanes[l].left);
        const usize most = 1 + rng() % 600;
        EXPECT_EQ(lanes.run(most), std::min(least, most));
        for (u32 l = 0; l < lanes.count();) {
            Stream& s = streams[lanes[l].who];
            s.done = static_cast<usize>(lanes[l].at - s.bytes.data());
            if (lanes[l].left != 0 && rng() % 8 != 0) {  // (now and then one is taken out before it is through)
                ++l;
                continue;
            }
            in[lanes[l].who] = false;
            through += s.done == s.bytes.size();
            lanes.drop(l);
        }
    }
    EXPECT_EQ(widths, 0b111111110u);  // (each of the eight was seen)
    for (const Stream& s : streams) EXPECT_EQ(s.bytes, s.expect);
}

// NIST SP 800-38A, F.3.7 (CFB8-AES128): a key, and an IV that is another.
TEST(Cfb8, TheIvIsNotTheKey) {
    StreamKey k;
    k.key = {0x2B, 0x7E, 0x15, 0x16, 0x28, 0xAE, 0xD2, 0xA6, 0xAB, 0xF7, 0x15, 0x88, 0x09, 0xCF, 0x4F, 0x3C};
    for (u8 i = 0; i < 16; ++i) k.iv[i] = i;
    const std::vector<u8> plain = {0x6B, 0xC1, 0xBE, 0xE2, 0x2E, 0x40, 0x9F, 0x96, 0xE9,
                                   0x3D, 0x7E, 0x11, 0x73, 0x93, 0x17, 0x2A, 0xAE, 0x2D};
    const std::vector<u8> cipher = {0x3B, 0x79, 0x42, 0x4C, 0x9C, 0x0D, 0xD4, 0x36, 0xBA,
                                    0xCE, 0x9E, 0x0E, 0xD4, 0x58, 0x6A, 0x4F, 0x32, 0xB9};
    Cfb8 enc, dec;
    enc.init(k);
    dec.init(k);
    auto data = plain;
    enc.encrypt(data.data(), data.size());
    EXPECT_EQ(data, cipher);
    dec.decrypt(data.data(), data.size());
    EXPECT_EQ(data, plain);
}

// RFC 5869, A.1 to A.3: keys that end within a block, one that is three blocks long, and one of no salt and for nothing.
TEST(Hkdf, IsTheStandards) {
    const auto run = [](u8 from, usize ikm, u8 salt_from, usize salt, u8 info_from, usize info, usize length) {
        std::vector<u8> secret(ikm, from);
        std::string s, i;
        if (ikm == 80)
            for (usize n = 0; n < ikm; ++n) secret[n] = static_cast<u8>(n);
        for (usize n = 0; n < salt; ++n) s += static_cast<char>(salt_from + n);
        for (usize n = 0; n < info; ++n) i += static_cast<char>(info_from + n);
        const std::array<u8, 32> extracted = hmac_sha256(s, secret);
        std::vector<u8> out(length);
        hkdf_expand_sha256({reinterpret_cast<const char*>(extracted.data()), extracted.size()}, i, out);
        std::string hex;
        for (const u8 b : out) hex += "0123456789abcdef"[b >> 4], hex += "0123456789abcdef"[b & 15];
        return hex;
    };
    EXPECT_EQ(run(0x0B, 22, 0x00, 13, 0xF0, 10, 42),
              "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
    EXPECT_EQ(run(0x00, 80, 0x60, 80, 0xB0, 80, 82),
              "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c59045a99cac7827271cb41c65e590e09da3275600c2f09b836"
              "7793a9aca3db71cc30c58179ec3e87c14c01d5c1f3434f1d87");
    EXPECT_EQ(run(0x0B, 22, 0, 0, 0, 0, 42),
              "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8");
}

TEST(Auth, OfflineUuid) { EXPECT_EQ(uuid_to_string(offline_uuid("Notch")), "b50ad385-829d-3141-a216-7e7d7539ba7f"); }

TEST(Auth, UuidStrings) {
    Uuid u;
    ASSERT_TRUE(uuid_from_string("069a79f444e94726a5befca90e38aaf5", u));
    EXPECT_EQ(uuid_to_string(u), "069a79f4-44e9-4726-a5be-fca90e38aaf5");
    Uuid v;
    ASSERT_TRUE(uuid_from_string("069a79f4-44e9-4726-a5be-fca90e38aaf5", v));
    EXPECT_EQ(u, v);
    EXPECT_FALSE(uuid_from_string("069a79f4", v));
    EXPECT_FALSE(uuid_from_string("z69a79f444e94726a5befca90e38aaf5", v));
}
