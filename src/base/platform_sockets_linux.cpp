// SPDX-License-Identifier: GPL-3.0-or-later
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <vector>

#include "base/clock.hpp"
#include "base/platform_sockets.hpp"

namespace base {

namespace {

constexpr u64 kMapped = 0xFFFFull << 32;  // ::ffff:0:0/96

// The address as it is written, and the port. 0: it is none.
socklen_t address_of(const std::string& ip, u16 port, sockaddr_storage& out) {
    out = {};
    if (ip.find(':') != std::string::npos) {
        auto& a = reinterpret_cast<sockaddr_in6&>(out);
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(port);
        return inet_pton(AF_INET6, ip.c_str(), &a.sin6_addr) == 1 ? sizeof a : 0;
    }
    auto& a = reinterpret_cast<sockaddr_in&>(out);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    return inet_pton(AF_INET, ip.c_str(), &a.sin_addr) == 1 ? sizeof a : 0;
}

Peer peer_of(const sockaddr_storage& from) {
    Peer p;
    if (from.ss_family == AF_INET6) {
        const auto& a = reinterpret_cast<const sockaddr_in6&>(from);
        p.address = {load_be64(a.sin6_addr.s6_addr), load_be64(a.sin6_addr.s6_addr + 8)};
        p.port = ntohs(a.sin6_port);
        p.v6 = true;
        p.scope = a.sin6_scope_id;
    } else {
        const auto& a = reinterpret_cast<const sockaddr_in&>(from);
        p.address = {0, kMapped | ntohl(a.sin_addr.s_addr)};
        p.port = ntohs(a.sin_port);
    }
    return p;
}

Socket open_at(const std::string& ip, u16 port, int type, std::string& err) {
    sockaddr_storage at;
    const socklen_t size = address_of(ip, port, at);
    if (size == 0) {
        err = "no address: " + ip;
        return kNoSocket;
    }
    const int fd = ::socket(at.ss_family, type | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        err = std::strerror(errno);
        return kNoSocket;
    }
    const int one = 1, zero = 0;
    // (Of a listener: a port whose last connections are still ending may be had at once. Of a UDP socket it would let a
    // second server take the port of the first.)
    if (type == SOCK_STREAM) setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (at.ss_family == AF_INET6) setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&at), size) < 0 || (type == SOCK_STREAM && ::listen(fd, 50) < 0)) {
        err = std::strerror(errno);
        ::close(fd);
        return kNoSocket;
    }
    return fd;
}

bool not_now(int error) { return error == EAGAIN || error == EWOULDBLOCK; }

}  // namespace

Socket listen_tcp(const std::string& ip, u16 port, std::string& err) { return open_at(ip, port, SOCK_STREAM, err); }
Socket open_udp(const std::string& ip, u16 port, std::string& err) { return open_at(ip, port, SOCK_DGRAM, err); }

u16 local_port(Socket s) {
    sockaddr_storage at{};
    socklen_t size = sizeof at;
    return ::getsockname(s, reinterpret_cast<sockaddr*>(&at), &size) == 0 ? peer_of(at).port : u16{0};
}

void close_socket(Socket s) { ::close(s); }

Accepted accept_one(Socket listener, Socket& out, Peer& who) {
    for (;;) {
        sockaddr_storage from{};
        socklen_t size = sizeof from;
        const int fd = ::accept4(listener, reinterpret_cast<sockaddr*>(&from), &size, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd >= 0) {
            const int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);  // (one whose machine is gone is not kept for ever)
            out = fd;
            who = peer_of(from);
            return Accepted::kOne;
        }
        if (errno == EINTR || errno == ECONNABORTED || errno == EPROTO) continue;
        return not_now(errno) ? Accepted::kNone : Accepted::kFailed;
    }
}

isize receive(Socket s, std::span<u8> into) {
    for (;;) {
        const ssize_t got = ::recv(s, into.data(), into.size(), 0);
        if (got >= 0) return got;
        if (errno != EINTR) return not_now(errno) ? kNothing : kConnGone;
    }
}

