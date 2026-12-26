// SPDX-License-Identifier: GPL-3.0-or-later
// The remote console and the query (docs/conventions/remote-console.md): the bytes against what RconClient and QueryThreadGs4
// read and write, written out by hand; the door; and the thread with connections that are the test's own.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "base/bell.hpp"
#include "base/clock.hpp"
#include "net/rcon.hpp"
#include "server/remote_console.hpp"
#include "server/settings.hpp"
#include "temp_dir.hpp"
#include "text/text.hpp"

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace rcon = net::rcon;
namespace query = net::query;
using namespace std::string_literals;

namespace {

std::string le(i32 v) {
    const u32 u = static_cast<u32>(v);
    return {static_cast<char>(u), static_cast<char>(u >> 8), static_cast<char>(u >> 16), static_cast<char>(u >> 24)};
}
// A packet as a client writes it: length, id, type, text, two noughts.
std::string packet(i32 id, i32 type, const std::string& text) {
    return le(static_cast<i32>(text.size()) + 10) + le(id) + le(type) + text + "\0\0"s;
}
std::span<const u8> bytes(const std::string& s) { return {reinterpret_cast<const u8*>(s.data()), s.size()}; }

rcon::Read read(const std::string& in, rcon::Request& r, usize& used, u32 most = rcon::kMostOfStranger) {
    return rcon::read(bytes(in), most, r, used);
}

}  // namespace

// ---------------------------------------------------------------------------- the bytes

TEST(Rcon, APacketIsReadFieldByField) {
    const std::string in = "\x0E\0\0\0\x04\x03\x02\x81\x03\0\0\0pass\0\0"s;
    rcon::Request r;
    usize used = 0;
    ASSERT_EQ(read(in, r, used), rcon::Read::kPacket);
    EXPECT_EQ(used, in.size());
    EXPECT_EQ(r.id, static_cast<i32>(0x81020304));
    EXPECT_EQ(r.type, rcon::kAuth);
    EXPECT_TRUE(r.has_text);
    EXPECT_EQ(r.text, "pass");
}

TEST(Rcon, APacketInPiecesIsOnePacket) {
    const std::string in = packet(7, 2, "list");
    rcon::Request r;
    usize used = 0;
    for (usize n = 0; n < in.size(); ++n) EXPECT_EQ(read(in.substr(0, n), r, used), rcon::Read::kMore) << n;
    EXPECT_EQ(read(in, r, used), rcon::Read::kPacket);
}

TEST(Rcon, SeveralInOnePieceAreSeveral) {
    std::string in = packet(1, 3, "a") + packet(2, 2, "bc") + packet(3, 0, "");
    std::vector<std::string> texts;
    std::vector<i32> ids;
    rcon::Request r;
    usize used = 0;
    while (read(in, r, used) == rcon::Read::kPacket) {
        texts.emplace_back(r.text);
        ids.push_back(r.id);
        in.erase(0, used);
    }
    EXPECT_TRUE(in.empty());
    EXPECT_EQ(texts, (std::vector<std::string>{"a", "bc", ""}));
    EXPECT_EQ(ids, (std::vector<i32>{1, 2, 3}));
}

TEST(Rcon, ALengthThatLiesIsNoPacket) {
    rcon::Request r;
    usize used = 0;
    for (const i32 size : {0, -1, INT32_MAX, INT32_MIN, 1, 7, 1457})
        EXPECT_EQ(read(le(size) + std::string(2000, '\0'), r, used), rcon::Read::kBad) << size;
    // (At once, and not when as much has come as it says.)
    EXPECT_EQ(read(le(INT32_MAX), r, used), rcon::Read::kBad);
    // The longest that vanilla reads, and what somebody who is let in may say.
    EXPECT_EQ(read(packet(1, 2, std::string(1446, 'x')), r, used), rcon::Read::kPacket);
    EXPECT_EQ(r.text.size(), 1446u);
    EXPECT_EQ(read(packet(1, 2, std::string(1447, 'x')), r, used), rcon::Read::kBad);
    EXPECT_EQ(read(packet(1, 2, std::string(32500, 'x')), r, used, rcon::kMostKnown), rcon::Read::kPacket);
    EXPECT_EQ(read(packet(1, 2, std::string(32501, 'x')), r, used, rcon::kMostKnown), rcon::Read::kBad);
}

