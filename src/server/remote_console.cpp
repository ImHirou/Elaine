// SPDX-License-Identifier: GPL-3.0-or-later
// server/remote_console.hpp. What is vanilla's here: RconThread.create and run, RconClient.run, QueryThreadGs4.create, run and
// processPacket - one thread for each connection there, and one here for all of them, which reads a stream as a stream: a packet
// in two pieces is one packet and two in one piece are two, where vanilla hangs up.
#include "server/remote_console.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "base/platform_sockets.hpp"
#include "base/spsc.hpp"
#include "nbt/snbt.hpp"
#include "net/rcon.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"
#include "server/access.hpp"

namespace server {

namespace rcon = net::rcon;
namespace query = net::query;
using base::kNsPerMs;
using base::kNsPerSec;

void cmd::Listener::hear(const text::Text& message) {
    std::string said = nbt::to_utf8(message.plain());  // (what comes out of a tag may be Java's UTF-8)
    if (UNLIKELY(proto::utf16_units(said) < 0)) said = proto::mend_utf8(said);
    const std::lock_guard<std::mutex> lock(mutex_);
    usize take = std::min(said.size(), kMostSaid - said_.size());
    while (take < said.size() && take > 0 && (static_cast<u8>(said[take]) & 0xC0) == 0x80) --take;  // (never half a letter)
    said_.append(said, 0, take);
}

namespace {

constexpr usize kMostClients = 32;
// How many lines may be on their way or wait in a game, of all connections, those that have gone since among them. (A connection
// has one at a time, as in vanilla: what it sends behind a line is read when that is answered.)
constexpr u32 kMostLines = 64;
constexpr u64 kRulesKeptNs = 5 * kNsPerSec;  // QueryThreadGs4.RESPONSE_CACHE_TIME
// The long answers of all who ask, a second: a token says that whoever asks is there, and not that it means well - fifteen bytes
// are answered with eight thousand where five hundred play, over the line that they play by. (Vanilla answers all.)
constexpr u32 kMostRulesASecond = 20;
constexpr usize kReadAtOnce = 4096;
constexpr u32 kQuestionsAtOnce = 64;  // (whoever floods the one socket does not keep the others waiting)

// What an answer needs that may come when the remote console has gone.
struct Way {
    base::Waker waker;
    std::atomic<u32> lines{0};
};
struct Exchange {
    std::string said;  // whoever says `done` has written it, and does not touch it again
    std::atomic<bool> done{false};
};

// This machine's own address, looked for by a thread that nobody waits for: the name of a machine may have to be asked for in a
// network that does not answer.
struct HostName {
    std::string ip;  // whoever says `done` has written it
    std::atomic<bool> done{false};
};

// What strangers can have the log say as often as they like is said once a second.
struct Seldom {
    u64 next = 0;
    u32 left_out = 0;
    // Whether it is said now; `more`: what is to be said of those that were not.
    bool says(u64 now, std::string& more) {
        if (now < next) {
            ++left_out;
            return false;
        }
        next = now + kNsPerSec;
        more = left_out ? " (and " + std::to_string(left_out) + " more since the last line of this)" : std::string();
        left_out = 0;
        return true;
    }
};

class Answer final : public cmd::Listener {
  public:
    Answer(std::shared_ptr<Way> way, std::shared_ptr<Exchange> to) : way_(std::move(way)), to_(std::move(to)) {
        way_->lines.fetch_add(1, std::memory_order_relaxed);
    }
    ~Answer() override {
        to_->said = std::move(said_);
        to_->done.store(true, std::memory_order_release);
        way_->lines.fetch_sub(1, std::memory_order_relaxed);
        way_->waker.ring();
    }

