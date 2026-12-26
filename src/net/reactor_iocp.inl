// SPDX-License-Identifier: GPL-3.0-or-later
// The Windows backend of net::Reactor, included at the end of reactor.cpp: one I/O completion
// port, one receive and one send in flight per connection, one AcceptEx on the listener.
//
// It is here so that the server runs on Windows - a developer's machine, a small server - and
// claims no more: the server is built for io_uring and measured there. One thread
// (kMaxThreads): Windows has no SO_REUSEPORT to give every reactor a listener of its own.
//
// What the shared logic relies on holds here as it does for io_uring: an operation that was
// started is reported exactly once, also when the socket is shut and its operations cancelled
// (shut(c, true)); so a slot is not given to another connection while one of its operations is
// still out (finish_close), and a completion always finds the connection it was started for.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>

#include <mswsock.h>
#include <windows.h>
#include <ws2tcpip.h>

namespace net {

struct Reactor::Pending {
    OVERLAPPED ov;  // first: the system hands back its address
    u32 op;
    u32 slot;
};

namespace {
constexpr DWORD kAddrBytes = sizeof(sockaddr_in6) + 16;  // what AcceptEx wants for each of the two addresses

SOCKET sock(base::Socket s) { return static_cast<SOCKET>(s); }
HANDLE handle(base::Socket s) { return reinterpret_cast<HANDLE>(s); }

// A port that a server has just left may not be given out again at once under
// SO_EXCLUSIVEADDRUSE, while the connections it had are still ending: a restart waits a moment for
// it. (A port somebody else holds is refused three seconds later than it would be.)
int bind_patiently(SOCKET s, const sockaddr* to, int len) {
    for (u32 attempt = 0;; ++attempt) {
        const int rc = bind(s, to, len);
        if (rc == 0 || WSAGetLastError() != WSAEADDRINUSE || attempt == 30) return rc;
        Sleep(100);
    }
}

std::string wsa_error(int code) {
    char text[256];
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(code),
                             MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), text, sizeof text, nullptr);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == '.' || text[n - 1] == ' ')) --n;
    return n ? std::string(text, n) : "error " + std::to_string(code);
}
}  // namespace

void Reactor::io_open() {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) std::abort();
    started_ = true;
    port_ = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    if (!port_) std::abort();
    ops_ = new Pending[static_cast<usize>(cfg_.max_conns) * 2 + 1]();
    recv_mem_ =
        static_cast<u8*>(base::aligned_new(64, (static_cast<usize>(cfg_.max_conns) * cfg_.recv_buf_size + 63) & ~usize{63}));
    accept_mem_ = new u8[kAddrBytes * 2];
    if (!recv_mem_) std::abort();
}

void Reactor::io_close() {
    if (listen_ >= 0) closesocket(sock(listen_));
    if (accepting_ >= 0) closesocket(sock(accepting_));
    // Closing a socket cancels what was in flight on it, and the system still writes the outcome
    // into the OVERLAPPED: those are taken off the port before their memory goes.
    for (u32 pass = 0; in_flight_ != 0 && pass < 100; ++pass) {
        OVERLAPPED_ENTRY done[64];
        ULONG n = 0;
        if (!GetQueuedCompletionStatusEx(port_, done, 64, &n, 10, FALSE)) continue;
        for (ULONG i = 0; i < n; ++i)
            if (done[i].lpOverlapped) --in_flight_;
    }
    if (port_) CloseHandle(port_);
    if (in_flight_ == 0) {  // (otherwise the system may still write to them: they are left)
        delete[] ops_;
        delete[] accept_mem_;
        base::aligned_delete(recv_mem_);
    }
    if (started_) WSACleanup();
}

void Reactor::close_socket(base::Socket fd) { closesocket(sock(fd)); }

void Reactor::shut(Conn& c, bool both) {
    ::shutdown(sock(c.fd), both ? SD_BOTH : SD_SEND);
    // A receive that waits is not ended by shutdown() here: it is cancelled, and reported as failed.
    if (both) CancelIoEx(handle(c.fd), nullptr);
}

