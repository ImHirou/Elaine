// SPDX-License-Identifier: GPL-3.0-or-later
// The server behind a proxy (server/login/forwarding.hpp): what Velocity signs, what BungeeCord puts into the handshake,
// HAProxy's header, the nets that are trusted, and the options a server does not start with. The bytes are written out from what
// the protocols say.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "crypto/hmac.hpp"
#include "proto/packets.hpp"
#include "server/login/forwarding.hpp"
#include "temp_dir.hpp"

using namespace server;

namespace {

std::span<const u8> bytes(std::string_view s) { return {reinterpret_cast<const u8*>(s.data()), s.size()}; }

std::string hex(std::span<const u8> b) {
    std::string out;
    for (const u8 v : b) out += "0123456789abcdef"[v >> 4], out += "0123456789abcdef"[v & 15];
    return out;
}

constexpr Uuid kNotch{0x069a79f444e94726, 0xa5befca90e38aaf5};

Address address(std::string_view text) {
    Address a{1, 1};
    EXPECT_TRUE(parse_address(text, a)) << text;
    return a;
}

AddressNet net(std::string_view text) {
    AddressNet n;
    EXPECT_TRUE(parse_net(text, n)) << text;
    return n;
}

}  // namespace

// ---------------------------------------------------------------------------- the signature