  private:
    std::shared_ptr<Way> way_;
    std::shared_ptr<Exchange> to_;
};

struct Client {
    base::Socket socket = base::kNoSocket;
    Address address{};
    std::string name;     // the address, as the log has it
    bool authed = false;  // RconClient.authed
    bool ended = false;   // it sends no more
    bool closing = false;
    u64 deadline = 0;    // while it is a stranger
    std::vector<u8> in;  // what it sent and nobody has read
    std::string out;     // what it is to be sent: until all of it is on its way, nothing more is read of what it says
    usize sent = 0;
    // One request at a time: a password that waits for the door, a line that waits for room, a line that waits for its answer.
    enum : u8 { kNone, kPassword, kLine, kAnswer } at = kNone;
    i32 id = 0;
    std::string text;
    u64 asked = 0;
    std::shared_ptr<Exchange> exchange;
};

}  // namespace

struct RemoteConsole::Impl {
    std::shared_ptr<Way> way = std::make_shared<Way>();
    std::atomic<bool> stop{false};
    std::thread thread;
    base::Bell* bell = nullptr;
    base::SpscRing<cmd::ConsoleLine*> lines{kMostLines};  // to the hub (never full: Way::lines)

    base::Socket listener = base::kNoSocket;
    std::string password;
    std::vector<Client> clients;  // in the order they came
    rcon::Door door;
    u64 accepts_at = 0;  // the process had no room for one more connection: not asked before then
    bool stopping = false;
    u64 stranger_ns = 0;
    Seldom of_wrong, of_put_out;

    base::Socket udp = base::kNoSocket;
    query::Server server;
    query::Tokens tokens;
    std::string rules;  // rulesResponse
    u64 rules_at = 0;
    u64 rules_since = 0;  // ...and how many were given since then
    u32 rules_given = 0;
    std::shared_ptr<HostName> host_name;  // while it is looked for
    std::mutex names_mutex;               // the hub writes them when somebody comes or goes, a question reads them
    std::vector<std::string> names;

    ~Impl() {
        cmd::ConsoleLine* line;
        while (lines.pop(line)) delete line;
        for (const base::Socket s : {listener, udp})
            if (s != base::kNoSocket) base::close_socket(s);
    }

