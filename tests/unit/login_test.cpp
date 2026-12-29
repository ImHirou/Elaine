// SPDX-License-Identifier: GPL-3.0-or-later
// The login: the keys of a connection (crypto/session_keys.hpp), the packets of the login state as they are on the wire, and what
// a client says behind the host of its handshake (server/login/intent.hpp). What the keys are held to was said by the jar of 26.4
// itself: SessionKeyExchange of two fixed key pairs, printed once by a program of a few lines and written down here.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "crypto/hmac.hpp"
#include "crypto/session_keys.hpp"
#include "proto/packets.hpp"
#include "server/login/intent.hpp"
#include "server/login/session_auth.hpp"

using namespace crypto;

namespace {

std::string hex(std::span<const u8> b) {
    std::string out;
    for (const u8 v : b) out += "0123456789abcdef"[v >> 4], out += "0123456789abcdef"[v & 15];
    return out;
}

std::vector<u8> unhex(std::string_view s) {
    std::vector<u8> out;
    for (usize i = 0; i + 1 < s.size(); i += 2)
        out.push_back(static_cast<u8>(std::stoi(std::string(s.substr(i, 2)), nullptr, 16)));
    return out;
}

// The private key of the bytes `from`, `from` + 1, ...
std::shared_ptr<const X25519KeyPair> pair_from(u8 from) {
    std::array<u8, 32> k;
    for (u8& b : k) b = from++;
    return X25519KeyPair::of(k);
}

const std::string kHead = "302a300506032b656e032100";  // (X.509: this is X25519)

X25519Public shown(std::string_view key) {
    X25519Public out{};
    EXPECT_EQ(read_public_key(unhex(kHead + std::string(key)), out), PublicKeyIs::kX25519) << key;
    return out;
}

template <class P>
std::string wire(const P& p) {
    std::vector<u8> out(p.bound() + 64);  // (as much as a ByteBuf keeps behind what was asked for: writers store wide)
    out.resize(static_cast<usize>(p.encode(out.data()) - out.data()));
    return hex(out);
}

}  // namespace

// ---------------------------------------------------------------------------- the keys

