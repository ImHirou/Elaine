// SPDX-License-Identifier: GPL-3.0-or-later
// The io_uring backend of net::Reactor, included at the end of reactor.cpp: the ring, the ring of
// provided buffers, multishot accept and receive, and the loop that reads completions.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>

namespace net {

namespace {
constexpr u16 kBgid = 0;
}  // namespace

void Reactor::io_open() {
    wake_fd_ = eventfd(0, EFD_CLOEXEC);
    if (wake_fd_ < 0) std::abort();
}

void Reactor::io_close() {
    if (listen_fd_ >= 0) ::close(listen_fd_);
    if (wake_fd_ >= 0) ::close(wake_fd_);
    if (ring_ok_) {
        if (br_) io_uring_free_buf_ring(&ring_, br_, cfg_.recv_bufs, kBgid);
        io_uring_queue_exit(&ring_);
    }
    std::free(recv_mem_);
}

void Reactor::close_socket(base::Socket fd) { ::close(fd); }

void Reactor::shut(Conn& c, bool both) { ::shutdown(c.fd, both ? SHUT_RDWR : SHUT_WR); }

void Reactor::prepare_socket(base::Socket fd, std::string& remote) {
    const int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);  // we batch per tick ourselves
    sockaddr_storage ss{};
    socklen_t sl = sizeof ss;
    char ip[INET6_ADDRSTRLEN] = "?";
    u16 port = 0;
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&ss), &sl) == 0) {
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
    const bool v6 = cfg_.bind_ip.find(':') != std::string::npos;
    const int fd = socket(v6 ? AF_INET6 : AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        err = std::string("socket: ") + std::strerror(errno);
        return false;
    }
    const int one = 1, zero = 0;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);  // one listener per reactor
    int rc;
    if (v6) {
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero);
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(cfg_.port);
        if (inet_pton(AF_INET6, cfg_.bind_ip.c_str(), &a.sin6_addr) != 1) {
            err = "bad IPv6 address: " + cfg_.bind_ip;
            ::close(fd);
            return false;
        }
        rc = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    } else {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(cfg_.port);
        if (inet_pton(AF_INET, cfg_.bind_ip.c_str(), &a.sin_addr) != 1) {
            err = "bad IPv4 address: " + cfg_.bind_ip;
            ::close(fd);
            return false;
        }
        rc = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    if (rc < 0 || ::listen(fd, 1024) < 0) {
        err = std::string("bind/listen ") + cfg_.bind_ip + ":" + std::to_string(cfg_.port) + ": " + std::strerror(errno);
        ::close(fd);
        return false;
    }
    listen_fd_ = fd;
    listen_port_ = cfg_.port;
    if (listen_port_ == 0) {  // (any free port: the one the system gave)
        sockaddr_storage ss{};
        socklen_t sl = sizeof ss;
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&ss), &sl) == 0)
            listen_port_ = ntohs(ss.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6*>(&ss)->sin6_port
                                                          : reinterpret_cast<sockaddr_in*>(&ss)->sin_port);
    }
    return true;
}

void Reactor::wake() {
    if (!wake_pending_.exchange(true, std::memory_order_acq_rel)) eventfd_write(wake_fd_, 1);
}

io_uring_sqe* Reactor::sqe() {
    io_uring_sqe* s = io_uring_get_sqe(&ring_);
    if (UNLIKELY(!s)) {  // SQ full: push what we have to the kernel and retry
        io_uring_submit(&ring_);
        s = io_uring_get_sqe(&ring_);
        if (!s) std::abort();
    }
    return s;
}

