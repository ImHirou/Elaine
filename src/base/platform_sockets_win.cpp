// SPDX-License-Identifier: GPL-3.0-or-later
// (Not run on a Windows machine yet: docs/conventions/platforms.md.)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>

#include <mstcpip.h>
#include <windows.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <climits>
#include <vector>

#include "base/clock.hpp"
#include "base/platform_sockets.hpp"

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace base {

namespace {

constexpr u64 kMapped = 0xFFFFull << 32;  // ::ffff:0:0/96

SOCKET sock(Socket s) { return static_cast<SOCKET>(s); }

// The system wants to be asked for its sockets once (and counts: the reactor asks by itself).
void started() {
    static const struct Started {
        Started() {
            WSADATA data;
            (void)WSAStartup(MAKEWORD(2, 2), &data);  // (of one that failed, every call says so)
        }
        ~Started() { WSACleanup(); }
    } once;
}

std::string error_text(int code) {
    char text[256];
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(code),
                             MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), text, sizeof text, nullptr);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == '.' || text[n - 1] == ' ')) --n;
    return n ? std::string(text, n) : "error " + std::to_string(code);
}

int address_of(const std::string& ip, u16 port, sockaddr_storage& out) {
    out = {};
    if (ip.find(':') != std::string::npos) {
        auto& a = reinterpret_cast<sockaddr_in6&>(out);
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(port);
        return inet_pton(AF_INET6, ip.c_str(), &a.sin6_addr) == 1 ? static_cast<int>(sizeof a) : 0;
    }
    auto& a = reinterpret_cast<sockaddr_in&>(out);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    return inet_pton(AF_INET, ip.c_str(), &a.sin_addr) == 1 ? static_cast<int>(sizeof a) : 0;
}

Peer peer_of(const sockaddr_storage& from) {
    Peer p;
    if (from.ss_family == AF_INET6) {
        const auto& a = reinterpret_cast<const sockaddr_in6&>(from);
        p.address = {load_be64(&a.sin6_addr), load_be64(reinterpret_cast<const u8*>(&a.sin6_addr) + 8)};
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

void no_waiting(SOCKET s) {
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
}

Socket open_at(const std::string& ip, u16 port, int type, std::string& err) {
    started();
    sockaddr_storage at;
    const int size = address_of(ip, port, at);
    if (size == 0) {
        err = "no address: " + ip;
        return kNoSocket;
    }
    const SOCKET s = ::socket(at.ss_family, type, 0);
    if (s == INVALID_SOCKET) {
        err = error_text(WSAGetLastError());
        return kNoSocket;
    }
    SetHandleInformation(reinterpret_cast<HANDLE>(s), HANDLE_FLAG_INHERIT, 0);
    no_waiting(s);
    const int one = 1, zero = 0;
    // Not SO_REUSEADDR: on Windows that lets a second process take a port that is in use.
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&one), sizeof one);
    if (at.ss_family == AF_INET6) setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&zero), sizeof zero);
    if (::bind(s, reinterpret_cast<sockaddr*>(&at), size) != 0 || (type == SOCK_STREAM && ::listen(s, 50) != 0)) {
        err = error_text(WSAGetLastError());
        closesocket(s);
        return kNoSocket;
    }
    if (type == SOCK_DGRAM) {  // (an answer that found nobody would be an error of every read behind it)
        BOOL off = FALSE;
        DWORD got = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
    }
    return static_cast<Socket>(s);
}

}  // namespace

Socket listen_tcp(const std::string& ip, u16 port, std::string& err) { return open_at(ip, port, SOCK_STREAM, err); }
Socket open_udp(const std::string& ip, u16 port, std::string& err) { return open_at(ip, port, SOCK_DGRAM, err); }

u16 local_port(Socket s) {
    sockaddr_storage at{};
    int size = sizeof at;
    return ::getsockname(sock(s), reinterpret_cast<sockaddr*>(&at), &size) == 0 ? peer_of(at).port : u16{0};
}

void close_socket(Socket s) { closesocket(sock(s)); }

Accepted accept_one(Socket listener, Socket& out, Peer& who) {
    for (;;) {
        sockaddr_storage from{};
        int size = sizeof from;
        const SOCKET s = ::accept(sock(listener), reinterpret_cast<sockaddr*>(&from), &size);
        if (s != INVALID_SOCKET) {
            const int one = 1;
            SetHandleInformation(reinterpret_cast<HANDLE>(s), HANDLE_FLAG_INHERIT, 0);
            no_waiting(s);
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
            setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&one), sizeof one);
            out = static_cast<Socket>(s);
            who = peer_of(from);
            return Accepted::kOne;
        }
        const int error = WSAGetLastError();
        if (error == WSAECONNRESET) continue;
        return error == WSAEWOULDBLOCK ? Accepted::kNone : Accepted::kFailed;
    }
}

isize receive(Socket s, std::span<u8> into) {
    const int got = ::recv(sock(s), reinterpret_cast<char*>(into.data()), static_cast<int>(into.size()), 0);
    return got >= 0 ? got : WSAGetLastError() == WSAEWOULDBLOCK ? kNothing : kConnGone;
}