// RFC 4231, test cases 2 and 6 (a key that is longer than a block), and one of Python's hmac over a key that is no ASCII.
TEST(Proxy, AnHmacIsTheStandards) {
    EXPECT_EQ(hex(crypto::hmac_sha256("Jefe", bytes("what do ya want for nothing?"))),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    EXPECT_EQ(hex(crypto::hmac_sha256(std::string(131, '\xAA'), bytes("Test Using Larger Than Block-Size Key - Hash Key First"))),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    EXPECT_EQ(hex(crypto::hmac_sha256("a secret: \xC3\xA7\xC3\xBC", {})),
              "8722d278cc32a5a807e2537e428cf87e33fb2f449245e2d3d9ea3c4cd3b97959");
}

TEST(Proxy, ASecretIsTheSameOrNot) {
    EXPECT_TRUE(crypto::same_secret(bytes("token"), bytes("token")));
    EXPECT_TRUE(crypto::same_secret({}, {}));
    for (const char* other : {"tokem", "Token", "toke", "tokens", ""})
        EXPECT_FALSE(crypto::same_secret(bytes("token"), bytes(other)));
}

// ---------------------------------------------------------------------------- nets

TEST(Proxy, ANetIsItsFirstBits) {
    EXPECT_TRUE(net("10.0.0.0/8").has(address("10.255.1.2")));
    EXPECT_TRUE(net("10.0.0.0/8").has(address("::ffff:10.1.2.3")));  // (one address, however a socket came by it)
    EXPECT_FALSE(net("10.0.0.0/8").has(address("11.0.0.0")));
    EXPECT_FALSE(net("10.0.0.0/8").has(address("::a00:1")));
    EXPECT_TRUE(net("192.0.2.77/25").has(address("192.0.2.1")));  // (what stands behind the bits says nothing)
    EXPECT_FALSE(net("192.0.2.77/25").has(address("192.0.2.128")));
    EXPECT_TRUE(net("192.0.2.7").has(address("192.0.2.7")));
    EXPECT_FALSE(net("192.0.2.7").has(address("192.0.2.6")));
    EXPECT_TRUE(net("0.0.0.0/0").has(address("203.0.113.7")));
    EXPECT_FALSE(net("0.0.0.0/0").has(address("2001:db8::1")));
    EXPECT_TRUE(net("::/0").has(address("203.0.113.7")));
    EXPECT_TRUE(net("2001:db8::/32").has(address("2001:db8:ffff::1")));
    EXPECT_FALSE(net("2001:db8::/32").has(address("2001:db9::1")));
    EXPECT_TRUE(net("2001:db8:0:1::/64").has(address("2001:db8:0:1:ffff::")));
    EXPECT_FALSE(net("2001:db8:0:1::/64").has(address("2001:db8:0:2::")));
    EXPECT_TRUE(net("2001:db8::8000:0:0:0/65").has(address("2001:db8::ffff:0:0:1")));
    EXPECT_FALSE(net("2001:db8::8000:0:0:0/65").has(address("2001:db8::7fff:0:0:1")));
    AddressNet n;
    for (const char* none : {"", "/8", "10.0.0.0/", "10.0.0.0/33", "10.0.0.0/08", "10.0.0.0/-1", "10.0.0.0/8/8", "10.0.0/8",
                             "::1/129", "10.0.0.0/4294967304", "localhost", " 10.0.0.1"})
        EXPECT_FALSE(parse_net(none, n)) << none;
}

TEST(Proxy, WhoIsNotKnownIsNotTrusted) {
    Proxy p;
    EXPECT_FALSE(p.trusts(address("127.0.0.1")));
    p.trusted = {net("::/0")};
    EXPECT_TRUE(p.trusts(address("127.0.0.1")));
    EXPECT_FALSE(p.trusts(Address{}));
    EXPECT_FALSE(p.trusts(address_of_remote("?:0")));
}

// ---------------------------------------------------------------------------- Velocity

namespace {

constexpr std::string_view kSecret = "a secret: \xC3\xA7\xC3\xBC";

Proxy velocity() {
    Proxy p;
    p.mode = ProxyMode::kVelocity;
    p.secret = kSecret;
    return p;
}

// What Velocity forwards, field by field.
struct Said {
    u32 version = 1;
    std::string address = "203.0.113.7";
    Uuid uuid = kNotch;
    std::string name = "Notch";
    u32 properties = 1;                                            // how many it says there are...
    std::vector<Property> props = {{"textures", "dGV4", "c2ln"}};  // ...and those that there are
    std::string behind;

    std::string text() const {
        std::vector<u8> buf(1 << 20);
        u8* p = proto::put_varint(buf.data(), version);
        p = proto::put_str(p, address);
        p = proto::put_uuid(p, uuid);
        p = proto::put_str(p, name);
        p = proto::put_varint(p, properties);
        for (const Property& one : props) {
            p = proto::put_str(p, one.name);
            p = proto::put_str(p, one.value);
            p = proto::put_bool(p, !one.signature.empty());
            if (!one.signature.empty()) p = proto::put_str(p, one.signature);
        }
        return std::string(reinterpret_cast<const char*>(buf.data()), static_cast<usize>(p - buf.data())) + behind;
    }
    std::string is_signed(std::string_view secret = kSecret) const {
        const std::string said = text();
        const auto mac = crypto::hmac_sha256(secret, bytes(said));
        return std::string(reinterpret_cast<const char*>(mac.data()), mac.size()) + said;
    }
};

// ...signed, but for what `change` makes of it.
template <class F>
std::string said_with(F&& change) {
    Said said;
    change(said);
    return said.is_signed();
}

Denial velocity_says(const std::string& answer, Forwarded& out) { return read_velocity(velocity(), bytes(answer), out); }
std::string_view why(const std::string& answer) {
    Forwarded who;
    const Denial no = velocity_says(answer, who);
    EXPECT_EQ(static_cast<bool>(no), !no.why.empty());
    return no.why;
}

}  // namespace

// Bytes made by hand, signed by Python's hmac: the version, "203.0.113.7", the UUID, "Notch", two properties - one signed, one
// not.
TEST(Proxy, WhatVelocitySignsIsRead) {
    constexpr std::string_view kAnswer(
        "\x93\x43\x03\x3E\x29\x0D\xE8\x28\xAB\x7A\xB6\xEC\x6F\x06\x71\xD9"
        "\x07\xF2\x57\x96\x56\xDC\xEB\xDE\x67\x0C\x27\x88\x12\x5E\x1B\x3F"
        "\x01\x0B\x32\x30\x33\x2E\x30\x2E\x31\x31\x33\x2E\x37\x06\x9A\x79"
        "\xF4\x44\xE9\x47\x26\xA5\xBE\xFC\xA9\x0E\x38\xAA\xF5\x05\x4E\x6F"
        "\x74\x63\x68\x02\x08\x74\x65\x78\x74\x75\x72\x65\x73\x04\x64\x47"
        "\x56\x34\x01\x04\x63\x32\x6C\x6E\x04\x63\x61\x70\x65\x04\x6E\x6F"
        "\x6E\x65\x00",
        32 + 67);
    Forwarded who;
    const Denial no = velocity_says(std::string(kAnswer), who);
    ASSERT_FALSE(no) << no.why;
    EXPECT_EQ(who.address, address("203.0.113.7"));
    EXPECT_EQ(who.uuid, kNotch);
    EXPECT_EQ(who.name, "Notch");
    ASSERT_EQ(who.props.size(), 2u);
    EXPECT_EQ(who.props[0].name + who.props[0].value + who.props[0].signature, "texturesdGV4c2ln");
    EXPECT_EQ(who.props[1].name + who.props[1].value + who.props[1].signature, "capenone");
    // Any bit of it changed is another's word.
    for (usize i = 0; i < kAnswer.size(); ++i) {
        std::string changed(kAnswer);
        changed[i] = static_cast<char>(changed[i] ^ (1 << (i % 8)));
        EXPECT_EQ(why(changed), "what was forwarded is not signed with this server's secret") << i;
    }
}

TEST(Proxy, WhoIsNotVelocitysIsRefused) {
    Forwarded who;
    EXPECT_EQ(velocity_says("", who).told, "This server requires you to connect with Velocity.");
    EXPECT_EQ(why(std::string(31, 'x')), "what was forwarded is not signed");
    EXPECT_EQ(velocity_says(Said{}.is_signed("another"), who).told, "Unable to verify player details");
    EXPECT_EQ(why(Said{}.is_signed()), "");

    constexpr std::string_view kVersion = "what was forwarded is of a version that was not asked for";
    constexpr std::string_view kUnread = "what was forwarded cannot be read";
    for (const u32 version : {0u, 2u, 4u, 0xFFFFFFFFu})
        EXPECT_EQ(why(said_with([&](Said& s) { s.version = version; })), kVersion) << version;
    EXPECT_EQ(why(said_with([](Said& s) { s.address = "nowhere"; })), "the address that was forwarded is none");
    EXPECT_EQ(why(said_with([](Said& s) { s.address = "::"; })), "the address that was forwarded is none");
    EXPECT_EQ(why(said_with([](Said& s) { s.uuid = {}; })), "the UUID that was forwarded is nobody's");
    EXPECT_EQ(why(said_with([](Said& s) { s.name = "SeventeenLetters."; })), kUnread);
    EXPECT_EQ(why(said_with([](Said& s) { s.behind = "x"; })), kUnread);
    // As many properties as a profile can have, and as long as they can be: and no more.
    const auto with = [](u32 count, std::vector<Property> props) {
        return why(said_with([&](Said& s) { s.properties = count, s.props = std::move(props); }));
    };
    const Property longest{std::string(64, 'n'), std::string(2000, 'v'), std::string(1024, 's')};
    EXPECT_EQ(with(16, std::vector<Property>(16, longest)), "");
    EXPECT_EQ(with(1, {{"n", std::string(32767, 'v'), ""}}), "");
    EXPECT_EQ(with(17, std::vector<Property>(17)), kUnread);
    EXPECT_EQ(with(2, {{"n", "v", ""}}), kUnread);
    EXPECT_EQ(with(0xFFFFFFFF, {{"n", "v", ""}}), kUnread);
    EXPECT_EQ(with(1, {{std::string(65, 'n'), "v", ""}}), kUnread);
    EXPECT_EQ(with(1, {{"n", std::string(32768, 'v'), ""}}), kUnread);
    EXPECT_EQ(with(1, {{"n", "v", std::string(1025, 's')}}), kUnread);
    // BungeeGuard's token is told to nobody in this mode either, whatever it is.
    Forwarded guarded;
    ASSERT_FALSE(velocity_says(said_with([](Said& s) {
                                   s.properties = 3;
                                   s.props = {{"bungeeguard-token", "first", ""}, {"n", "v", ""}, {"bungeeguard-token", "", "s"}};
                               }),
                               guarded));
    ASSERT_EQ(guarded.props.size(), 1u);
    EXPECT_EQ(guarded.props[0].name, "n");
    // Cut anywhere, and signed so.
    const std::string whole = Said{}.text();
    for (usize n = 0; n < whole.size(); ++n) {
        const auto mac = crypto::hmac_sha256(kSecret, bytes(std::string_view(whole).substr(0, n)));
        EXPECT_EQ(why(std::string(reinterpret_cast<const char*>(mac.data()), mac.size()) + whole.substr(0, n)), kUnread) << n;
    }
}

// ---------------------------------------------------------------------------- BungeeCord

namespace {

Proxy bungee(ProxyMode mode = ProxyMode::kBungeecord) {
    Proxy p;
    p.mode = mode;
    p.tokens = {"first", "second"};
    p.trusted = {net("127.0.0.0/8")};
    return p;
}

std::string parts(std::initializer_list<std::string_view> all) {
    std::string out;
    for (const std::string_view one : all) (out += one) += '\0';
    out.pop_back();
    return out;
}

constexpr std::string_view kDashless = "069a79f444e94726a5befca90e38aaf5";

}  // namespace

TEST(Proxy, WhatBungeeCordPutsIntoTheHandshakeIsRead) {
    const Address here = address("127.0.0.1");
    Forwarded who;
    ASSERT_FALSE(read_bungee(bungee(), here, parts({"play.example.org", "203.0.113.7", kDashless}), who));
    EXPECT_EQ(who.address, address("203.0.113.7"));
    EXPECT_EQ(who.uuid, kNotch);
    EXPECT_TRUE(who.props.empty());
    who = {};
    ASSERT_FALSE(read_bungee(
        bungee(), here,
        parts({"", "2001:db8::7", "069a79f4-44e9-4726-a5be-fca90e38aaf5",
               R"([{"name":"textures","value":"dGV4","signature":"c2ln"},{"name":"a","value":"\u00fc","signature":null},)"
               R"({"name":"b","value":"","signature":""},{"name":"bungeeguard-token","value":"first"}])"}),
        who));
    EXPECT_EQ(who.address, address("2001:db8::7"));
    ASSERT_EQ(who.props.size(), 3u);  // (the token is nobody's to see, asked for or not)
    EXPECT_EQ(who.props[0].signature, "c2ln");
    EXPECT_EQ(who.props[1].value, "\xC3\xBC");
    EXPECT_EQ(who.props[1].signature + who.props[2].signature, "");
}

TEST(Proxy, WhoIsNotBungeeCordsIsRefused) {
    const Address here = address("127.0.0.1");
    const auto told = [&](const std::string& host, const Address& from) {
        Forwarded who;
        return read_bungee(bungee(), from, host, who).told;
    };
    constexpr std::string_view kConfig = "If you wish to use IP forwarding, please enable it in your BungeeCord config as well!";
    constexpr std::string_view kUnverified = "Unable to verify player details";
    const std::string good = parts({"host", "203.0.113.7", kDashless});
    EXPECT_EQ(told(good, here), "");
    for (const char* stranger : {"10.0.0.1", "::1", "128.0.0.1"})
        EXPECT_EQ(told(good, address(stranger)), "This server can only be joined through its proxy.") << stranger;
    // (Of whom it is not known from where he comes - his header does not say -, everybody trusted or not.)
    Proxy all = bungee();
    all.trusted = {net("::/0")};
    Forwarded nobody;
    EXPECT_EQ(told(good, Address{}), "This server can only be joined through its proxy.");
    EXPECT_EQ(read_bungee(all, Address{}, good, nobody).told, "This server can only be joined through its proxy.");
    for (const std::string& host : {std::string("localhost"), std::string(), parts({"host", "FML3", ""}).substr(0, 9),
                                    parts({"host", "203.0.113.7"}), parts({"host", "203.0.113.7", kDashless, "[]", ""})})
        EXPECT_EQ(told(host, here), kConfig) << host;
    for (const std::string& host :
         {parts({"host", "", kDashless}), parts({"host", "nowhere", kDashless}), parts({"host", "203.0.113.7", ""}),
          parts({"host", "203.0.113.7", "00000000000000000000000000000000"}),
          parts({"host", "203.0.113.7", std::string(33, 'a')}), parts({"host", "203.0.113.7", kDashless, ""}),
          parts({"host", "203.0.113.7", kDashless, "{}"}), parts({"host", "203.0.113.7", kDashless, "[null]"}),
          parts({"host", "203.0.113.7", kDashless, "[{\"name\":1,\"value\":\"v\"}]"}),
          parts({"host", "203.0.113.7", kDashless, "[{\"name\":\"n\"}]"}),
          parts({"host", "203.0.113.7", kDashless, "[{\"name\":\"n\",\"value\":\"v\",\"signature\":1}]"}),
          parts({"host", "203.0.113.7", kDashless, "[{\"name\":\"" + std::string(65, 'n') + "\",\"value\":\"v\"}]"})})
        EXPECT_EQ(told(host, here), kUnverified) << host;
}

TEST(Proxy, ATokenIsProofFromAnywhere) {
    const auto told = [](std::string_view props) {
        Forwarded who;
        const std::string_view no = read_bungee(bungee(ProxyMode::kBungeeguard), address("192.0.2.1"),
                                                parts({"host", "203.0.113.7", kDashless, props}), who)
                                        .told;
        for (const Property& p : who.props) EXPECT_NE(p.name, "bungeeguard-token");
        return no;
    };
    const auto token = [](std::string_view value) {
        return "{\"name\":\"bungeeguard-token\",\"value\":\"" + std::string(value) + "\",\"signature\":\"\"}";
    };
    constexpr std::string_view kUnverified = "Unable to verify player details";
    EXPECT_EQ(told("[" + token("first") + "]"), "");
    EXPECT_EQ(told("[{\"name\":\"textures\",\"value\":\"v\"}," + token("second") + "]"), "");
    for (const std::string& props :
         {std::string("[]"), "[" + token("third") + "]", "[" + token("") + "]", "[" + token("firs") + "]",
          "[" + token("first") + "," + token("first") + "]", "[" + token("first") + "," + token("third") + "]"})
        EXPECT_EQ(told(props), kUnverified) << props;
    // (Sixteen beside it: a profile has as many as it can have, once the token is out of it.)
    std::string most;
    for (u32 i = 0; i < 16; ++i) most += "{\"name\":\"n\",\"value\":\"v\"},";
    EXPECT_EQ(told("[" + most + token("first") + "]"), "");
    EXPECT_EQ(told("[" + most + "{\"name\":\"n\",\"value\":\"v\"}," + token("first") + "]"), kUnverified);
    Forwarded who;
    EXPECT_EQ(
        read_bungee(bungee(ProxyMode::kBungeeguard), address("127.0.0.1"), parts({"host", "203.0.113.7", kDashless}), who).told,
        kUnverified);
}

// ---------------------------------------------------------------------------- HAProxy's header

namespace {

ProxyHeader header(std::string_view got) { return read_proxy_header(bytes(got)); }

// A header with what follows it: read whole, and of less than all of it nothing yet.
ProxyHeader whole(const std::string& text) {
    for (usize n = 0; n < text.size(); ++n) EXPECT_EQ(header(std::string_view(text).substr(0, n)).length, 0) << n;
    const ProxyHeader h = header(text);
    EXPECT_EQ(h.length, static_cast<i32>(text.size()));
    EXPECT_EQ(header(text + "PROXY \x10").length, h.length);
    return h;
}

std::string binary(u8 command, u8 family, std::string_view rest) {
    std::string out("\r\n\r\n\0\r\nQUIT\n", 12);
    out += static_cast<char>(command);
    out += static_cast<char>(family);
    out += static_cast<char>(rest.size() >> 8);
    out += static_cast<char>(rest.size() & 0xFF);
    return out.append(rest);
}

}  // namespace

TEST(Proxy, AHeaderIsALine) {
    ProxyHeader h = whole("PROXY TCP4 203.0.113.7 192.0.2.1 56324 25565\r\n");
    EXPECT_TRUE(h.says);
    EXPECT_EQ(h.from, address("203.0.113.7"));
    EXPECT_EQ(h.port, 56324);
    EXPECT_EQ(remote_text(h.from, std::to_string(h.port)), "203.0.113.7:56324");
    h = whole("PROXY TCP6 2001:db8::7 2001:db8::1 0 65535\r\n");
    EXPECT_EQ(h.from, address("2001:db8::7"));
    EXPECT_EQ(remote_text(h.from, std::to_string(h.port)), "2001:db8::7:0");
    EXPECT_EQ(address_of_remote(remote_text(h.from, "0")), h.from);
    // The longest there is, 107 bytes; and one letter more.
    const std::string all_ones = "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff";
    h = whole("PROXY UNKNOWN " + all_ones + " " + all_ones + " 65535 65535\r\n");
    EXPECT_FALSE(h.says);
    EXPECT_EQ(h.length, 107);
    EXPECT_EQ(header("PROXY UNKNOWN  " + all_ones + " " + all_ones + " 65535 65535\r\n").length, -1);
    EXPECT_FALSE(whole("PROXY UNKNOWN\r\n").says);

    for (const char* none :
         {"PROXY \r\n", "PROXY  TCP4 1.1.1.1 1.1.1.1 1 1\r\n", "PROXY TCP4\r\n", "PROXY TCP4 1.1.1.1 1.1.1.1 1\r\n",
          "PROXY TCP4 1.1.1.1 1.1.1.1 1 1 \r\n", "PROXY TCP4 1.1.1.1 1.1.1.1 1 1 1\r\n", "PROXY TCP5 1.1.1.1 1.1.1.1 1 1\r\n",
          "PROXY TCP4 ::1 1.1.1.1 1 1\r\n", "PROXY TCP6 1.1.1.1 1.1.1.1 1 1\r\n", "PROXY TCP4 1.1.1.1 nowhere 1 1\r\n",
          "PROXY TCP6 ::1%eth0 ::1 1 1\r\n", "PROXY TCP4 1.1.1.1 1.1.1.1 65536 1\r\n", "PROXY TCP4 1.1.1.1 1.1.1.1 1 -1\r\n",
          "PROXY TCP4 1.1.1.1 1.1.1.1 01 1\r\n", "PROXY UNKNOWNS\r\n", "proxy TCP4 1.1.1.1 1.1.1.1 1 1\r\n", "PROXX", "\x10",
          "GET /"})
        EXPECT_EQ(header(none).length, -1) << none;
    EXPECT_EQ(header("PROXY " + std::string(100, 'x')).length, 0);
    EXPECT_EQ(header("PROXY " + std::string(101, 'x')).length, -1);
}

TEST(Proxy, AHeaderIsBinary) {
    using namespace std::string_literals;
    const std::string v4 = "\xCB\x00\x71\x07\xC0\x00\x02\x01\xDC\x04\x63\xDD"s;
    ProxyHeader h = whole(binary(0x21, 0x11, v4));
    EXPECT_TRUE(h.says);
    EXPECT_EQ(h.from, address("203.0.113.7"));
    EXPECT_EQ(h.port, 56324);
    EXPECT_EQ(whole(binary(0x21, 0x11, v4 + "\x04\x00\x03xyz"s)).from, h.from);  // (what else it says, nobody asks)
    const std::string v6 =
        "\x20\x01\x0D\xB8\0\0\0\0\0\0\0\0\0\0\0\x07"s + "\x20\x01\x0D\xB8\0\0\0\0\0\0\0\0\0\0\0\x01"s + "\xDC\x04\x63\xDD";
    h = whole(binary(0x21, 0x21, v6));
    EXPECT_EQ(h.from, address("2001:db8::7"));
    EXPECT_EQ(h.port, 56324);
    // What says nothing of who connects: LOCAL, whatever stands in it, and a family that has no address, or none of TCP's.
    for (const std::string& silent :
         {binary(0x20, 0, ""), binary(0x20, 0x11, v4), binary(0x20, 0xFF, "x"), binary(0x21, 0, "xyz"), binary(0x21, 0x12, v4),
          binary(0x21, 0x22, v6), binary(0x21, 0x31, std::string(216, 'u')), binary(0x21, 0x32, std::string(216, 'u'))}) {
        h = whole(silent);
        EXPECT_FALSE(h.says);
    }
    whole(binary(0x20, 0, std::string(65535, 't')));
    for (const std::string& none :
         {binary(0x11, 0x11, v4), binary(0x31, 0x11, v4), binary(0x22, 0x11, v4), binary(0x21, 0x10, v4), binary(0x21, 0x13, v4),
          binary(0x21, 0x41, v6), binary(0x21, 0x11, v4.substr(1)), binary(0x21, 0x21, v6.substr(1)), binary(0x21, 0x11, "")})
        EXPECT_EQ(header(none).length, -1);
    EXPECT_EQ(header("\r\n\r\n\0\r\nQUIt"s).length, -1);
}

// Whatever comes, it is said of it that it is no header, or how long one of those bytes is.
TEST(Proxy, AHeaderIsNoLongerThanWhatCame) {
    std::mt19937 rng(7);
    const std::string begins[] = {"PROXY ", "PROXY TCP4 ", std::string("\r\n\r\n\0\r\nQUIT\n", 12)};
    for (u32 i = 0; i < 20000; ++i) {
        std::string text = begins[rng() % 3];
        for (u32 n = rng() % 64; n > 0; --n)
            text += rng() % 4 ? "\r\n .:019afTCPUNKOW\x11\x21"[rng() % 21] : static_cast<char>(rng());
        const ProxyHeader h = header(text);
        ASSERT_GE(h.length, -1);
        ASSERT_LE(h.length, static_cast<i32>(text.size()));
        ASSERT_TRUE(h.length > 0 || !h.says);
    }
}

// ---------------------------------------------------------------------------- the options

TEST(Proxy, TheModesAreTheOptionsWords) {
    std::string words;
    for (const std::string_view mode : kProxyModes) (words += words.empty() ? "" : "|") += mode;
    bool there = false;
    for (const OptionRow& row : option_rows()) {
        if (row.path != "proxy.mode") continue;
        there = true;
        EXPECT_EQ(row.choices, words);
    }
    EXPECT_TRUE(there);
    EXPECT_EQ(kProxyModes[static_cast<u32>(ProxyMode::kBungeeguard)], "bungeeguard");
}

TEST(Proxy, AServerThatWouldTrustAnybodyDoesNotStart) {
    Settings s;
    s.online_mode = false;
    Proxy p;
    std::string err;
    const auto refused = [&] {
        err.clear();
        EXPECT_FALSE(open_proxy(s, p, err));
        EXPECT_EQ(err.find("hush"), std::string::npos) << err;
        return err;
    };
    EXPECT_TRUE(open_proxy(s, p, err)) << err;  // (nobody in front)
    EXPECT_EQ(p.mode, ProxyMode::kNone);
    EXPECT_TRUE(p.trusts(address("127.0.0.1")) && p.trusts(address("::1")) && !p.trusts(address("192.168.0.1")));
    EXPECT_FALSE(s.authenticates());

    auto& o = s.options.proxy;
    o.mode = static_cast<u8>(ProxyMode::kVelocity);
    EXPECT_TRUE(s.authenticates());
    EXPECT_NE(refused().find("proxy.secret"), std::string::npos);
    o.secret = "hush";
    EXPECT_TRUE(open_proxy(s, p, err)) << err;
    EXPECT_EQ(p.secret, "hush");
    s.online_mode = true;
    EXPECT_NE(refused().find("online-mode is to be false"), std::string::npos);
    s.online_mode = false;
    TempDir dir;
    o.secret_file = dir.path + "/forwarding.secret";
    EXPECT_NE(refused().find("both set"), std::string::npos);
    o.secret.clear();
    EXPECT_NE(refused().find("no such file"), std::string::npos);
    std::ofstream(o.secret_file, std::ios::binary) << "\r\n";
    EXPECT_NE(refused().find("is empty"), std::string::npos);
    std::ofstream(o.secret_file, std::ios::binary) << " hush\r\nhush\n";
    EXPECT_TRUE(open_proxy(s, p, err)) << err;
    EXPECT_EQ(p.secret, " hushhush");

    // Velocity in a mode of that name sends its secret for a token: it is one more beside those that are set.
    o.mode = static_cast<u8>(ProxyMode::kBungeeguard);
    EXPECT_TRUE(open_proxy(s, p, err)) << err;
    EXPECT_EQ(p.tokens, std::vector<std::string>{" hushhush"});
    EXPECT_TRUE(p.secret.empty());
    o.tokens = {"hush"};
    EXPECT_TRUE(open_proxy(s, p, err)) << err;
    EXPECT_EQ(p.tokens, (std::vector<std::string>{"hush", " hushhush"}));
    o.secret = "hush";
    EXPECT_NE(refused().find("both set"), std::string::npos);
    o.secret.clear();
    o.secret_file.clear();
    o.tokens = {"hush", ""};
    EXPECT_NE(refused().find("proxy.tokens"), std::string::npos);
    o.tokens.clear();
    EXPECT_NE(refused().find("proxy.tokens"), std::string::npos);
    o.tokens = {"hush"};
    o.trusted.clear();
    EXPECT_TRUE(open_proxy(s, p, err)) << err;  // (the token is proof enough)

    // What nobody would be asked for: the mode is another than was meant.
    for (const ProxyMode mode : {ProxyMode::kNone, ProxyMode::kVelocity, ProxyMode::kBungeecord}) {
        o.mode = static_cast<u8>(mode);
        EXPECT_NE(refused().find("proxy.tokens are set, which nobody would be asked for"), std::string::npos);
    }
    o.tokens.clear();
    o.trusted = {"127.0.0.1"};
    for (const ProxyMode mode : {ProxyMode::kNone, ProxyMode::kBungeecord}) {
        o.mode = static_cast<u8>(mode);
        for (std::string* const secret : {&o.secret, &o.secret_file}) {
            *secret = "hush";
            for (const bool online : {false, true}) {
                s.online_mode = online;
                EXPECT_NE(refused().find("a secret is set, which nobody would be asked for"), std::string::npos);
            }
            secret->clear();
        }
        s.online_mode = false;
        EXPECT_TRUE(open_proxy(s, p, err)) << err;
    }

    // Who is trusted: somebody, each of them an address or a net - and where nothing else is proof, not everybody.
    o.trusted.clear();
    EXPECT_NE(refused().find("proxy.trusted is empty"), std::string::npos);
    o.trusted = {"127.0.0.1", "10.0.0.0/33"};
    EXPECT_NE(refused().find("'10.0.0.0/33' is no address and no net"), std::string::npos);
    for (const char* everybody : {"0.0.0.0/0", "::/0", "::ffff:0:0/96", "::/3", "2000::/3"}) {
        o.trusted = {"127.0.0.1", everybody};
        EXPECT_NE(refused().find("a net with everybody in it"), std::string::npos) << everybody;
    }
    for (const char* some : {"10.0.0.0/8", "0.0.0.0/1", "2000::/4", "::/97"}) {
        o.trusted = {some};
        EXPECT_TRUE(open_proxy(s, p, err)) << some << ": " << err;
    }
    o.mode = 0;
    o.haproxy = true;
    s.online_mode = true;
    EXPECT_TRUE(open_proxy(s, p, err)) << err;  // (it says nothing of who somebody is)
    o.trusted = {"0.0.0.0/0"};
    EXPECT_TRUE(open_proxy(s, p, err)) << err;  // (...nor may anybody who comes so be who he likes: the log warns)
    o.trusted.clear();
    EXPECT_NE(refused().find("proxy.trusted is empty"), std::string::npos);
    // A proxy that asks nobody who somebody is.
    s.online_mode = false;
    o.mode = static_cast<u8>(ProxyMode::kVelocity);
    o.online_mode = false;
    EXPECT_FALSE(s.authenticates());
}

#if !defined(_WIN32)
// The file of the options, where the server makes it, is its owner's to read: a secret may be written into it. One that is there
// stays as it is.
TEST(Proxy, WhatMayHoldASecretIsItsOwners) {
    namespace fs = std::filesystem;
    const TempDir dir;
    const std::string path = dir.path + "/options.json";
    Options o;
    std::string err;
    ASSERT_TRUE(load_options(path, o, err)) << err;
    EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read | fs::perms::owner_write);
    const fs::perms group = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read;
    fs::permissions(path, group);
    ASSERT_TRUE(load_options(path, o, err)) << err;
    EXPECT_EQ(fs::status(path).permissions(), group);
}
#endif

// ---------------------------------------------------------------------------- the packets

// ClientboundCustomQueryPacket: "output.writeVarInt(this.transactionId); output.writeIdentifier(this.payload.id())", and the
// payload.
TEST(Proxy, AQuestionInTheLoginState) {
    u8 buf[64];
    const proto::cb::CustomQuery q{300, kVelocityChannel, {&kVelocityVersion, 1}};
    const std::string_view got(reinterpret_cast<const char*>(buf), static_cast<usize>(q.encode(buf) - buf));
    EXPECT_EQ(got, "\xAC\x02\x14velocity:player_info\x01");
    EXPECT_LE(got.size(), q.bound());
}

// ServerboundCustomQueryAnswerPacket: "output.writeVarInt(this.transactionId); output.writeNullable(this.payload, ...)".
TEST(Proxy, AnAnswerInTheLoginState) {
    const auto read = [](std::string_view s, bool& done) {
        proto::Reader r(bytes(s));
        const auto a = proto::sb::CustomQueryAnswer::decode(r);
        done = r.done();
        return a;
    };
    using namespace std::string_view_literals;
    bool done = false;
    auto a = read("\xAC\x02\x01xyz"sv, done);
    EXPECT_TRUE(done && a.understood && a.question == 300);
    EXPECT_EQ(hex(a.data), "78797a");
    a = read("\x01\x00"sv, done);
    EXPECT_TRUE(done && !a.understood && a.data.empty());
    a = read("\x01"sv, done);
    EXPECT_FALSE(done);
}

// ClientIntentionPacket: "input.readUtf(255)" - and as long as a String can be where a proxy says in it whom it brings.
TEST(Proxy, AnAddressInTheHandshakeIsAsLongAsItMayBe) {
    const auto reads = [](usize letters, u32 most) {
        std::vector<u8> buf(4 * letters + 64);
        u8* p = proto::put_varint(buf.data(), 777);
        p = proto::put_str(p, std::string(letters, 'h'));
        p = proto::put_varint(proto::put_be16(p, 25565), 2);
        proto::Reader r(buf.data(), static_cast<usize>(p - buf.data()));
        const auto h = proto::sb::Handshake::decode(r, most);
        return r.done() && h.host.size() == letters && h.port == 25565 && h.intent == 2;
    };
    EXPECT_TRUE(reads(255, 255));
    EXPECT_FALSE(reads(256, 255));
    EXPECT_TRUE(reads(kMostForwardedHost, kMostForwardedHost));
    EXPECT_FALSE(reads(kMostForwardedHost + 1, kMostForwardedHost));
}