// PktUtils.stringFromByteArray: up to the first nought, and never the last byte of what was read.
TEST(Rcon, WhereTheTextEnds) {
    const auto text = [](const std::string& body) {
        const std::string in = le(static_cast<i32>(body.size()) + 8) + le(1) + le(2) + body;
        rcon::Request r;
        usize used = 0;
        EXPECT_EQ(read(in, r, used), rcon::Read::kPacket);
        EXPECT_EQ(used, in.size());
        return r.has_text ? "'" + std::string(r.text) + "'" : "none";
    };
    EXPECT_EQ(text(""), "none");
    EXPECT_EQ(text("x"), "''");
    EXPECT_EQ(text("list"), "'lis'");
    EXPECT_EQ(text("a\0b\0\0"s), "'a'");
}

TEST(Rcon, AnAnswerIsCutIntoPacketsOf4096Characters) {
    const auto cut = [](const std::string& text) {
        std::string out;
        rcon::put_answer(out, 9, text);
        std::vector<std::string> parts;
        while (out.size() >= 14) {
            const u32 size = load_le<u32>(out.data());
            EXPECT_EQ(out.substr(4, 8), le(9) + le(0));
            EXPECT_EQ(out.substr(4 + size - 2, 2), "\0\0"s);
            parts.push_back(out.substr(12, size - 10));
            out.erase(0, 4 + size);
        }
        EXPECT_TRUE(out.empty());
        return parts;
    };
    EXPECT_EQ(cut(""), std::vector<std::string>{""});
    EXPECT_EQ(cut("no"), std::vector<std::string>{"no"});
    EXPECT_EQ(cut(std::string(4096, 'a')), std::vector<std::string>{std::string(4096, 'a')});
    EXPECT_EQ(cut(std::string(4097, 'a')), (std::vector<std::string>{std::string(4096, 'a'), "a"}));
    // Characters, not bytes: a letter of two bytes is one, a face of four is two - and is not cut in half.
    std::string umlauts, faces;
    for (u32 i = 0; i < 4100; ++i) umlauts += "\xC3\xA4";
    EXPECT_EQ(cut(umlauts), (std::vector<std::string>{umlauts.substr(0, 8192), umlauts.substr(8192)}));
    faces = std::string(4095, 'a') + "\xF0\x9F\x98\x80" + "b";
    EXPECT_EQ(cut(faces), (std::vector<std::string>{std::string(4095, 'a'),
                                                    "\xF0\x9F\x98\x80"
                                                    "b"}));
    faces = std::string(4094, 'a') + "\xF0\x9F\x98\x80" + "b";
    EXPECT_EQ(cut(faces), (std::vector<std::string>{std::string(4094, 'a') + "\xF0\x9F\x98\x80", "b"}));
}

TEST(Rcon, ASecretIsTheWholeOfIt) {
    EXPECT_TRUE(rcon::same_secret("secret", "secret"));
    for (const char* wrong : {"", "s", "secre", "secrets", "secretsecret", "Secret", "secreT"})
        EXPECT_FALSE(rcon::same_secret(wrong, "secret")) << wrong;
    EXPECT_FALSE(rcon::same_secret("", ""));
}

