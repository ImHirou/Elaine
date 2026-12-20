// SPDX-License-Identifier: GPL-3.0-or-later
// The hub (server/hub.hpp) with games that the test plays, and the reactor's ports (net/reactor.hpp)
// with a connection that is a socket of the test's own: who is told what, in which order, when a
// connection is handed from one owner to the next - and how a server that stands begins its loops.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "net/reactor.hpp"
#include "server/hub.hpp"
#include "server/mail.hpp"
#include "server/prelogin.hpp"
#include "server/setting.hpp"
#include "server/travel.hpp"
#include "server/world_info.hpp"
#include "temp_dir.hpp"

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace server;

namespace {

struct Got {
    MailKind kind;
    std::vector<u8> bytes;
    std::unique_ptr<Parcel> parcel;
};

std::vector<Got> read_mail(Mail::Box& box, u32 before = Mail::kEverything) {
    std::vector<Got> out;
    box.read(kHub, before, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
        out.push_back({kind, std::vector<u8>(bytes.begin(), bytes.end()), std::move(parcel)});
    });
    return out;
}

template <class T>
std::vector<u8> setting(Setting which, u32 from, const T& value, Uuid key = {}, std::string_view tail = {}) {
    SetHeader h{};
    h.setting = which;
    h.from = static_cast<u8>(from);
    h.key_hi = key.hi, h.key_lo = key.lo;
    std::vector<u8> out(sizeof h + sizeof value + tail.size());
    std::memcpy(out.data(), &h, sizeof h);
    std::memcpy(out.data() + sizeof h, &value, sizeof value);
    if (!tail.empty()) std::memcpy(out.data() + sizeof h + sizeof value, tail.data(), tail.size());
    return out;
}

// What a game hears of a setting that is a number.
struct Word {
    Setting setting;
    u32 from;
    i64 value;
};
std::vector<Word> words(std::vector<Got>& got) {
    std::vector<Word> out;
    for (const Got& g : got) {
        if (g.kind != MailKind::kSet || g.bytes.size() != sizeof(SetHeader) + sizeof(i64)) continue;
        SetHeader h;
        i64 value;
        std::memcpy(&h, g.bytes.data(), sizeof h);
        std::memcpy(&value, g.bytes.data() + sizeof h, sizeof value);
        out.push_back({h.setting, h.from, value});
    }
    return out;
}

Pace standing() {
    Pace pace{};
    pace.frozen = 1;
    pace.told = Pace::kState;
    return pace;
}

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// A hub and two games, which are the test's: it mails as they would, and reads what they are mailed.
struct Rig {
    TempDir tmp;
    Settings s;
    WorldInfo info;
    std::vector<std::unique_ptr<net::Reactor>> reactors;  // none
    Mail mail{3};
    std::atomic<u32> online{0};
    std::unique_ptr<Hub> hub;
    Mail::Box& one = mail.box(1);
    Mail::Box& two = mail.box(2);

    explicit Rig(bool kept = false) {
        s.ops_file = tmp.path + "/ops.json";
        if (kept) info.dir = tmp.path;
        hub = std::make_unique<Hub>(s, reactors, mail, online, nullptr, info, std::vector<Op>{});
    }
    void pass(u64 now = 1) {
        one.flush();
        two.flush();
        hub->pass(now);
    }
};

}  // namespace

// ---------------------------------------------------------------------------- what the server is set to