isize transmit(Socket s, std::span<const u8> from) {
    const int most = static_cast<int>(std::min<usize>(from.size(), 1u << 20));
    const int put = ::send(sock(s), reinterpret_cast<const char*>(from.data()), most, 0);
    return put >= 0 ? put : WSAGetLastError() == WSAEWOULDBLOCK ? kNothing : kConnGone;
}

void end_sending(Socket s) { ::shutdown(sock(s), SD_SEND); }

isize receive_from(Socket s, std::span<u8> into, Peer& who) {
    for (u32 attempt = 0; attempt < 16; ++attempt) {
        sockaddr_storage from{};
        int size = sizeof from;
        const int got = ::recvfrom(sock(s), reinterpret_cast<char*>(into.data()), static_cast<int>(into.size()), 0,
                                   reinterpret_cast<sockaddr*>(&from), &size);
        const int error = got < 0 ? WSAGetLastError() : 0;
        if (got >= 0 || error == WSAEMSGSIZE) {  // (one that is longer than there is room: cut, as on Linux)
            who = peer_of(from);
            return got >= 0 ? got : static_cast<isize>(into.size());
        }
        if (error == WSAEWOULDBLOCK) break;
    }
    return kNothing;
}

bool send_to(Socket s, std::span<const u8> bytes, const Peer& who) {
    sockaddr_storage to{};
    int size;
    if (who.v6) {
        auto& a = reinterpret_cast<sockaddr_in6&>(to);
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(who.port);
        a.sin6_scope_id = who.scope;
        store_be64(&a.sin6_addr, who.address.hi);
        store_be64(reinterpret_cast<u8*>(&a.sin6_addr) + 8, who.address.lo);
        size = sizeof a;
    } else {
        auto& a = reinterpret_cast<sockaddr_in&>(to);
        a.sin_family = AF_INET;
        a.sin_port = htons(who.port);
        a.sin_addr.s_addr = htonl(static_cast<u32>(who.address.lo));
        size = sizeof a;
    }
    return ::sendto(sock(s), reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
                    reinterpret_cast<sockaddr*>(&to), size) == static_cast<int>(bytes.size());
}

void wait_sockets(std::span<Watched> all, u64 timeout_ns) {
    std::vector<WSAPOLLFD> fds(all.size());
    for (usize i = 0; i < all.size(); ++i) {
        // One of which nothing is asked is left out (a negative one is passed over): WSAPoll says POLLHUP of a connection
        // whose other side has only stopped sending, for as long as it is asked.
        const bool asked = all[i].reads || all[i].writes;
        fds[i].fd = asked ? sock(all[i].s) : INVALID_SOCKET;
        fds[i].events = static_cast<SHORT>((all[i].reads ? POLLRDNORM : 0) | (all[i].writes ? POLLWRNORM : 0));
        fds[i].revents = 0;
    }
    const int ms = timeout_ns == ~u64{0} ? -1 : static_cast<int>(std::min<u64>(timeout_ns / kNsPerMs + 1, INT_MAX));
    const int n = WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), ms);
    bool said = n <= 0, hung_up = false;
    for (usize i = 0; i < all.size(); ++i) {
        const SHORT got = n > 0 && fds[i].fd != INVALID_SOCKET ? fds[i].revents : SHORT{0};
        // (...and so it is read: what it has sent is there still, and then its end.)
        all[i].readable = all[i].reads && (got & (POLLRDNORM | POLLHUP)) != 0;
        all[i].writable = (got & POLLWRNORM) != 0;
        all[i].gone = (got & (POLLERR | POLLNVAL)) != 0;
        said |= all[i].readable || all[i].writable || all[i].gone;
        hung_up |= (got & POLLHUP) != 0;
    }
    // One that has stopped sending and does not read either, while something is to be sent to it: POLLHUP is all there is to say
    // of it, at once and every time. Whoever asks again finds out a little later instead of with a whole processor. (Not verified
    // on Windows, as all of this file.)
    if (hung_up && !said) Sleep(5);
}

// (WSAPoll takes sockets and nothing else: a datagram from one to the other is the ring.)
Waker::Waker() {
    std::string err;
    read_ = open_udp("127.0.0.1", 0, err);
    if (read_ == kNoSocket) return;
    write_ = open_udp("127.0.0.1", 0, err);
    sockaddr_storage at;
    const int size = address_of("127.0.0.1", local_port(read_), at);
    if (write_ != kNoSocket && ::connect(sock(write_), reinterpret_cast<sockaddr*>(&at), size) == 0) return;
    if (write_ != kNoSocket) close_socket(write_);
    close_socket(read_);
    read_ = write_ = kNoSocket;
}
Waker::~Waker() {
    if (read_ != kNoSocket) close_socket(read_);
    if (write_ != kNoSocket) close_socket(write_);
}
void Waker::ring() {
    const char one = 1;
    ::send(sock(write_), &one, 1, 0);
}
void Waker::clear() {
    u8 bytes[16];
    Peer who;
    while (receive_from(read_, bytes, who) != kNothing) {}
}

std::string host_address() {
    started();
    char name[256] = {};
    if (::gethostname(name, sizeof name - 1) != 0) return {};
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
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