TEST(Rcon, TheDoorIsShutForLongerAndLonger) {
    constexpr u64 kSecond = 1'000'000'000ull;
    rcon::Door door;
    const Uuid one{0, 0xFFFF'7F000001ull}, other{0, 0xFFFF'7F000002ull};
    u64 now = 1000 * kSecond;
    for (u32 i = 1; i < rcon::Door::kFree; ++i) {
        door.wrong(one, now);
        EXPECT_LE(door.opens_at(one), now) << i;
    }
    for (const u64 waits : {1, 2, 4, 8, 16, 16, 16}) {
        door.wrong(one, now);
        EXPECT_EQ(door.opens_at(one), now + waits * kSecond);
        EXPECT_EQ(door.opens_at(other), 0u);
        now += waits * kSecond;
    }
    door.right(one);
    EXPECT_EQ(door.opens_at(one), 0u);
    // A network of 64 bits is one address of IPv6; and nothing is kept for ever, nor of everybody.
    for (u32 i = 0; i < rcon::Door::kFree; ++i) door.wrong({0x20010DB800000000ull, i}, now);
    EXPECT_GT(door.opens_at({0x20010DB800000000ull, 99}), now);
    EXPECT_EQ(door.opens_at({0x20010DB800000001ull, 0}), 0u);
    door.wrong(other, now + rcon::Door::kForgottenNs + 1);
    EXPECT_EQ(door.opens_at({0x20010DB800000000ull, 99}), 0u);
    for (u32 i = 0; i < 5000; ++i) door.wrong({0, 0xFFFF'0A000000ull + i}, now + i);
    EXPECT_EQ(door.opens_at({0, 0xFFFF'0A000000ull}), 0u);
}

// ---------------------------------------------------------------------------- the query

TEST(Query, AQuestionIsReadByItsLength) {
    query::Question q = query::read(bytes("\xFE\xFD\x09\x01\x02\x03\x04"s));
    EXPECT_EQ(q.asks, query::Asks::kChallenge);
    EXPECT_EQ(std::vector<u8>(q.ident, q.ident + 4), (std::vector<u8>{1, 2, 3, 4}));
    q = query::read(bytes("\xFE\xFD\0\x01\x02\x03\x04\0\x91\x29\x5B"s));
    EXPECT_EQ(q.asks, query::Asks::kStatus);
    EXPECT_EQ(q.token, 9513307);
    EXPECT_EQ(query::read(bytes("\xFE\xFD\0\x01\x02\x03\x04\0\x91\x29\x5B\0\0\0\0"s)).asks, query::Asks::kRules);
    EXPECT_EQ(query::read(bytes("\xFE\xFD\0\x01\x02\x03\x04\0\x91\x29\x5B\0\0\0"s)).asks, query::Asks::kStatus);
    for (const std::string& no : {""s, "\xFE\xFD\x09"s, "\xFE\xFD\x09\x01\x02\x03"s, "\xFE\xFE\x09\x01\x02\x03\x04"s,
                                  "\xFE\xFD\x01\x01\x02\x03\x04"s, "\xFE\xFD\0\x01\x02\x03\x04\0\x91\x29"s})
        EXPECT_EQ(query::read(bytes(no)).asks, query::Asks::kNothing);
}

TEST(Query, TheAnswersAreVanillas) {
    const u8 ident[4] = {1, 2, 3, 4};
    query::Server s;
    s.motd = "A Minecraft Server", s.world = "world", s.version = "26.3", s.host_ip = "127.0.0.1";
    s.max_players = 20, s.port = 25565;
    EXPECT_EQ(query::challenge(ident, 9513307), "\x09\x01\x02\x03\x04"s + "9513307\0"s);
    EXPECT_EQ(query::status(ident, s, 2),
              "\0\x01\x02\x03\x04"s + "A Minecraft Server\0SMP\0world\0"s + "2\0"s + "20\0"s + "\xDD\x63"s + "127.0.0.1\0"s);
    EXPECT_EQ(query::rules(ident, s, {"Zoe", "Adam"}),
              "\0\x01\x02\x03\x04"s + "splitnum\0\x80\0"s + "hostname\0A Minecraft Server\0"s + "gametype\0SMP\0"s +
                  "game_id\0MINECRAFT\0"s + "version\0"s + "26.3\0"s + "plugins\0\0"s + "map\0world\0"s + "numplayers\0"s +
                  "2\0"s + "maxplayers\0"s + "20\0"s + "hostport\0"s + "25565\0"s + "hostip\0"s + "127.0.0.1\0"s + "\0\x01"s +
                  "player_\0\0"s + "Zoe\0Adam\0\0"s);
    EXPECT_LE(query::rules(ident, s, std::vector<std::string>(100000, "Somebody")).size(), 65507u);
}

TEST(Query, ATokenIsOfOneAddressAndRunsOut) {
    const query::Tokens tokens, others;
    const Uuid one{0, 0xFFFF'7F000001ull}, two{0, 0xFFFF'7F000002ull};
    constexpr u64 kStep = query::Tokens::kStepNs;
    const u64 now = 7 * kStep + 5;
    const i32 token = tokens.make(one, 1000, now);
    EXPECT_GE(token, 0);
    EXPECT_LT(token, 1 << 24);
    EXPECT_TRUE(tokens.holds(token, one, 1000, now));
    EXPECT_TRUE(tokens.holds(token, one, 1000, now + kStep));
    EXPECT_FALSE(tokens.holds(token, one, 1000, now + 2 * kStep));
    // (One in sixteen million is the same by chance: of three askers, all three are not.)
    EXPECT_FALSE(tokens.holds(token, two, 1000, now) && tokens.holds(token, one, 1001, now) &&
                 others.holds(token, one, 1000, now));
}

// ---------------------------------------------------------------------------- what it is set to

TEST(RemoteConsoleSettings, ThePasswordIsWhatVanillaReadsInTheFile) {
    TempDir tmp;
    const std::string path = tmp.path + "/server.properties";
    std::ofstream(path) << "enable-rcon=true\nrcon.port=0\nrcon.password=a\\:b\\=c\\\\d\\u00e4\\uD83D\\uDE00\n"
                           "broadcast-rcon-to-ops=false\nbroadcast-console-to-ops=false\nenable-query=true\nquery.port=99999\n";
    server::Settings s;
    EXPECT_FALSE(s.enable_rcon || s.enable_query);
    EXPECT_TRUE(s.broadcast_rcon_to_ops && s.broadcast_console_to_ops);
    EXPECT_EQ(s.rcon_port, 25575);
    EXPECT_EQ(s.query_port, 25565);
    std::string err;
    ASSERT_TRUE(server::load_properties(path, s, err)) << err;
    EXPECT_EQ(s.rcon_password, "a:b=c\\d\xC3\xA4\xF0\x9F\x98\x80");
    EXPECT_TRUE(s.enable_rcon && s.enable_query);
    EXPECT_FALSE(s.broadcast_rcon_to_ops || s.broadcast_console_to_ops);
    EXPECT_EQ(s.rcon_port, 0);
    EXPECT_EQ(s.query_port, 99999);
}

// ---------------------------------------------------------------------------- the thread

TEST(RemoteConsole, WithoutAPortOrAPasswordThereIsNone) {
    base::Bell bell;
    server::Settings s;
    s.bind_ip = "127.0.0.1";
    const auto ports = [&] {
        server::RemoteConsole remote;
        remote.start(s, &bell);
        return std::pair{remote.rcon_port(), remote.query_port()};
    };
    const std::pair<u16, u16> none{0, 0};
    s.rcon_port = s.query_port = 0;
    s.rcon_password = "x";
    EXPECT_EQ(ports(), none);  // (neither is switched on)
    s.enable_rcon = s.enable_query = true;
    EXPECT_EQ(ports(), none);
    s.rcon_port = s.query_port = 65536;
    EXPECT_EQ(ports(), none);
    s.enable_query = false;
    s.rcon_password.clear();
    server::RemoteConsole remote;
    s.rcon_port = 0;
    remote.start(s, &bell, true);
    EXPECT_EQ(remote.rcon_port(), 0);
}

#if !defined(_WIN32)
namespace {

struct Rig {
    server::Settings s;
    base::Bell bell;
    server::RemoteConsole remote;

    Rig() {
        s.bind_ip = "127.0.0.1";
        s.enable_rcon = s.enable_query = true;
        s.rcon_port = s.query_port = 0;
        s.rcon_password = "secret";
        remote.start(s, &bell, true);
    }
    // The hub: the next line, once it is there.
    server::cmd::ConsoleLine line() {
        server::cmd::ConsoleLine got;
        const u64 until = base::now_ns() + 10 * base::kNsPerSec;
        for (;;) {
            const u32 seen = bell.seen();
            if (remote.next(got)) return got;
            if (base::now_ns() > until) {
                ADD_FAILURE() << "no line came";
                return got;
            }
            bell.sleep(seen, base::kNsPerSec);
        }
    }
};

struct Admin {
    int fd;
    std::string read;  // what came and was not looked at

    explicit Admin(u16 port, const char* from = "127.0.0.1") : fd(::socket(AF_INET, SOCK_STREAM, 0)) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        ::inet_pton(AF_INET, from, &a.sin_addr);
        ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
        a.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        EXPECT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
    }
    ~Admin() { ::close(fd); }
    Admin(const Admin&) = delete;
    Admin& operator=(const Admin&) = delete;

    void send(const std::string& s) { EXPECT_EQ(::send(fd, s.data(), s.size(), MSG_NOSIGNAL), static_cast<ssize_t>(s.size())); }
    // The next `n` bytes; fewer: the connection was closed, or ten seconds have passed.
    std::string take(usize n) {
        while (read.size() < n) {
            pollfd p{fd, POLLIN, 0};
            char buf[8192];
            if (::poll(&p, 1, 10'000) <= 0) break;
            const ssize_t got = ::recv(fd, buf, sizeof buf, 0);
            if (got <= 0) break;
            read.append(buf, static_cast<usize>(got));
        }
        const std::string out = read.substr(0, n);
        read.erase(0, out.size());
        return out;
    }
    std::string answer() {
        const std::string size = take(4);
        return size.size() < 4 ? "closed" : size + take(load_le<u32>(size.data()));
    }
    bool closed() { return take(1).empty(); }
};

text::Text words(const std::string& s) { return text::Text::literal(s); }

}  // namespace

TEST(RemoteConsole, NobodyIsHeardWithoutThePassword) {
    Rig rig;
    Admin a(rig.remote.rcon_port());
    a.send(packet(5, 2, "stop"));
    EXPECT_EQ(a.answer(), packet(-1, 2, ""));
    a.send(packet(6, 3, "wrong"));
    EXPECT_EQ(a.answer(), packet(-1, 2, ""));
    a.send(packet(7, 0, "x"));
    EXPECT_EQ(a.answer(), packet(7, 0, "Unknown request 0"));
    a.send(packet(8, -2, "x"));
    EXPECT_EQ(a.answer(), packet(8, 0, "Unknown request fffffffe"));
    a.send(packet(9, 3, "secret"));
    EXPECT_EQ(a.answer(), packet(9, 2, ""));
    // ...and one that is wrong takes it away again.
    a.send(packet(10, 3, "Secret"));
    EXPECT_EQ(a.answer(), packet(-1, 2, ""));
    a.send(packet(11, 2, "stop"));
    EXPECT_EQ(a.answer(), packet(-1, 2, ""));
    server::cmd::ConsoleLine line;
    EXPECT_FALSE(rig.remote.next(line));
}

TEST(RemoteConsole, ALineIsAnsweredWhenTheLastOfItHasGone) {
    Rig rig;
    Admin a(rig.remote.rcon_port()), b(rig.remote.rcon_port());
    a.send(packet(1, 3, "secret") + packet(2, 2, "first") + packet(3, 2, "second"));  // (all in one piece)
    EXPECT_EQ(a.answer(), packet(1, 2, ""));
    server::cmd::ConsoleLine first = rig.line();
    EXPECT_EQ(first.line, "first");
    ASSERT_TRUE(first.listener);
    // Another connection is not held up by it, and what each is told is its own.
    b.send(packet(1, 3, "secret"));
    EXPECT_EQ(b.answer(), packet(1, 2, ""));
    b.send(packet(4, 2, "other"));
    server::cmd::ConsoleLine other = rig.line();
    EXPECT_EQ(other.line, "other");
    first.listener->hear(words("One."));
    other.listener->hear(words("B"));
    other.listener.reset();
    EXPECT_EQ(b.answer(), packet(4, 0, "B"));
    // A copy of its source is held on: the answer is what all of them were told, one straight behind the other.
    std::shared_ptr<server::cmd::Listener> held = first.listener;
    first.listener.reset();
    std::thread([held = std::move(held)]() mutable {
        held->hear(words("Two."));
        held.reset();
    }).join();
    EXPECT_EQ(a.answer(), packet(2, 0, "One.Two."));
    server::cmd::ConsoleLine second = rig.line();
    EXPECT_EQ(second.line, "second");
    second.listener.reset();
    EXPECT_EQ(a.answer(), packet(3, 0, ""));
}

TEST(RemoteConsole, WhoSendsHalfAPacketHoldsNobodyUp) {
    Rig rig;
    Admin slow(rig.remote.rcon_port()), quick(rig.remote.rcon_port());
    const std::string in = packet(1, 3, "secret");
    slow.send(in.substr(0, 9));
    quick.send(in);
    EXPECT_EQ(quick.answer(), packet(1, 2, ""));
    slow.send(in.substr(9));
    EXPECT_EQ(slow.answer(), packet(1, 2, ""));
    // What is no packet closes its own connection and no other.
    slow.send(le(-1));
    EXPECT_TRUE(slow.closed());
    quick.send(packet(2, 9, ""));
    EXPECT_EQ(quick.answer(), packet(2, 0, "Unknown request 9"));
}

TEST(RemoteConsole, ThePlacesOfStrangersAreTheirOwn) {
    Rig rig;
    Admin known(rig.remote.rcon_port()), honest(rig.remote.rcon_port());
    known.send(packet(1, 3, "secret"));
    EXPECT_EQ(known.answer(), packet(1, 2, ""));
    honest.send(packet(1, 0, ""));
    EXPECT_EQ(honest.answer(), packet(1, 0, "Unknown request 0"));
    // Somebody opens more of them than there are, from another address: the first of its own is what goes.
    std::vector<std::unique_ptr<Admin>> many;
    for (u32 i = 0; i < 40; ++i) many.push_back(std::make_unique<Admin>(rig.remote.rcon_port(), "127.0.0.2"));
    EXPECT_TRUE(many[0]->closed());
    many.back()->send(packet(1, 0, ""));
    EXPECT_EQ(many.back()->answer(), packet(1, 0, "Unknown request 0"));
    honest.send(packet(2, 3, "secret"));
    EXPECT_EQ(honest.answer(), packet(2, 2, ""));
    known.send(packet(2, 0, ""));
    EXPECT_EQ(known.answer(), packet(2, 0, "Unknown request 0"));
}

TEST(RemoteConsole, WhatWasAnsweredIsReadWhenItStops) {
    Rig rig;
    Admin a(rig.remote.rcon_port()), b(rig.remote.rcon_port());
    for (Admin* const who : {&a, &b}) {
        who->send(packet(1, 3, "secret"));
        EXPECT_EQ(who->answer(), packet(1, 2, ""));
    }
    a.send(packet(2, 2, "stop") + packet(3, 2, ""));  // (what is behind it is not read any more)
    b.send(packet(2, 2, "never"));
    server::cmd::ConsoleLine lines[2] = {rig.line(), rig.line()};
    server::cmd::ConsoleLine& stop = lines[lines[0].line == "stop" ? 0 : 1];
    EXPECT_EQ(stop.line, "stop");
    const std::string said(100'000, 'x');
    stop.listener->hear(words(said));
    stop.listener.reset();
    rig.remote.stop();
    std::string all;
    for (usize i = 0; i < said.size(); i += 4096) all += packet(2, 0, said.substr(i, 4096));
    EXPECT_EQ(a.take(all.size()), all);
    EXPECT_TRUE(a.closed());
    EXPECT_TRUE(b.closed());  // (nobody has answered it, and it is not waited for)
    // The line that is still held lets go when there is no remote console any more.
}

TEST(RemoteConsole, TheQueryAnswersWhoBringsItsToken) {
    Rig rig;
    ASSERT_TRUE(rig.remote.tells_names());
    rig.remote.set_names({"Zoe", "Adam"});
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(rig.remote.query_port());
    ::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
    ASSERT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to), 0);
    const auto ask = [&](const std::string& s) { ::send(fd, s.data(), s.size(), 0); };
    const auto answer = [&] {
        pollfd p{fd, POLLIN, 0};
        char buf[4096];
        const ssize_t got = ::poll(&p, 1, 10'000) > 0 ? ::recv(fd, buf, sizeof buf, 0) : 0;
        return std::string(buf, static_cast<usize>(std::max<ssize_t>(got, 0)));
    };
    ask("\xFE\xFD\0\x01\x02\x03\x04\0\0\0\0"s);  // (no token of this server's: what comes next is the answer to the next)
    ask("\xFE\xFD\x09\x01\x02\x03\x04"s);
    const std::string challenge = answer();
    ASSERT_EQ(challenge.substr(0, 5), "\x09\x01\x02\x03\x04");
    u8 token[4];
    store_be32(token, static_cast<u32>(std::stoi(challenge.substr(5))));
    const std::string question = "\xFE\xFD\0\x01\x02\x03\x04"s + std::string(reinterpret_cast<char*>(token), 4);
    ask(question);
    std::string status = answer();
    EXPECT_NE(status.find("\0SMP\0world\0"s + "2\0"s), std::string::npos);
    ask(question + "\0\0\0\0"s);
    const std::string rules = answer();
    EXPECT_TRUE(rules.ends_with("player_\0\0Zoe\0Adam\0\0"s));
    // Five seconds the same - but for whose it is -, while the short one says what is.
    rig.remote.set_names({"Zoe"});
    ask("\xFE\xFD\0\x05\x06\x07\x08"s + std::string(reinterpret_cast<char*>(token), 4) + "\0\0\0\0"s);
    EXPECT_EQ(answer(), "\0\x05\x06\x07\x08"s + rules.substr(5));
    ask(question);
    EXPECT_NE(answer().find("\0SMP\0world\0"s + "1\0"s), std::string::npos);
    ::close(fd);
}
#endif