TEST(Hub, ASettingGoesToEveryGameInTheOrderTheHubHeardIt) {
    Rig rig;
    rig.two.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 2, i64{1}));
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kDifficulty, 1, i64{3}));
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kRandomTickSpeed, 1, i64{0}));
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        std::vector<Got> got = read_mail(*game);
        const std::vector<Word> heard = words(got);
        ASSERT_EQ(heard.size(), 3u);
        // (One pass reads game 1's mail, then game 2's: that is the order, for every game.)
        EXPECT_EQ(heard[0].setting, Setting::kDifficulty);
        EXPECT_EQ(heard[0].from, 1u);
        EXPECT_EQ(heard[0].value, 3);
        EXPECT_EQ(heard[1].setting, Setting::kRandomTickSpeed);
        EXPECT_EQ(heard[1].from, 1u);
        EXPECT_EQ(heard[2].setting, Setting::kDifficulty);
        EXPECT_EQ(heard[2].from, 2u);
        EXPECT_EQ(heard[2].value, 1);
    }
}

// The hub says who changed it, whatever the sender wrote.
TEST(Hub, TheHubSaysWhoseChangeItIs) {
    Rig rig;
    rig.two.send(kHub, MailKind::kSet, setting(Setting::kIdleTimeout, 1 /* not so */, i64{5}));
    rig.pass();
    std::vector<Got> got = read_mail(rig.one);
    const std::vector<Word> heard = words(got);
    ASSERT_EQ(heard.size(), 1u);
    EXPECT_EQ(heard[0].from, 2u);
}

TEST(Hub, AnOperatorIsTheHubsToWrite) {
    Rig rig;
    const Uuid alice{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    OpValue op{};
    op.op = 1, op.level = 3;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kOperator, 1, op, alice, "alice"));
    rig.pass();
    std::vector<Op> ops;
    load_ops(rig.s.ops_file, ops);
    ASSERT_EQ(ops.size(), 1u);
    EXPECT_EQ(ops[0].uuid, alice);
    EXPECT_EQ(ops[0].name, "alice");
    EXPECT_EQ(ops[0].level, 3);
    EXPECT_EQ(read_mail(rig.two).size(), 1u);  // the other game hears it
    EXPECT_EQ(read_mail(rig.one).size(), 1u);  // ...and the one that said it, that the hub has
    op = {};
    rig.two.send(kHub, MailKind::kSet, setting(Setting::kOperator, 2, op, alice, "alice"));
    rig.pass();
    load_ops(rig.s.ops_file, ops);
    EXPECT_TRUE(ops.empty());
}

TEST(Hub, WorldJsonIsTheHubsToWrite) {
    Rig rig(true);
    WorldSpawn spawn{};
    spawn.has = true;
    spawn.pos[0] = 1, spawn.pos[1] = 2, spawn.pos[2] = 3;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kWorldSpawn, 1, spawn));
    auto state = std::make_unique<WorldState>();
    state->kept.time.game_time = 4321;
    state->kept.last_map = 6;
    rig.one.send(kHub, MailKind::kWorld, {}, std::move(state));
    rig.one.send(kHub, MailKind::kStopped);
    rig.two.send(kHub, MailKind::kStopped);
    rig.one.flush();
    rig.two.flush();
    const std::atomic<bool> stop{false};
    rig.hub->run(stop);  // every game has stopped: until what they handed over is written
    std::string json = slurp(rig.tmp.path + "/world.json");
    std::erase_if(json, [](char c) { return c == ' ' || c == '\n'; });
    EXPECT_NE(json.find("\"spawn\":[1,2,3]"), std::string::npos) << json;
    EXPECT_NE(json.find("\"game\":4321"), std::string::npos) << json;
    EXPECT_NE(json.find("\"last_map\":6"), std::string::npos) << json;
}

// ---------------------------------------------------------------------------- conducting