    void run();
    void accept(u64 now);
    bool make_room(u64 now);
    void look_for_host_name();
    void receive(Client& c);
    void advance(Client& c, u64 now);
    bool flush(Client& c);
    void take(Client& c, const rcon::Request& r, u64 now);
    bool hand_over(Client& c);
    void look_at_passwords(u64 now);
    void close_those();
    void say_goodbye();
    void answer_questions(u64 now);
};

RemoteConsole::RemoteConsole() = default;
RemoteConsole::~RemoteConsole() { stop(); }

u16 RemoteConsole::rcon_port() const {
    return impl_ && impl_->listener != base::kNoSocket ? base::local_port(impl_->listener) : u16{0};
}
u16 RemoteConsole::query_port() const { return impl_ && impl_->udp != base::kNoSocket ? base::local_port(impl_->udp) : u16{0}; }

void RemoteConsole::start(const Settings& s, base::Bell* bell, const RemoteLimits& limits) {
    if (!s.enable_query && !s.enable_rcon) return;
    auto impl = std::make_unique<Impl>();
    impl->bell = bell;
    impl->stranger_ns = limits.stranger_ns;
    if (!impl->way->waker.ok()) {
        LOG_WARN("The remote console and the query do not start: the system has nothing to wake their thread with");
        return;
    }
    const auto no_port = [&limits](i32 port) { return (port <= 0 && !(limits.any_port && port == 0)) || port > 65535; };
    std::string err;
    if (s.enable_query) {  // QueryThreadGs4.create
        LOG_INFO("Starting GS4 status listener");
        if (no_port(s.query_port)) {
            LOG_WARN("Invalid query port %d found in server.properties (queries disabled)", s.query_port);
        } else if ((impl->udp = base::open_udp(s.bind_ip, static_cast<u16>(s.query_port), err)) == base::kNoSocket) {
            LOG_WARN("Unable to initialise query system on %s:%d: %s", s.bind_ip.c_str(), s.query_port, err.c_str());
        } else {
            LOG_INFO("Query running on %s:%u", s.bind_ip.c_str(), base::local_port(impl->udp));
            impl->server.motd = s.motd;
            impl->server.world = s.level_name;
            impl->server.version = proto::gen::kVersionName;
            impl->server.host_ip = s.bind_ip;
            impl->server.max_players = s.max_players;
            impl->server.port = s.port;
        }
    }
    if (s.enable_rcon) {  // RconThread.create
        LOG_INFO("Starting remote control listener");
        if (no_port(s.rcon_port)) {
            LOG_WARN("Invalid rcon port %d found in server.properties, rcon disabled!", s.rcon_port);
        } else if (s.rcon_password.empty()) {
            LOG_WARN("No rcon password set in server.properties, rcon disabled!");
        } else if (s.rcon_password.size() > rcon::kMostOfStranger - 10) {
            LOG_WARN("The rcon password is longer than anybody can send it, rcon disabled!");
        } else if ((impl->listener = base::listen_tcp(s.bind_ip, static_cast<u16>(s.rcon_port), err)) == base::kNoSocket) {
            LOG_WARN("Unable to initialise RCON on %s:%d: %s", s.bind_ip.c_str(), s.rcon_port, err.c_str());
        } else {
            impl->password = s.rcon_password;
            LOG_INFO("RCON running on %s:%u", s.bind_ip.c_str(), base::local_port(impl->listener));
        }
    }
    if (impl->udp == base::kNoSocket && impl->listener == base::kNoSocket) return;
    impl_ = std::move(impl);
    impl_->thread = std::thread([i = impl_.get()] {
        base::set_thread_name("rcon");
        i->run();
    });
}

void RemoteConsole::stop() {
    if (!impl_) return;
    impl_->stop.store(true, std::memory_order_release);
    impl_->way->waker.ring();
    impl_->thread.join();
    impl_.reset();
}

bool RemoteConsole::next(cmd::ConsoleLine& line) {
    cmd::ConsoleLine* got;
    if (!impl_ || !impl_->lines.pop(got)) return false;
    line = std::move(*got);
    delete got;
    return true;
}

bool RemoteConsole::tells_names() const { return impl_ && impl_->udp != base::kNoSocket; }
void RemoteConsole::set_names(std::vector<std::string> names) {
    std::lock_guard lock(impl_->names_mutex);
    impl_->names = std::move(names);
}

// ---------------------------------------------------------------------------- the thread

void RemoteConsole::Impl::run() {
    if (udp != base::kNoSocket && server.host_ip == "0.0.0.0") look_for_host_name();
    std::vector<base::Watched> watched;
    while (!stop.load(std::memory_order_acquire)) {
        u64 now = base::now_ns();
        u64 next = ~u64{0};  // what has to be looked at when nobody says anything
        const auto by = [&next](u64 at) { next = std::min(next, at); };
        watched.clear();
        watched.push_back({way->waker.socket(), true});
        const bool accepts = listener != base::kNoSocket && now >= accepts_at;
        if (listener != base::kNoSocket && !accepts) by(accepts_at);
        watched.push_back({accepts ? listener : way->waker.socket(), true});
        watched.push_back({udp != base::kNoSocket ? udp : way->waker.socket(), true});
        const usize first = watched.size(), count = clients.size();
        for (const Client& c : clients) {
            const usize most = c.authed ? rcon::kMostKnown : rcon::kMostOfStranger;
            watched.push_back({c.socket, !c.ended && c.in.size() < most + 4, c.sent < c.out.size()});
            if (c.at == Client::kPassword)
                by(door.opens_at(c.address));
            else if (!c.authed)
                by(c.deadline);
        }
        base::wait_sockets(watched, next == ~u64{0} ? next : next > now ? next - now : 0);

        now = base::now_ns();
        way->waker.clear();  // (first: what is rung for from here on is looked at in the next round)
        for (usize i = 0; i < count; ++i) {
            const base::Watched& w = watched[first + i];
            Client& c = clients[i];
            if (w.readable) receive(c);
            if (w.gone && !w.readable) c.closing = true;
            if (!c.closing) advance(c, now);
        }
        if (UNLIKELY(host_name) && host_name->done.load(std::memory_order_acquire)) {
            if (host_name->ip.empty())
                LOG_WARN("Unable to determine local host IP, please set server-ip in server.properties");
            else
                server.host_ip = host_name->ip, rules.clear();
            host_name.reset();
        }
        look_at_passwords(now);
        for (Client& c : clients)
            if (!c.authed && c.at != Client::kPassword && now >= c.deadline) c.closing = true;
        close_those();
        if (accepts && watched[1].readable) accept(now);
        if (udp != base::kNoSocket && (watched[2].readable || watched[2].gone)) answer_questions(now);
    }
    say_goodbye();
}

// QueryThreadGs4's hostIp where there is no server-ip: "InetAddress.getLocalHost().getHostAddress()", and "0.0.0.0" until that is
// known.
void RemoteConsole::Impl::look_for_host_name() {
    host_name = std::make_shared<HostName>();
    std::thread([way = way, to = host_name] {
        base::set_thread_name("host-name");
        to->ip = base::host_address();
        to->done.store(true, std::memory_order_release);
        way->waker.ring();
    }).detach();
}

void RemoteConsole::Impl::accept(u64 now) {
    for (u32 i = 0; i < 16; ++i) {
        base::Socket s;
        base::Peer who;
        switch (base::accept_one(listener, s, who)) {
            case base::Accepted::kNone: return;
            case base::Accepted::kFailed: accepts_at = now + kNsPerSec; return;
            case base::Accepted::kOne: break;
        }
        if (clients.size() >= kMostClients && !make_room(now)) {
            if (std::string more; of_put_out.says(now, more))
                LOG_WARN("rcon: %s is turned away: %zu others are let in already%s", address_text(who.address).c_str(),
                         clients.size(), more.c_str());
            base::close_socket(s);
            continue;
        }
        Client& c = clients.emplace_back();
        c.socket = s;
        c.address = who.address;
        c.name = address_text(who.address);
        c.deadline = now + stranger_ns;
    }
}

// Somebody has to go for one more to come: of those that have not given the password the one that is here the longest, from the
// address (net::rcon::network_of) that has the most of them - so that who opens many of them takes its own places, and not an
// admin's. False: all of them have given it.
bool RemoteConsole::Impl::make_room(u64 now) {
    usize worst = clients.size();
    i64 most = 0;
    for (usize i = 0; i < clients.size(); ++i) {
        if (clients[i].authed) continue;
        const i64 same =
            std::count_if(clients.begin(), clients.end(), [from = rcon::network_of(clients[i].address)](const Client& c) {
                return !c.authed && rcon::network_of(c.address) == from;
            });
        if (same > most) worst = i, most = same;
    }
    if (worst == clients.size()) return false;
    if (std::string more; of_put_out.says(now, more))
        LOG_WARN("rcon: %s is put out without having given the password: others want to come, and it has %lld connections%s",
                 clients[worst].name.c_str(), static_cast<long long>(most), more.c_str());
    base::close_socket(clients[worst].socket);
    clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(worst));
    return true;
}