void Reactor::prepare_socket(base::Socket fd, std::string& remote) {
    const int one = 1;
    setsockopt(sock(fd), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one),
               sizeof one);  // we batch per tick ourselves
    // An overlapped send that is larger than the socket's buffer is reported done only when the
    // other end has acknowledged the excess, and the next tick's bytes wait behind it: room for
    // a burst of chunks.
    const int room = 1 << 20;
    setsockopt(sock(fd), SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&room), sizeof room);
    sockaddr_storage ss{};
    int sl = sizeof ss;
    char ip[INET6_ADDRSTRLEN] = "?";
    u16 port = 0;
    if (getpeername(sock(fd), reinterpret_cast<sockaddr*>(&ss), &sl) == 0) {
        if (ss.ss_family == AF_INET) {
            auto* a = reinterpret_cast<sockaddr_in*>(&ss);
            inet_ntop(AF_INET, &a->sin_addr, ip, sizeof ip);
            port = ntohs(a->sin_port);
        } else if (ss.ss_family == AF_INET6) {
            auto* a = reinterpret_cast<sockaddr_in6*>(&ss);
            inet_ntop(AF_INET6, &a->sin6_addr, ip, sizeof ip);
            port = ntohs(a->sin6_port);
        }
    }
    remote = std::string(ip) + ":" + std::to_string(port);
}