// A server that stands: every game's loop begins when every game has ended the one before -
// and what the hub mails during a loop is read by the next.
TEST(Hub, AFrozenServerBeginsEveryLoopTogether) {
    Rig rig;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 0u);  // game 2 is still in its loop
    EXPECT_EQ(rig.two.begun(), 0u);
    // Game 2 paces itself yet: it reads everything, hears that the server stands, and ends its loop.
    EXPECT_EQ(read_mail(rig.two).size(), 1u);
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
    EXPECT_EQ(read_mail(rig.one, rig.one.begun()).size(), 1u);  // (its own change, come back)
    // In loop 1 game 1 changes the rate. Game 2 may look as often as it likes: that is loop 2's.
    rig.one.set_loop(1), rig.two.set_loop(1);
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kTickRate, 1, i64{7}));
    rig.pass();
    EXPECT_TRUE(read_mail(rig.two, rig.two.begun()).empty());
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.two.begun(), 1u);  // game 1 has not ended
    EXPECT_TRUE(read_mail(rig.two, rig.two.begun()).empty());
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 2u);
    EXPECT_EQ(rig.two.begun(), 2u);
    std::vector<Got> got = read_mail(rig.two, rig.two.begun());
    const std::vector<Word> heard = words(got);
    ASSERT_EQ(heard.size(), 1u);
    EXPECT_EQ(heard[0].setting, Setting::kTickRate);
    EXPECT_EQ(heard[0].value, 7);
}

// ...and not before the slowest of them is due.
TEST(Hub, ALoopBeginsWhenTheLastOfThemIsDue) {
    Rig rig;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{1000});
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{1500});
    rig.pass(900);
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.hub->next_begin(), 1500u);
    rig.pass(1200);
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.two.begun(), 0u);
    rig.pass(1500);
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
    EXPECT_EQ(rig.hub->next_begin(), 0u);
}

// Nobody leads - the hub has not heard that the server stands, or it runs again: a game that
// waits all the same is begun by itself, when it is due.
TEST(Hub, AGameThatWaitsIsBegunByItselfWhenNobodyLeads) {
    Rig rig;
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{2000});
    rig.pass(1000);
    EXPECT_EQ(rig.one.begun(), 0u);
    EXPECT_EQ(rig.hub->next_begin(), 2000u);
    rig.pass(2000);
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 0u);
    // The server stood, and runs again: the hub hears it from game 1, and game 2 - which ended a
    // loop as one that stands - is not held for game 1, which waits no more.
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.pass(2100);
    Pace running{};
    running.told = Pace::kState;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, running));
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass(2200);
    EXPECT_NE(rig.two.begun(), 0u);
    // What it reads then is that the server runs.
    std::vector<Got> got = read_mail(rig.two, rig.two.begun());
    ASSERT_EQ(got.size(), 2u);
    Pace last;
    std::memcpy(&last, got[1].bytes.data() + sizeof(SetHeader), sizeof last);
    EXPECT_EQ(last.frozen, 0);
}

// A sprint is led as a game that stands is: its ticks are every game's, one after the other.
TEST(Hub, ASprintIsLed) {
    Rig rig;
    Pace sprint{};
    sprint.scheduled_sprint_ticks = sprint.remaining_sprint_ticks = 3;
    sprint.sprint_by = 1;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, sprint));
    rig.one.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 0u);
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{0});
    rig.pass();
    EXPECT_EQ(rig.one.begun(), 1u);
    EXPECT_EQ(rig.two.begun(), 1u);
}

// ---------------------------------------------------------------------------- stopping

TEST(Hub, StopIsToldToEveryGameAndTheHubIsDoneWhenAllHaveStopped) {
    Rig rig;
    rig.one.send(kHub, MailKind::kStopAsked);  // `/stop`, in game 1
    rig.pass();
    for (Mail::Box* game : {&rig.one, &rig.two}) {
        const std::vector<Got> got = read_mail(*game);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0].kind, MailKind::kStop);
    }
    EXPECT_FALSE(rig.hub->done());
    rig.one.send(kHub, MailKind::kStopped);
    rig.pass();
    EXPECT_FALSE(rig.hub->done());
    rig.two.send(kHub, MailKind::kStopped);
    rig.pass();
    EXPECT_TRUE(rig.hub->done());
}