isize transmit(Socket s, std::span<const u8> from) {
    for (;;) {
        const ssize_t put = ::send(s, from.data(), from.size(), MSG_NOSIGNAL);
        if (put >= 0) return put;
        if (errno != EINTR) return not_now(errno) ? kNothing : kConnGone;
    }
}

void end_sending(Socket s) { ::shutdown(s, SHUT_WR); }

isize receive_from(Socket s, std::span<u8> into, Peer& who) {
    // (An answer that found nobody at its port is told here, once: ECONNREFUSED. There may be a datagram behind it.)
    for (u32 attempt = 0; attempt < 16; ++attempt) {
        sockaddr_storage from{};
        socklen_t size = sizeof from;
        const ssize_t got = ::recvfrom(s, into.data(), into.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
        if (got >= 0) {
            who = peer_of(from);
            return got;
        }
        if (not_now(errno)) break;
    }
    return kNothing;
}

bool send_to(Socket s, std::span<const u8> bytes, const Peer& who) {
    sockaddr_storage to{};
    socklen_t size;
    if (who.v6) {
        auto& a = reinterpret_cast<sockaddr_in6&>(to);
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(who.port);
        a.sin6_scope_id = who.scope;
        store_be64(a.sin6_addr.s6_addr, who.address.hi);
        store_be64(a.sin6_addr.s6_addr + 8, who.address.lo);
        size = sizeof a;
    } else {
        auto& a = reinterpret_cast<sockaddr_in&>(to);
        a.sin_family = AF_INET;
        a.sin_port = htons(who.port);
        a.sin_addr.s_addr = htonl(static_cast<u32>(who.address.lo));
        size = sizeof a;
    }
    return ::sendto(s, bytes.data(), bytes.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&to), size) ==
           static_cast<ssize_t>(bytes.size());
}

void wait_sockets(std::span<Watched> all, u64 timeout_ns) {
    std::vector<pollfd> fds(all.size());
    for (usize i = 0; i < all.size(); ++i) {
        fds[i].fd = all[i].s;
        fds[i].events = static_cast<short>((all[i].reads ? POLLIN : 0) | (all[i].writes ? POLLOUT : 0));
    }
    // (Rounded up: a wait that ends a little early would be made again, and again.)
    const int ms = timeout_ns == ~u64{0} ? -1 : static_cast<int>(std::min<u64>(timeout_ns / kNsPerMs + 1, INT_MAX));
    const int n = ::poll(fds.data(), fds.size(), ms);
    for (usize i = 0; i < all.size(); ++i) {
        const short got = n > 0 ? fds[i].revents : short{0};
        all[i].readable = (got & POLLIN) != 0;
        all[i].writable = (got & POLLOUT) != 0;
        all[i].gone = (got & (POLLERR | POLLHUP | POLLNVAL)) != 0;
    }
}

Waker::Waker() : read_(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}
Waker::~Waker() {
    if (read_ != kNoSocket) ::close(read_);
}
void Waker::ring() { eventfd_write(read_, 1); }
void Waker::clear() {
    eventfd_t count;
    eventfd_read(read_, &count);
}

std::string host_address() {
    char name[256] = {};
    if (::gethostname(name, sizeof name - 1) != 0) return {};
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;  // (each address once)
    addrinfo* found = nullptr;
    if (::getaddrinfo(name, nullptr, &hints, &found) != 0) return {};
    std::string best;
    for (const int family : {AF_INET, AF_INET6}) {
        for (const addrinfo* a = found; a && best.empty(); a = a->ai_next) {
            if (a->ai_family != family) continue;
            char text[INET6_ADDRSTRLEN];
            const void* const bytes = family == AF_INET
                                          ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr)
                                          : &reinterpret_cast<const sockaddr_in6*>(a->ai_addr)->sin6_addr;
            if (::inet_ntop(family, bytes, text, sizeof text)) best = text;
        }
    }
    ::freeaddrinfo(found);
    return best;
}

}  // namespace base