void RemoteConsole::Impl::receive(Client& c) {
    const usize had = c.in.size();
    c.in.resize(had + kReadAtOnce);
    const isize got = base::receive(c.socket, std::span(c.in).subspan(had));
    c.in.resize(had + static_cast<usize>(std::max<isize>(got, 0)));
    if (got == base::kEnded) c.ended = true;
    if (got == base::kConnGone) c.closing = true;
}

// All that can be done for this one now: RconClient.run's loop, up to where it would stand still.
void RemoteConsole::Impl::advance(Client& c, u64 now) {
    while (flush(c)) {
        if (c.at == Client::kAnswer) {
            if (!c.exchange->done.load(std::memory_order_acquire)) return;
            rcon::put_answer(c.out, c.id, c.exchange->said);
            c.exchange.reset();
            c.at = Client::kNone;
            continue;
        }
        if (c.at == Client::kPassword || stopping) return;
        if (c.at == Client::kLine) {
            if (!hand_over(c)) return;  // (an answer that comes rings, and this is tried again)
            continue;
        }
        rcon::Request r;
        usize used = 0;
        const rcon::Read read = rcon::read(c.in, c.authed ? rcon::kMostKnown : rcon::kMostOfStranger, r, used);
        if (read != rcon::Read::kPacket) {
            c.closing = read == rcon::Read::kBad || c.ended;
            return;
        }
        take(c, r, now);
        c.in.erase(c.in.begin(), c.in.begin() + static_cast<std::ptrdiff_t>(used));
        if (c.closing) return;
    }
}