// A game that waits to be led reads that the server stops: it is begun for it, due or not.
TEST(Hub, AGameThatWaitsIsBegunToReadThatTheServerStops) {
    Rig rig;
    rig.one.send(kHub, MailKind::kSet, setting(Setting::kPace, 1, standing()));
    rig.two.send_as(kHub, MailKind::kLoopEnded, LoopEnded{1u << 30});
    rig.pass(1);
    EXPECT_EQ(rig.two.begun(), 0u);
    rig.one.send(kHub, MailKind::kStopAsked);
    rig.pass(2);
    ASSERT_NE(rig.two.begun(), 0u);
    const std::vector<Got> got = read_mail(rig.two, rig.two.begun());
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[1].kind, MailKind::kStop);
}

#if !defined(_WIN32)

// ---------------------------------------------------------------------------- a connection of the test's own

namespace {

std::vector<u8> frame(std::span<const u8> body) {  // a packet as it is on the wire, uncompressed: varint length, body
    std::vector<u8> out;
    u32 n = static_cast<u32>(body.size());
    do {
        u8 b = n & 0x7F;
        n >>= 7;
        out.push_back(static_cast<u8>(b | (n ? 0x80 : 0)));
    } while (n);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
std::vector<u8> frame(std::string_view body) { return frame({reinterpret_cast<const u8*>(body.data()), body.size()}); }

struct Client {
    int fd = -1;
    explicit Client(u16 port) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(fd, reinterpret_cast<const sockaddr*>(&to), sizeof to) != 0) hang_up();
        const timeval five{5, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &five, sizeof five);
        const int on = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    ~Client() { hang_up(); }
    void hang_up() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    void send(const std::vector<u8>& bytes) const {
        ASSERT_EQ(::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL), static_cast<ssize_t>(bytes.size()));
    }
    // The next `n` bytes; fewer: the server hung up, or said nothing for five seconds.
    std::string read(usize n) const {
        std::string out(n, '\0');
        usize got = 0;
        while (got < n) {
            const ssize_t r = ::recv(fd, out.data() + got, n - got, 0);
            if (r <= 0) break;
            got += static_cast<usize>(r);
        }
        out.resize(got);
        return out;
    }
    // Everything the server sends until it hangs up.
    bool read_to_the_end(std::string& out) const {
        char buf[512];
        for (;;) {
            const ssize_t r = ::recv(fd, buf, sizeof buf, 0);
            if (r == 0) return true;
            if (r < 0) return false;
            out.append(buf, static_cast<usize>(r));
        }
    }
};

// Whoever sends a frame is in play, and the frame is what its login said.
struct Sink final : net::PreSink {
    void on_open(net::Reactor&, net::Conn&) override {}
    void on_frame(net::Reactor& r, net::Conn& c, std::span<const u8> body) override { r.promote_to_play(c, body); }
    void on_close(net::Reactor&, net::Conn&) override {}
};

struct Record {
    net::InHeader h{};
    std::vector<u8> payload;
    std::string text() const { return {reinterpret_cast<const char*>(payload.data()), payload.size()}; }
};

// A reactor on a thread, listening on a port of the system's choosing.
struct Net {
    Sink sink;
    std::vector<std::unique_ptr<net::Reactor>> reactors;
    std::thread thread;

    explicit Net(u32 owners, base::Bell* hub_bell = nullptr) {
        net::ReactorConfig rc;
        rc.bind_ip = "127.0.0.1";
        rc.port = 0;
        rc.max_conns = 16;
        rc.recv_bufs = 64;
        rc.owners = owners;
        reactors.push_back(std::make_unique<net::Reactor>(rc, sink, 0));
        std::string err;
        if (!reactors[0]->listen(err)) ADD_FAILURE() << err;
        if (hub_bell) reactors[0]->set_bell(net::kHubOwner, hub_bell);
        thread = std::thread([this] { reactors[0]->run(); });
    }
    ~Net() {
        reactors[0]->stop();
        thread.join();
    }
    net::Reactor& r() { return *reactors[0]; }