void Reactor::arm_accept() {
    io_uring_sqe* s = sqe();
    io_uring_prep_multishot_accept(s, listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
    s->user_data = static_cast<u64>(kAccept) << 56;
    accept_armed_ = true;
}

void Reactor::arm_recv(Conn& c) {
    io_uring_sqe* s = sqe();
    io_uring_prep_recv_multishot(s, c.fd, nullptr, 0, 0);
    s->flags |= IOSQE_BUFFER_SELECT;
    s->buf_group = kBgid;
    s->user_data = tag(kRecv, c);
    c.recv_armed = true;
}

// The multishot receive is cancelled, and says so with its last completion (on_recv). One that has just ended by itself is
// not found, which is told and says nothing.
void Reactor::stop_recv(Conn& c) {
    io_uring_sqe* s = sqe();
    io_uring_prep_cancel64(s, tag(kRecv, c), 0);
    s->flags |= IOSQE_CQE_SKIP_SUCCESS;
    s->user_data = static_cast<u64>(kCancel) << 56;
}

void Reactor::arm_wake() {
    io_uring_sqe* s = sqe();
    io_uring_prep_read(s, wake_fd_, &wake_val_, sizeof wake_val_, 0);
    s->user_data = static_cast<u64>(kWake) << 56;
}

void Reactor::return_buf(u32 bid) {
    if (UNLIKELY(!br_)) {  // the kernel has no buffer ring (see run()): hand the buffer back with a request
        io_uring_sqe* s = sqe();
        io_uring_prep_provide_buffers(s, recv_mem_ + static_cast<usize>(bid) * cfg_.recv_buf_size,
                                      static_cast<int>(cfg_.recv_buf_size), 1, kBgid, static_cast<int>(bid));
        s->flags |= IOSQE_CQE_SKIP_SUCCESS;
        s->user_data = static_cast<u64>(kProvide) << 56;
        return;
    }
    io_uring_buf_ring_add(br_, recv_mem_ + static_cast<usize>(bid) * cfg_.recv_buf_size, cfg_.recv_buf_size,
                          static_cast<u16>(bid), io_uring_buf_ring_mask(cfg_.recv_bufs), static_cast<int>(br_pending_));
    ++br_pending_;
}

void Reactor::run() {
    // The ring is created on the thread that uses it: SINGLE_ISSUER + DEFER_TASKRUN make the
    // kernel run completion work only when this thread asks for it (no IPIs, no task_work storms).
    io_uring_params params{};
    params.flags = IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN | IORING_SETUP_SUBMIT_ALL | IORING_SETUP_CQSIZE;
    params.cq_entries = 16384;
    int rc = io_uring_queue_init_params(4096, &ring_, &params);
    if (rc < 0) {  // older kernel: fall back to a plain ring
        params = {};
        rc = io_uring_queue_init_params(4096, &ring_, &params);
    }
    if (rc < 0) {
        LOG_ERROR("io_uring_queue_init failed: %s", std::strerror(-rc));
        std::abort();
    }
    ring_ok_ = true;
    io_uring_register_ring_fd(&ring_);

    DCHECK(std::has_single_bit(cfg_.recv_bufs));
    int err = 0;
    br_ = io_uring_setup_buf_ring(&ring_, cfg_.recv_bufs, kBgid, 0, &err);
    const usize recv_bytes = (static_cast<usize>(cfg_.recv_bufs) * cfg_.recv_buf_size + 4095) & ~usize{4095};
    recv_mem_ = static_cast<u8*>(std::aligned_alloc(4096, recv_bytes));
    if (!recv_mem_) std::abort();
    if (br_) {
        for (u32 i = 0; i < cfg_.recv_bufs; ++i) return_buf(i);
        io_uring_buf_ring_advance(br_, static_cast<int>(br_pending_));
        br_pending_ = 0;
    } else {
        // A kernel that refuses the ring (Ubuntu 24.04's 6.8.0-155 answers EINVAL to every
        // IORING_REGISTER_PBUF_RING, whatever its size and whoever owns its memory) still takes buffers the
        // older way, a request for each one that comes back: slower by that request, and it works.
        LOG_WARN("io_uring: no provided-buffer ring here (%s); buffers are provided by requests instead", std::strerror(-err));
        io_uring_sqe* s = sqe();
        io_uring_prep_provide_buffers(s, recv_mem_, static_cast<int>(cfg_.recv_buf_size), static_cast<int>(cfg_.recv_bufs), kBgid,
                                      0);
        s->user_data = static_cast<u64>(kProvide) << 56;
        io_uring_cqe* done = nullptr;
        const int rc2 = io_uring_submit_and_wait(&ring_, 1);
        if (rc2 < 0 || io_uring_peek_cqe(&ring_, &done) < 0 || done->res < 0) {
            LOG_ERROR("io_uring: providing buffers failed: %s (kernel >= 6.0 required)", std::strerror(rc2 < 0 ? -rc2
                                                                                                       : done  ? -done->res
                                                                                                               : EIO));
            std::abort();
        }
        io_uring_cqe_seen(&ring_, done);
    }

    arm_accept();
    arm_wake();
    u64 next_house = base::now_ns() + base::kNsPerSec;

    while (!stop_.load(std::memory_order_acquire)) {
        io_uring_cqe* cqe = nullptr;
        if (const u32 wait = wait_ms(); wait != 0) {
            __kernel_timespec ts{0, static_cast<long long>(wait) * 1'000'000};
            io_uring_submit_and_wait_timeout(&ring_, &cqe, 1, &ts, nullptr);
        } else {
            io_uring_submit_and_get_events(&ring_);  // (what has completed by now, and no sleep)
        }
        begin_pass();

        unsigned head;
        unsigned seen = 0;
        io_uring_for_each_cqe(&ring_, head, cqe) {
            ++seen;
            const u64 ud = cqe->user_data;
            const Op op = static_cast<Op>(ud >> 56);
            if (op == kAccept) {
                on_accept(cqe->res, cqe->flags);
                continue;
            }
            if (op == kProvide || op == kCancel) continue;  // (only a failure is told: the buffer is lost, nothing else is)
            if (op == kWake) {
                wake_pending_.store(false, std::memory_order_release);
                arm_wake();
                continue;
            }
            Conn& c = conns_[static_cast<u32>(ud)];
            const bool live = c.open && (c.gen & 0xFFFFFF) == ((ud >> 32) & 0xFFFFFF);
            if (op == kRecv) {
                if (LIKELY(live))
                    on_recv(c, cqe);
                else if (cqe->flags & IORING_CQE_F_BUFFER)
                    return_buf(cqe->flags >> IORING_CQE_BUFFER_SHIFT);
            } else if (op == kSend && live) {
                on_send(c, cqe->res);
            }
        }
        io_uring_cq_advance(&ring_, seen);

        publish_ports();  // everything parsed in this batch becomes visible to its owner at once
        if (br_pending_) {
            io_uring_buf_ring_advance(br_, static_cast<int>(br_pending_));
            br_pending_ = 0;
        }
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

void Reactor::on_accept(int res, u32 flags) {
    if (!(flags & IORING_CQE_F_MORE)) accept_armed_ = false;
    if (res < 0) {
        if (res != -EAGAIN && res != -ECONNABORTED) LOG_WARN("accept: %s", std::strerror(-res));
        return;
    }
    adopt(res);
}

void Reactor::on_recv(Conn& c, io_uring_cqe* cqe) {
    const bool has_buf = (cqe->flags & IORING_CQE_F_BUFFER) != 0;
    const u32 bid = cqe->flags >> IORING_CQE_BUFFER_SHIFT;
    if (!(cqe->flags & IORING_CQE_F_MORE)) c.recv_armed = false;
    const int res = cqe->res;

    if (res > 0 && has_buf && !c.closing && !c.close_after_send)
        process(c, recv_mem_ + static_cast<usize>(bid) * cfg_.recv_buf_size, static_cast<u32>(res));
    if (has_buf) return_buf(bid);

    if (res <= 0) {
        // The provided buffers ran dry - re-armed once they are returned -, or it was stopped: re-armed unless it is still
        // to wait (pace).
        if ((res == -ENOBUFS || res == -ECANCELED) && !c.closing) {
            rearm_.push_back(c.slot);
            return;
        }
        close(c);  // EOF or error
        return;
    }
    if (c.closing)
        finish_close(c);
    else if (!c.recv_armed)
        rearm_.push_back(c.slot);
}

void Reactor::start_send(Conn& c) {
    base::ByteBuf* b = c.send_head;
    io_uring_sqe* s = sqe();
    // MSG_WAITALL: the kernel keeps going on short writes, so one SQE covers the buffer - or a piece of a large one, after
    // which it is known that some of it went (ReactorConfig::most_unsent).
    io_uring_prep_send(s, c.fd, b->data + b->rd, std::min({b->readable(), c.ready, kSendPiece}), MSG_NOSIGNAL | MSG_WAITALL);
    s->user_data = tag(kSend, c);
    c.send_busy = true;
}

}  // namespace net