// RFC 7748, 5.2 (in the second the highest bit is set, and does not count), and the second key pair of 6.1.
TEST(SessionKeys, X25519IsTheStandards) {
    const auto times = [](std::string_view k, std::string_view u) {
        std::array<u8, 32> private_key, secret{};
        const std::vector<u8> bytes = unhex(k);
        std::copy_n(bytes.begin(), 32, private_key.begin());
        EXPECT_TRUE(X25519KeyPair::of(private_key)->agree(shown(u), secret));
        return hex(secret);
    };
    EXPECT_EQ(times("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
                    "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c"),
              "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    EXPECT_EQ(times("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
                    "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493"),
              "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");
    std::array<u8, 32> bob;
    std::ranges::copy(unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb"), bob.begin());
    EXPECT_EQ(hex(X25519KeyPair::of(bob)->public_key()),
              kHead + "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
}

TEST(SessionKeys, AreVanillas) {
    const auto server = pair_from(1), client = pair_from(101);
    EXPECT_EQ(hex(server->public_key()), kHead + "07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c");
    EXPECT_EQ(hex(client->public_key()), kHead + "5714769d116bf76436ae74bc793d2c30ad1903c59ac5273805c7e2698b410c36");
    const struct {
        SessionInfo info;
        std::string_view name, to_client, client_iv, to_server, server_iv, authentication, integrity;
    } said[] = {
        {{778, 0x0123456789ABCDEF, true},
         "Notch",
         "b3b984fe345f511004d02cacfc9f7aa6",
         "08f825fe75695db6fdab5d49eca1ef2d",
         "a1c6bd303ef71553834f231191b43974",
         "33be96a9fb2efa93812d46606c8ab9dd",
         "3VQBPQSI2UGL345J0TUC1867R82K2RU9VE482ES5",
         "ae7bcaf1587d74a48b740292bc4c8f5bdd5fc4d39c2c2fe86d9708d6c51c6486"},
        {{778, static_cast<u64>(-2), false},
         "jeb_",
         "e59ce66f0203e2a485d4919433f11935",
         "1cd01be6868ebbf4ed67f3fda2d8676c",
         "459cbb8da16d3238624a80c7bb3ae83c",
         "60c62590965dc82b39380f1221a25b35",
         "Q6P4G0T2B85UGFIHOULO7CGTELL3HC4SBDKREV22",
         "b7a3c6651a6926be0c789938c6714859d427a5bf6023b2e1a000d34159f4bb08"},
    };
    for (const auto& want : said) {
        // Each side by its own private key and what the other has shown it: they come to the same.
        for (const bool servers : {true, false}) {
            std::array<u8, 32> secret;
            ASSERT_TRUE((servers ? server : client)->agree((servers ? client : server)->public_key(), secret));
            const SessionKeys k =
                session_keys(secret, want.info, {kServerName, server->public_key()}, {want.name, client->public_key()});
            EXPECT_EQ(hex(k.to_client.key), want.to_client);
            EXPECT_EQ(hex(k.to_client.iv), want.client_iv);
            EXPECT_EQ(hex(k.to_server.key), want.to_server);
            EXPECT_EQ(hex(k.to_server.iv), want.server_iv);
            EXPECT_EQ(k.authentication, want.authentication);
            EXPECT_EQ(hex(k.integrity), want.integrity);
        }
    }
}

// Whatever either was told and the other did not say makes another signature: that is what it is for.
TEST(SessionKeys, WhatIsChangedOnTheWayIsSeen) {
    const auto server = pair_from(1), client = pair_from(101);
    std::array<u8, 32> secret;
    ASSERT_TRUE(server->agree(client->public_key(), secret));
    const SessionInfo info{778, 5, true};
    const SessionPeer a{kServerName, server->public_key()}, b{"Notch", client->public_key()};
    const SessionKeys good = session_keys(secret, info, a, b);
    EXPECT_EQ(session_keys(secret, info, a, b).integrity, good.integrity);
    std::array<u8, 32> other = secret;
    other[31] ^= 1;
    for (const SessionKeys& k :
         {session_keys(secret, {779, 5, true}, a, b), session_keys(secret, {778, 6, true}, a, b),
          session_keys(secret, {778, 5, false}, a, b), session_keys(secret, info, {"servex", server->public_key()}, b),
          session_keys(secret, info, a, {"Notcg", client->public_key()}),
          session_keys(secret, info, {kServerName, client->public_key()}, b), session_keys(other, info, a, b)})
        EXPECT_NE(k.integrity, good.integrity);
}

// What the jar's own codec and KeyAgreement said of each (ByteBufCodecs.X509_XDH_PUBLIC_KEY, SessionKeyExchange).
TEST(SessionKeys, AKeyIsReadAsJavaReadsIt) {
    const std::string key = "5714769d116bf76436ae74bc793d2c30ad1903c59ac5273805c7e2698b410c36";
    X25519Public out{};
    const auto is = [&](const std::string& der) { return read_public_key(unhex(der), out); };
    EXPECT_EQ(is(kHead + key), PublicKeyIs::kX25519);
    EXPECT_EQ(hex(out), kHead + key);
    EXPECT_EQ(is("3042300506032b656f033900" + std::string(112, '7')), PublicKeyIs::kOtherCurve);
    for (const std::string& none : {std::string(), std::string("00"), kHead, kHead + key + "00", kHead + key.substr(2),
                                    "3029300506032b656e032000" + key.substr(2), "302b300506032b656e032200" + key + "00",
                                    "302a300506032b656e032101" + key, "302a300506032b6570032100" + key,  // (unused bits; Ed25519)
                                    "3042300506032b656f033900" + std::string(110, '7')})
        EXPECT_EQ(is(none), PublicKeyIs::kNone) << none;
}

// "Point has small order": the seven the jar refused, though it reads them. What only looks like one of them is a key.
TEST(SessionKeys, APointOfSmallOrderMakesNoSecret) {
    const auto server = pair_from(1);
    std::array<u8, 32> secret;
    const std::string noughts(62, '0'), ones(60, 'f');
    for (const std::string& u :
         {"00" + noughts, "01" + noughts, std::string("e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800"),
          std::string("5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157"), "ec" + ones + "7f", "ed" + ones + "7f",
          "ee" + ones + "7f"})
        EXPECT_FALSE(server->agree(shown(u), secret)) << u;
    for (const std::string& u : {"f6" + ones + "7f", "ff" + ones + "ff"}) EXPECT_TRUE(server->agree(shown(u), secret)) << u;
}

// SessionKeyExchange.ServerSideFactory.rekeyIfNeeded: a pair stays for as long as its period, the last millisecond too.
TEST(SessionKeys, TheServersPairIsMadeAnew) {
    ServerKeyPair minute(60'000);
    const auto first = minute.at(5'000);
    EXPECT_EQ(minute.at(5'000), first);
    EXPECT_EQ(minute.at(65'000), first);
    const auto second = minute.at(65'001);
    EXPECT_NE(second->public_key(), first->public_key());
    EXPECT_EQ(minute.at(125'001), second);
    EXPECT_NE(minute.at(125'002), second);
    ServerKeyPair each(0);
    EXPECT_NE(each.at(1)->public_key(), each.at(1)->public_key());
    ServerKeyPair less(-1'000);
    EXPECT_NE(less.at(1)->public_key(), less.at(1)->public_key());
}

// ---------------------------------------------------------------------------- the packets

TEST(LoginPackets, AreLaidOutAsTheJarHasThem) {
    using namespace proto;
    namespace option = cb::connection_option;
    const u8 key[] = {0xAA, 0xBB, 0xCC};
    EXPECT_EQ(wire(cb::LoginKey{0x0102030405060708, "server", key, true}),
              "0102030405060708"
              "06736572766572"
              "03aabbcc"
              "01");
    EXPECT_EQ(wire(cb::ApplyOptions{option::kEncryption}), "01");
    EXPECT_EQ(wire(cb::SetupCompression{256}), "8002");
    const ProfileProperty props[] = {{"textures", "dGV4", "c2ln"}, {"plain", "v", ""}};
    EXPECT_EQ(
        wire(cb::LoginFinished{Uuid{0x0011223344556677, 0x8899AABBCCDDEEFF}, "Al", props, Uuid{1, 2}, option::kCompression}),
        "00112233445566778899aabbccddeeff"
        "02416c"
        "02"
        "087465787475726573"
        "0464475634"
        "01"
        "0463326c6e"
        "05706c61696e"
        "0176"
        "00"
        "00000000000000010000000000000002"
        "02");
    EXPECT_EQ(wire(cb::LoginFinished{Uuid{}, "", {}, Uuid{}, 0}), std::string(32, '0') +
                                                                      "00"
                                                                      "00" +
                                                                      std::string(32, '0') + "00");
}

TEST(LoginPackets, AKeyIsReadWhole) {
    const std::string signature(64, '5');
    const std::vector<u8> good = unhex("03aabbcc" + signature);
    proto::Reader r(good);
    const auto k = proto::sb::LoginKey::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(hex(k.public_key), "aabbcc");
    EXPECT_EQ(hex(k.signature), signature);
    // Cut at any byte, a byte more, or a key that is longer than one may be ("byteArray(256 + maxKeySize)", of 128): none.
    for (usize n = 0; n < good.size(); ++n) {
        proto::Reader cut(good.data(), n);
        proto::sb::LoginKey::decode(cut);
        EXPECT_FALSE(cut.done()) << n;
    }
    for (const u32 length : {384u, 385u}) {
        std::vector<u8> large = {static_cast<u8>((length & 0x7F) | 0x80), static_cast<u8>(length >> 7)};
        large.resize(2 + length + 32);
        proto::Reader whole(large);
        proto::sb::LoginKey::decode(whole);
        EXPECT_EQ(whole.done(), length == 384) << length;
    }
}

TEST(LoginPackets, AHostMayHaveAThousandLetters) {
    for (const u32 letters : {1024u, 1025u}) {
        std::vector<u8> body = {0x8A, 0x06, static_cast<u8>((letters & 0x7F) | 0x80), static_cast<u8>(letters >> 7)};
        body.insert(body.end(), letters, 'x');
        for (const u8 b : {0x63, 0xDD, 0x02}) body.push_back(b);
        proto::Reader r(body);
        const auto h = proto::sb::Handshake::decode(r);
        EXPECT_EQ(r.done(), letters == 1024);
        if (letters != 1024) continue;
        EXPECT_EQ(h.protocol, 778u);
        EXPECT_EQ(h.host.size(), 1024u);
        EXPECT_EQ(h.port, 25565);
        EXPECT_EQ(h.intent, 2u);
    }
}

// ---------------------------------------------------------------------------- what Mojang says of somebody

// Of who has joined it is asked by a name, and says a UUID: a name in the answer is passed over, and none is missed. A profile
// that was asked for is one with a name, as long as a player's can be.
TEST(SessionAuth, WhoseProfileItIs) {
    const auto read = [](const std::string& body, bool named, server::AuthResult& out) {
        out = {};
        return server::parse_profile_json(body, named, out);
    };
    const std::string id = R"("id":"069a79f444e94726a5befca90e38aaf5")",
                      props = R"("properties":[{"name":"textures","value":"v","signature":"s"}])";
    constexpr Uuid kNotch{0x069a79f444e94726, 0xa5befca90e38aaf5};
    server::AuthResult r;
    for (const std::string& name :
         {std::string(), std::string(R"("name":"nOTCH",)"), R"("name":")" + std::string(17, 'x') + "\","}) {
        EXPECT_TRUE(read("{" + name + id + "," + props + "}", false, r)) << name;
        EXPECT_EQ(r.uuid, kNotch);
        EXPECT_EQ(r.name, "");
        ASSERT_EQ(r.props.size(), 1u);
        EXPECT_EQ(r.props[0].value, "v");
    }
    EXPECT_TRUE(read("{" + id + R"(,"name":"Notch"})", true, r));
    EXPECT_EQ(r.name, "Notch");
    EXPECT_FALSE(read("{" + id + "}", true, r));
    EXPECT_FALSE(read("{" + id + R"(,"name":""})", true, r));
    EXPECT_FALSE(read("{" + id + R"(,"name":")" + std::string(17, 'x') + "\"}", true, r));
    for (const bool named : {false, true})
        for (const std::string_view none :
             {"", "{}", "[]", R"({"name":"Notch"})", R"({"id":"069a","name":"Notch"})", R"({"id":7,"name":"Notch"})"})
            EXPECT_FALSE(read(std::string(none), named, r)) << none;
}

// ---------------------------------------------------------------------------- what stands behind the host

TEST(Intent, APropertyIsTheLastOfItsName) {
    using server::intent_property;
    std::string v;
    EXPECT_TRUE(intent_property("play.example.org?_id=lobby", "_id", v));
    EXPECT_EQ(v, "lobby");
    EXPECT_TRUE(intent_property("h?a=1&_id=one&b&_id=two&c=3", "_id", v));
    EXPECT_EQ(v, "two");
    EXPECT_TRUE(intent_property("h?a=1&b&c=3", "b", v));
    EXPECT_EQ(v, "");
    EXPECT_TRUE(intent_property("h?%5Fid=a%2Cb+c%3D%C3%A9=d", "_id", v));
    EXPECT_EQ(v, "a,b c=\xC3\xA9=d");
    EXPECT_TRUE(intent_property("h?x?_id=1&_id=2", "_id", v));  // (the host ends at the first "?")
    EXPECT_EQ(v, "2");
    EXPECT_TRUE(intent_property("h?&", "", v));  // (two that are empty)
    EXPECT_FALSE(intent_property("h?", "", v));  // (QueryProperties.EMPTY)
    EXPECT_FALSE(intent_property("h", "_id", v));
    EXPECT_FALSE(intent_property("", "_id", v));
    EXPECT_FALSE(intent_property("_id=lobby", "_id", v));
    EXPECT_FALSE(intent_property("h?id=lobby&_ID=lobby", "_id", v));
    // One that cannot be read, wherever it stands, and there are none.
    for (const std::string_view bad : {"h?_id=a&b=%", "h?_id=a&b=%4", "h?_id=a&%zz=1", "h?b=%4g&_id=a", "h?_id=%C3%"})
        EXPECT_FALSE(intent_property(bad, "_id", v)) << bad;
}

TEST(Intent, WhoNamesAnIdIsLetIn) {
    using server::accepts_connection;
    for (const std::string_view host : {"h", "h?_id=x", "h?_id=%", ""}) EXPECT_TRUE(accepts_connection("", host)) << host;
    for (const std::string_view ids : {"lobby", "a,lobby", " a , lobby ,", ",,lobby"}) {
        EXPECT_TRUE(accepts_connection(ids, "h?_id=lobby")) << ids;
        for (const std::string_view host :
             {"h", "h?", "h?_id", "h?_id=", "h?_id=Lobby", "h?_id=lobby+", "h?_id=lob", "h?id=lobby", "h?_id=lobby&_id=b"})
            EXPECT_FALSE(accepts_connection(ids, host)) << ids << " / " << host;
    }
    EXPECT_FALSE(accepts_connection(" , ", "h?_id="));  // (it is not empty, and there is none in it)
}