    // The next record of an owner's port, waited for (five seconds at most).
    bool next(u32 owner, Record& out) {
        const u64 until = base::now_ns() + 5 * base::kNsPerSec;
        base::SpscBytes& in = r().inbound(owner);
        for (;;) {
            const u8* rec;
            u32 n;
            if (in.front(rec, n)) {
                std::memcpy(&out.h, rec, sizeof out.h);
                out.payload.assign(rec + sizeof out.h, rec + n);
                in.pop(n);
                in.release();
                return true;
            }
            if (base::now_ns() > until) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
    bool nothing(u32 owner) {
        const u8* rec;
        u32 n;
        return !r().inbound(owner).front(rec, n);
    }
    void post(u32 owner, const net::OutMsg& m) {
        ASSERT_TRUE(r().post(owner, m));
        r().wake();
    }
};

constexpr u32 kGame = 1;

}  // namespace

// ---------------------------------------------------------------------------- the reactor's ports

TEST(ReactorPorts, AConnectionIsTheHubsFirstAndItsRecordsFollowItsOwner) {
    Net net(2);
    ASSERT_NE(net.r().port(), 0);
    Client client(net.r().port());
    client.send(frame("login"));
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Join);
    ASSERT_EQ(rec.payload.size(), sizeof(net::JoinTransport) + 5);
    EXPECT_EQ(rec.text().substr(sizeof(net::JoinTransport)), "login");
    const u32 slot = rec.h.slot, gen = rec.h.gen;

    client.send(frame("to the hub"));
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Packet);
    EXPECT_EQ(rec.text(), "to the hub");
    EXPECT_TRUE(net.nothing(kGame));

    // The hub gives it to the game: each is told, and what the connection sends is the game's.
    net.post(net::kHubOwner, {slot, gen, net::OutKind::Route, kGame, nullptr});
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_EQ(rec.h.slot, slot);
    EXPECT_EQ(rec.h.gen, gen);
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_EQ(rec.h.slot, slot);
    EXPECT_EQ(rec.h.gen, gen);
    client.send(frame("to the game"));
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Packet);
    EXPECT_EQ(rec.text(), "to the game");
    EXPECT_TRUE(net.nothing(net::kHubOwner));

    // The game writes to it, and its buffer comes back by the game's port.
    auto* buf = new base::ByteBuf;
    buf->append(reinterpret_cast<const u8*>("hello"), 5);
    buf->tag = net::buf_tag(kGame);
    net.post(kGame, {slot, gen, net::OutKind::Send, 0, buf});
    EXPECT_EQ(client.read(5), "hello");
    base::ByteBuf* back = nullptr;
    for (u32 tries = 0; tries < 5000 && !net.r().recycled(kGame).pop(back); ++tries)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(back, buf);
    delete buf;
    base::ByteBuf* none = nullptr;
    EXPECT_FALSE(net.r().recycled(net::kHubOwner).pop(none));

    // It closes: its owner is told, and no other.
    client.hang_up();
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    EXPECT_EQ(rec.h.slot, slot);
    EXPECT_TRUE(net.nothing(net::kHubOwner));
    net.post(kGame, {slot, gen, net::OutKind::Release, 0, nullptr});
}

// What a connection sends in one piece with its login is in play behind it: the hub's, until the
// hub gives the connection away - and the order of it all is the order it was sent in.
TEST(ReactorPorts, WhatFollowsTheLoginInOnePieceIsTheHubs) {
    Net net(2);
    Client client(net.r().port());
    std::vector<u8> bytes = frame("login");
    for (const std::string_view packet : {"one", "two", "three"}) {
        const std::vector<u8> more = frame(packet);
        bytes.insert(bytes.end(), more.begin(), more.end());
    }
    client.send(bytes);
    Record rec;
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Join);
    for (const std::string_view packet : {"one", "two", "three"}) {
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        EXPECT_EQ(rec.h.kind, net::InKind::Packet);
        EXPECT_EQ(rec.text(), packet);
    }
}