// True: whatever it was to be sent is on its way.
bool RemoteConsole::Impl::flush(Client& c) {
    while (c.sent < c.out.size()) {
        const isize put = base::transmit(c.socket, {reinterpret_cast<const u8*>(c.out.data()) + c.sent, c.out.size() - c.sent});
        if (put == base::kConnGone) c.closing = true;
        if (put <= 0) return false;
        c.sent += static_cast<usize>(put);
    }
    c.sent = 0;
    if (c.out.capacity() > 64 * 1024)
        c.out = {};
    else
        c.out.clear();
    return true;
}

void RemoteConsole::Impl::take(Client& c, const rcon::Request& r, u64 now) {
    switch (r.type) {
        case rcon::kAuth:
            c.closing = !r.has_text;
            c.at = Client::kPassword;
            c.id = r.id;
            c.text = r.text;
            c.asked = now;
            break;
        case rcon::kExecCommand:
            if (!c.authed) {
                rcon::put(c.out, rcon::kAuthFailure, rcon::kAuthResponse, "");
                break;
            }
            c.closing = !r.has_text;
            c.at = Client::kLine;
            c.id = r.id;
            c.text = proto::utf16_units(r.text) < 0 ? proto::mend_utf8(r.text) : r.text;
            break;
        default: {
            char what[32];
            std::snprintf(what, sizeof what, "Unknown request %x", static_cast<u32>(r.type));  // Integer.toHexString
            rcon::put_answer(c.out, r.id, what);
            break;
        }
    }
}

// DedicatedServer.runCommand: the line goes to the hub, and by it to the overworld's game. False: too many are on their way.
bool RemoteConsole::Impl::hand_over(Client& c) {
    if (way->lines.load(std::memory_order_relaxed) >= kMostLines) return false;
    c.exchange = std::make_shared<Exchange>();
    auto line = std::make_unique<cmd::ConsoleLine>(std::move(c.text), std::make_shared<Answer>(way, c.exchange));
    c.text = {};
    c.at = Client::kAnswer;
    if (LIKELY(lines.push(line.get()))) line.release();  // (else it is answered with nothing as it goes)
    if (bell) bell->ring();
    return true;
}