bool Reactor::listen(std::string& err) {
    v6_ = cfg_.bind_ip.find(':') != std::string::npos;
    const SOCKET s = WSASocketW(v6_ ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (s == INVALID_SOCKET) {
        err = "socket: " + wsa_error(WSAGetLastError());
        return false;
    }
    const int one = 1, zero = 0;
    // Not SO_REUSEADDR: on Windows that lets a second process take a port that is in use.
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&one), sizeof one);
    int rc;
    if (v6_) {
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&zero), sizeof zero);
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(cfg_.port);
        if (inet_pton(AF_INET6, cfg_.bind_ip.c_str(), &a.sin6_addr) != 1) {
            err = "bad IPv6 address: " + cfg_.bind_ip;
            closesocket(s);
            return false;
        }
        rc = bind_patiently(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    } else {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(cfg_.port);
        if (inet_pton(AF_INET, cfg_.bind_ip.c_str(), &a.sin_addr) != 1) {
            err = "bad IPv4 address: " + cfg_.bind_ip;
            closesocket(s);
            return false;
        }
        rc = bind_patiently(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    if (rc != 0 || ::listen(s, 1024) != 0 || !CreateIoCompletionPort(reinterpret_cast<HANDLE>(s), port_, 0, 0)) {
        err = "bind/listen " + cfg_.bind_ip + ":" + std::to_string(cfg_.port) + ": " + wsa_error(WSAGetLastError());
        closesocket(s);
        return false;
    }
    listen_ = static_cast<base::Socket>(s);
    listen_port_ = cfg_.port;
    if (listen_port_ == 0) {  // (any free port: the one the system gave)
        sockaddr_storage ss{};
        int sl = sizeof ss;
        if (getsockname(s, reinterpret_cast<sockaddr*>(&ss), &sl) == 0)
            listen_port_ = ntohs(ss.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6*>(&ss)->sin6_port
                                                          : reinterpret_cast<sockaddr_in*>(&ss)->sin_port);
    }
    return true;
}

void Reactor::wake() {
    if (!wake_pending_.exchange(true, std::memory_order_acq_rel) && !PostQueuedCompletionStatus(port_, 0, 0, nullptr))
        wake_pending_.store(false, std::memory_order_release);  // (not woken: the next wake tries again)
}

// ---------------------------------------------------------------------------- loop

void Reactor::fail(Pending& p) {
    p.ov.Internal = 0xC0000001;  // STATUS_UNSUCCESSFUL: what a completion that failed has there is not 0
    PostQueuedCompletionStatus(port_, 0, 0, &p.ov);
}

void Reactor::arm_accept() {
    const SOCKET s = WSASocketW(v6_ ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (s == INVALID_SOCKET) return;  // (tried again on the next pass)
    Pending& p = ops_[static_cast<usize>(cfg_.max_conns) * 2];
    p = {};
    p.op = kAccept;
    DWORD got = 0;
    if (!AcceptEx(sock(listen_), s, accept_mem_, 0, kAddrBytes, kAddrBytes, &got, &p.ov) &&
        WSAGetLastError() != ERROR_IO_PENDING) {
        LOG_WARN("accept: %s", wsa_error(WSAGetLastError()).c_str());
        closesocket(s);
        return;
    }
    accepting_ = static_cast<base::Socket>(s);
    accept_armed_ = true;
    ++in_flight_;
}

void Reactor::arm_recv(Conn& c) {
    Pending& p = ops_[static_cast<usize>(c.slot) * 2];
    p = {};
    p.op = kRecv;
    p.slot = c.slot;
    WSABUF buf{cfg_.recv_buf_size, reinterpret_cast<char*>(recv_mem_ + static_cast<usize>(c.slot) * cfg_.recv_buf_size)};
    DWORD flags = 0;
    if (WSARecv(sock(c.fd), &buf, 1, nullptr, &flags, &p.ov, nullptr) != 0 && WSAGetLastError() != WSA_IO_PENDING) fail(p);
    c.recv_armed = true;
    ++in_flight_;
}

// (Nothing to do: a receive here is one, and the next is not armed while the connection is paused. The one in flight ends
// with what comes next.)
void Reactor::stop_recv(Conn&) {}

void Reactor::start_send(Conn& c) {
    base::ByteBuf* b = c.send_head;
    Pending& p = ops_[static_cast<usize>(c.slot) * 2 + 1];
    p = {};
    p.op = kSend;
    p.slot = c.slot;
    // An overlapped send on a stream is done when all of it is sent (or none can be): one
    // operation covers the buffer, or a piece of a large one, as MSG_WAITALL makes one do on Linux.
    WSABUF buf{std::min({b->readable(), c.ready, kSendPiece}), reinterpret_cast<char*>(b->data + b->rd)};
    if (WSASend(sock(c.fd), &buf, 1, nullptr, 0, &p.ov, nullptr) != 0 && WSAGetLastError() != WSA_IO_PENDING) fail(p);
    c.send_busy = true;
    ++in_flight_;
}

void Reactor::run() {
    arm_accept();
    u64 next_house = base::now_ns() + base::kNsPerSec;

    while (!stop_.load(std::memory_order_acquire)) {
        OVERLAPPED_ENTRY done[256];
        ULONG n = 0;
        if (!GetQueuedCompletionStatusEx(port_, done, 256, &n, wait_ms(), FALSE)) n = 0;  // (the time passed)
        begin_pass();

        for (ULONG i = 0; i < n; ++i) {
            OVERLAPPED* ov = done[i].lpOverlapped;
            if (!ov) {  // wake()
                wake_pending_.store(false, std::memory_order_release);
                continue;
            }
            --in_flight_;
            const Pending& p = *reinterpret_cast<Pending*>(ov);
            const bool failed = ov->Internal != 0;
            if (p.op == kAccept) {
                on_accept(failed);
                continue;
            }
            Conn& c = conns_[p.slot];
            const int res = failed ? -1 : static_cast<int>(done[i].dwNumberOfBytesTransferred);
            if (p.op == kRecv)
                on_recv(c, res);
            else
                on_send(c, res);
        }

        publish_ports();  // everything parsed in this batch becomes visible to its owner at once
        for (u32 slot : rearm_) {
            Conn& c = conns_[slot];
            if (c.open && !c.closing && !c.recv_armed && !c.paused && c.fd >= 0) arm_recv(c);
        }
        rearm_.clear();
        if (!accept_armed_) arm_accept();

        turn(next_house);
    }
    // Shutting down: let the sink free the state of connections that never became players.
    for (Conn& c : conns_)
        if (c.open && c.phase != Phase::Play) sink_.on_close(*this, c);
}

// ---------------------------------------------------------------------------- accept / recv

void Reactor::on_accept(bool failed) {
    accept_armed_ = false;
    const base::Socket s = accepting_;
    accepting_ = base::kNoSocket;
    if (failed) {  // the client was gone before it was taken
        closesocket(sock(s));
        return;
    }
    // Until it is told whose it is, an AcceptEx socket is not a connected one to getpeername()
    // and shutdown().
    const SOCKET from = sock(listen_);
    if (setsockopt(sock(s), SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT, reinterpret_cast<const char*>(&from), sizeof from) != 0 ||
        !CreateIoCompletionPort(handle(s), port_, 0, 0)) {
        closesocket(sock(s));
        return;
    }
    adopt(s);
}

void Reactor::on_recv(Conn& c, int res) {
    c.recv_armed = false;
    if (res > 0 && !c.closing && !c.close_after_send)
        process(c, recv_mem_ + static_cast<usize>(c.slot) * cfg_.recv_buf_size, static_cast<u32>(res));
    if (res <= 0) {
        close(c);  // EOF, an error, or cancelled by shut()
        return;
    }
    if (c.closing)
        finish_close(c);
    else
        rearm_.push_back(c.slot);
}

}  // namespace net