// A connection that has closed is routed like any other: the hub read that it left, the game is
// told that it is the game's - and gives the slot back, which only its owner can.
TEST(ReactorPorts, AConnectionThatClosedIsRoutedAllTheSame) {
    Net net(2);
    Record rec;
    u32 slot, gen;
    {
        Client client(net.r().port());
        client.send(frame("login"));
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Join);
        slot = rec.h.slot, gen = rec.h.gen;
    }
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Leave);
    net.post(net::kHubOwner, {slot, gen, net::OutKind::Route, kGame, nullptr});
    ASSERT_TRUE(net.next(net::kHubOwner, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    ASSERT_TRUE(net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    net.post(kGame, {slot, gen, net::OutKind::Release, 0, nullptr});
    // The slot is free again: sixteen more connections find room (max_conns), each with a
    // generation of its own.
    std::vector<std::unique_ptr<Client>> more;
    bool reused = false;
    for (u32 i = 0; i < 16; ++i) {
        more.push_back(std::make_unique<Client>(net.r().port()));
        more.back()->send(frame("login"));
        ASSERT_TRUE(net.next(net::kHubOwner, rec));
        ASSERT_EQ(rec.h.kind, net::InKind::Join);
        if (rec.h.slot == slot) {
            EXPECT_NE(rec.h.gen, gen);
            reused = true;
        }
    }
    EXPECT_TRUE(reused);
}

// ---------------------------------------------------------------------------- a join is the first handover

namespace {

// A server without a game: the reactor, the hub on its thread - and the test, which is the game.
struct Server {
    TempDir tmp;
    Settings s;
    WorldInfo info;
    Mail mail{2};
    std::atomic<u32> online{0};
    std::atomic<bool> stop{false};
    Net net{2, &mail.bell(kHub)};
    std::unique_ptr<Hub> hub;
    std::thread thread;
    Mail::Box& game = mail.box(kGame);

    explicit Server(u32 max_players = 4) {
        s.max_players = max_players;
        s.ops_file = tmp.path + "/ops.json";
        info.dir = tmp.path;
        info.player_dir = tmp.path + "/playerstate";
        std::filesystem::create_directories(info.player_dir);
        hub = std::make_unique<Hub>(s, net.reactors, mail, online, nullptr, info, std::vector<Op>{});
        thread = std::thread([this] { hub->run(stop); });
    }
    ~Server() {
        if (thread.joinable()) end();
    }
    // The server stops: the hub says so, the game answers that it has, and the hub's thread ends.
    void end() {
        stop.store(true);
        mail.bell(kHub).ring();
        Got got;
        while (next(got) && got.kind != MailKind::kStop) {}
        game.send(kHub, MailKind::kStopped);
        game.flush();
        thread.join();
    }
    // The game's next mail, waited for (five seconds at most).
    bool next(Got& out) {
        const u64 until = base::now_ns() + 5 * base::kNsPerSec;
        for (;;) {
            if (!pending.empty()) {
                out = std::move(pending.front());
                pending.erase(pending.begin());
                return true;
            }
            const u32 seen = game.bell().seen();
            pending = read_mail(game);
            if (!pending.empty()) continue;
            if (base::now_ns() > until) return false;
            game.bell().sleep(seen, 20 * base::kNsPerMs);
        }
    }
    std::unique_ptr<Traveller> arrival() {
        Got got;
        if (!next(got) || got.kind != MailKind::kArrival || !got.parcel) return nullptr;
        return std::unique_ptr<Traveller>(static_cast<Traveller*>(got.parcel.release()));
    }
    bool wait_online(u32 count) {
        for (u32 tries = 0; tries < 5000; ++tries) {
            if (online.load() == count) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    std::vector<Got> pending;
};

std::vector<u8> login(Uuid uuid, std::string_view name) {
    JoinInfo info;
    info.uuid = uuid;
    info.name = name;
    base::ByteBuf blob;
    encode_join(blob, info);
    return frame({blob.data, blob.len});
}

const Uuid kAlice{1, 1}, kBob{2, 2};

}  // namespace

TEST(HubJoins, APlayerIsHandedToItsGameWithItsSeatAndWhatItSent) {
    Server server;
    Client client(server.net.r().port());
    std::vector<u8> bytes = login(kAlice, "alice");
    for (const std::string_view packet : {"first", "second"}) {
        const std::vector<u8> more = frame(packet);
        bytes.insert(bytes.end(), more.begin(), more.end());
    }
    client.send(bytes);
    const std::unique_ptr<Traveller> t = server.arrival();
    ASSERT_TRUE(t);
    EXPECT_EQ(t->seat, 0u);
    EXPECT_FALSE(t->has_file);
    EXPECT_FALSE(t->closed);
    JoinInfo info;
    ASSERT_TRUE(decode_join(t->join.data(), t->join.size(), info));
    EXPECT_EQ(info.uuid, kAlice);
    EXPECT_EQ(info.name, "alice");
    // What it sent before the game had it went along, in its order.
    std::vector<std::string> strays;
    t->strays.each([&](const u8* body, u32 n) {
        strays.emplace_back(reinterpret_cast<const char*>(body), n);
        return true;
    });
    EXPECT_EQ(strays, (std::vector<std::string>{"first", "second"}));
    EXPECT_EQ(server.online.load(), 1u);
    // The connection is the game's: the reactor says so, and what follows comes to the game's port.
    Record rec;
    ASSERT_TRUE(server.net.next(kGame, rec));
    EXPECT_EQ(rec.h.kind, net::InKind::Routed);
    EXPECT_EQ((ConnId{0, rec.h.slot, rec.h.gen}), t->conn);
    client.send(frame("third"));
    ASSERT_TRUE(server.net.next(kGame, rec));
    EXPECT_EQ(rec.text(), "third");
    // It leaves: the game says so, with what is kept of it - which the hub writes.
    auto kept = std::make_unique<Bytes>();
    kept->data = {'k', 'e', 'p', 't'};
    server.game.send_as(kHub, MailKind::kLeft, Left{t->seat, t->conn}, {}, std::move(kept));
    server.game.flush();
    ASSERT_TRUE(server.wait_online(0));
    server.end();
    EXPECT_EQ(slurp(server.info.player_dir + "/00000000-0000-0001-0000-000000000001.bin"), "kept");
}

// Somebody logs in under the profile of one that is here: that one is put out by its game, and
// the newcomer is given what it left - the seat, and the file as it was written a moment ago.
TEST(HubJoins, ASecondLoginWaitsForTheFirstToLeave) {
    Server server;
    Client first(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> one = server.arrival();
    ASSERT_TRUE(one);
    Client second(server.net.r().port());
    second.send(login(kAlice, "alice"));
    Got got;
    ASSERT_TRUE(server.next(got));
    ASSERT_EQ(got.kind, MailKind::kKick);
    Kick kick;
    ASSERT_GT(got.bytes.size(), sizeof kick);
    std::memcpy(&kick, got.bytes.data(), sizeof kick);
    EXPECT_EQ(kick.conn, one->conn);
    EXPECT_EQ(std::string(got.bytes.begin() + sizeof kick, got.bytes.end()), "You logged in from another location");
    EXPECT_EQ(server.online.load(), 1u);  // (the newcomer is nobody yet)
    // The game puts the first out, and says what is kept of it.
    server.net.post(kGame, {one->conn.slot, one->conn.gen, net::OutKind::SendClose, 0, nullptr});
    auto kept = std::make_unique<Bytes>();
    kept->data = {'o', 'l', 'd'};
    server.game.send_as(kHub, MailKind::kLeft, Left{one->seat, one->conn}, {}, std::move(kept));
    server.game.flush();
    const std::unique_ptr<Traveller> two = server.arrival();
    ASSERT_TRUE(two);
    EXPECT_FALSE(two->conn == one->conn);
    EXPECT_EQ(two->seat, one->seat);
    EXPECT_TRUE(two->has_file);
    EXPECT_EQ(std::string(two->file.begin(), two->file.end()), "old");
    EXPECT_EQ(server.online.load(), 1u);
}

// A third login, while the second still waits for the first to leave: the second is turned away.
TEST(HubJoins, OfTwoThatWaitForOneProfileTheLaterStays) {
    Server server;
    Client first(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> one = server.arrival();
    ASSERT_TRUE(one);
    Client second(server.net.r().port());
    second.send(login(kAlice, "alice"));
    Got got;
    ASSERT_TRUE(server.next(got));
    ASSERT_EQ(got.kind, MailKind::kKick);
    Client third(server.net.r().port());
    third.send(login(kAlice, "alice"));
    std::string said;
    EXPECT_TRUE(second.read_to_the_end(said));  // told why, and hung up on
    EXPECT_NE(said.find("You logged in from another location"), std::string::npos);
    ASSERT_TRUE(server.next(got));
    EXPECT_EQ(got.kind, MailKind::kKick);  // (the first is asked out again: the game may have it still)
    server.game.send_as(kHub, MailKind::kLeft, Left{one->seat, one->conn});
    server.game.flush();
    const std::unique_ptr<Traveller> last = server.arrival();
    ASSERT_TRUE(last);
    EXPECT_FALSE(last->has_file);  // (the first left nothing to keep)
    // ...and it is the third's connection: what the third sends reaches the game.
    Record rec;
    while (server.net.next(kGame, rec) && !(rec.h.kind == net::InKind::Routed && rec.h.slot == last->conn.slot)) {}
    third.send(frame("it is me"));
    ASSERT_TRUE(server.net.next(kGame, rec));
    EXPECT_EQ(rec.text(), "it is me");
}

TEST(HubJoins, AFullServerTurnsANewcomerAway) {
    Server server(1);
    Client first(server.net.r().port());
    first.send(login(kAlice, "alice"));
    const std::unique_ptr<Traveller> one = server.arrival();
    ASSERT_TRUE(one);
    Client second(server.net.r().port());
    second.send(login(kBob, "bob"));
    std::string said;
    EXPECT_TRUE(second.read_to_the_end(said));
    EXPECT_NE(said.find("The server is full!"), std::string::npos);
    EXPECT_EQ(server.online.load(), 1u);
    // The seat is free when its player has left - and is the next one's.
    server.game.send_as(kHub, MailKind::kLeft, Left{one->seat, one->conn});
    server.game.flush();
    ASSERT_TRUE(server.wait_online(0));
    Client third(server.net.r().port());
    third.send(login(kBob, "bob"));
    const std::unique_ptr<Traveller> two = server.arrival();
    ASSERT_TRUE(two);
    EXPECT_EQ(two->seat, one->seat);
}

// Nobody joins a server that stops.
TEST(HubJoins, AServerThatStopsTurnsEveryoneAway) {
    Server server;
    server.game.send(kHub, MailKind::kStopAsked);
    server.game.flush();
    Got got;
    ASSERT_TRUE(server.next(got));
    EXPECT_EQ(got.kind, MailKind::kStop);
    Client late(server.net.r().port());
    late.send(login(kAlice, "alice"));
    std::string said;
    EXPECT_TRUE(late.read_to_the_end(said));
    EXPECT_NE(said.find("Server closed"), std::string::npos);
    server.game.send(kHub, MailKind::kStopped);
    server.game.flush();
    server.thread.join();
    EXPECT_EQ(server.online.load(), 0u);
}

#endif  // !_WIN32