// Those that wait to be let in, in the order they asked: one that is wrong keeps the door shut for the next from its address.
void RemoteConsole::Impl::look_at_passwords(u64 now) {
    std::vector<Client*> asking;
    for (Client& c : clients)
        if (c.at == Client::kPassword && !c.closing) asking.push_back(&c);
    std::stable_sort(asking.begin(), asking.end(), [](const Client* a, const Client* b) { return a->asked < b->asked; });
    for (Client* const c : asking) {
        if (door.opens_at(c->address) > now) {
            // (Who has hung up reads no answer: it does not keep the door shut for longer to those who stand behind it.)
            c->closing |= c->ended;
            continue;
        }
        const std::string given = std::exchange(c->text, {});
        c->authed = rcon::same_secret(given, password);
        c->at = Client::kNone;
        c->deadline = now + stranger_ns;
        if (c->authed) {
            door.right(c->address);
            LOG_INFO("rcon: %s is let in", c->name.c_str());
            rcon::put(c->out, c->id, rcon::kAuthResponse, "");
        } else {
            door.wrong(c->address, given, now);
            if (std::string more; of_wrong.says(now, more))
                LOG_WARN("rcon: a wrong password from %s%s", c->name.c_str(), more.c_str());
            rcon::put(c->out, rcon::kAuthFailure, rcon::kAuthResponse, "");
        }
        advance(*c, now);
    }
}

void RemoteConsole::Impl::close_those() {
    std::erase_if(clients, [](const Client& c) {
        if (c.closing) base::close_socket(c.socket);
        return c.closing;
    });
}

// RconThread.stop, RconClient.stop - but what has been answered is read before the connection is closed: `/stop` among it. A
// connection that is closed while something it sent is unread is reset, and what was sent to it may be lost: so it is read.
void RemoteConsole::Impl::say_goodbye() {
    stopping = true;
    if (listener != base::kNoSocket) base::close_socket(std::exchange(listener, base::kNoSocket));
    const u64 until = base::now_ns() + 500 * kNsPerMs;
    for (Client& c : clients) advance(c, 0);
    close_those();
    std::vector<bool> told(clients.size());
    std::vector<base::Watched> watched;
    for (;;) {
        watched.clear();
        std::vector<usize> whose;
        for (usize i = 0; i < clients.size(); ++i) {
            Client& c = clients[i];
            if (c.closing) continue;
            const bool all_sent = flush(c);
            if (c.closing) continue;
            if (all_sent && !told[i]) base::end_sending(c.socket), told[i] = true;
            if (all_sent && c.ended) continue;
            whose.push_back(i);
            watched.push_back({c.socket, !c.ended, !all_sent});
        }
        const u64 now = base::now_ns();
        if (watched.empty() || now >= until) break;
        base::wait_sockets(watched, until - now);
        for (usize i = 0; i < watched.size(); ++i) {
            Client& c = clients[whose[i]];
            c.in.clear();
            if (watched[i].readable) receive(c);
            if (watched[i].gone && !watched[i].readable) c.closing = true;
        }
    }
    for (const Client& c : clients) base::close_socket(c.socket);
    clients.clear();
}

// QueryThreadGs4.processPacket
void RemoteConsole::Impl::answer_questions(u64 now) {
    u8 datagram[1460];
    base::Peer who;
    for (u32 i = 0; i < kQuestionsAtOnce; ++i) {
        const isize n = base::receive_from(udp, datagram, who);
        if (n < 0) return;
        const query::Question q = query::read({datagram, static_cast<usize>(n)});
        std::string answer;
        if (q.asks == query::Asks::kChallenge) {
            answer = query::challenge(q.ident, tokens.make(who.address, who.port, now));
        } else if (q.asks == query::Asks::kNothing || !tokens.holds(q.token, who.address, who.port, now)) {
            continue;
        } else if (q.asks == query::Asks::kStatus) {
            std::lock_guard lock(names_mutex);
            answer = query::status(q.ident, server, names.size());
        } else {
            if (now - rules_since >= kNsPerSec) rules_since = now, rules_given = 0;
            if (++rules_given > kMostRulesASecond) continue;
            if (rules.empty() || now >= rules_at + kRulesKeptNs) {
                std::lock_guard lock(names_mutex);
                rules = query::rules(q.ident, server, names);
                rules_at = now;
            }
            answer = rules;
            std::copy_n(q.ident, sizeof q.ident, answer.begin() + 1);
        }
        base::send_to(udp, {reinterpret_cast<const u8*>(answer.data()), answer.size()}, who);
    }
}

}  // namespace server
