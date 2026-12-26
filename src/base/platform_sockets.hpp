// SPDX-License-Identifier: GPL-3.0-or-later
// Sockets for what is asked of the server seldom - the remote console, the server list's old question
// (server/remote_console.hpp): the part of the seam to the operating system (base/platform.hpp,
// docs/conventions/platforms.md) that has a few connections, a thread that sleeps until one of them says
// something, and no hurry. The players' connections are not here: they are net::Reactor's, whose backends are
// made for five hundred of them.
//
// Every socket here is non-blocking and is no child process's.
#pragma once

#include <span>
#include <string>
#include <utility>

#include "base/platform.hpp"
#include "base/types.hpp"

namespace base {

// Who is at the other end: sixteen bytes, an IPv4 address as the IPv6 one that stands for it (::ffff:1.2.3.4) -
// what server/access.hpp calls an Address.
struct Peer {
    Uuid address{};
    u16 port = 0;
    // As its socket is told of it (send_to): of an IPv4 socket, or of an IPv6 one, and by which interface.
    bool v6 = false;
    u32 scope = 0;
};

// Listening at `ip` (IPv4 or IPv6, as it is written; an IPv6 one of all interfaces takes IPv4 as well): kNoSocket, with
// `err` set, when it cannot be. `port` 0: any that is free (local_port).
Socket listen_tcp(const std::string& ip, u16 port, std::string& err);
Socket open_udp(const std::string& ip, u16 port, std::string& err);
u16 local_port(Socket s);  // 0: it cannot be told
void close_socket(Socket s);

enum class Accepted : u8 {
    kOne,
    kNone,    // nobody waits
    kFailed,  // somebody does, and cannot be had now (the process has no descriptor left): asked again later, not at once
};
Accepted accept_one(Socket listener, Socket& out, Peer& who);

// How many bytes; or one of these.
inline constexpr isize kEnded = 0;      // receive: the other side sends no more
inline constexpr isize kNothing = -1;   // not now: there is nothing to read, no room to write
inline constexpr isize kConnGone = -2;  // the connection is gone
isize receive(Socket s, std::span<u8> into);
isize transmit(Socket s, std::span<const u8> from);
void end_sending(Socket s);  // what was sent goes out, and then that this is all

// A datagram: how long it is (more than fits is cut off), or kNothing. One that could not be sent before and is
// reported here is passed over.
isize receive_from(Socket s, std::span<u8> into, Peer& who);
bool send_to(Socket s, std::span<const u8> bytes, const Peer& who);

// One of the sockets a thread sleeps on: what is waited for, and what is there.
struct Watched {
    Socket s = kNoSocket;
    bool reads = false, writes = false;
    bool readable = false, writable = false;
    bool gone = false;  // both ways are shut: said whatever was asked for
};
// Until one of them has what is waited for, or `timeout_ns` have passed (~0: no limit). May return early.
void wait_sockets(std::span<Watched> all, u64 timeout_ns);

// What wakes wait_sockets from another thread: its socket is one of those that are waited for.
class Waker {
  public:
    Waker();
    ~Waker();
    Waker(const Waker&) = delete;
    Waker& operator=(const Waker&) = delete;

    bool ok() const { return read_ != kNoSocket; }
    Socket socket() const { return read_; }
    void ring();   // any thread
    void clear();  // whoever sleeps: before it looks at what it could have been rung for

  private:
    Socket read_ = kNoSocket;
    Socket write_ = kNoSocket;  // (Windows: a socket that is connected to the other)
};

// This machine's address as it knows itself by its name (InetAddress.getLocalHost().getHostAddress()): an IPv4 one if it
// has one. Empty: its name has none.
std::string host_address();

}  // namespace base
