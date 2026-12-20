// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/reactor.hpp"

#include <cstdlib>

#include "base/clock.hpp"
#include "base/log.hpp"

namespace net {

namespace {
constexpr u64 kLingerNs = 5 * base::kNsPerSec;

u32 max_frame_for(Phase p) {
    switch (p) {
        case Phase::Handshake:
        case Phase::Status: return 1024;
        case Phase::Login: return 64 * 1024;
        default: return proto::kMaxFrame;
    }
}
}  // namespace

Reactor::Reactor(const ReactorConfig& cfg, PreSink& sink, u32 index)
    : cfg_(cfg), sink_(sink), index_(index), conns_(cfg.max_conns) {
    DCHECK(cfg.owners >= 1 && cfg.owners <= 250);
    for (u32 owner = 0; owner < cfg.owners; ++owner)
        ports_.push_back(std::make_unique<Port>(owner == kHubOwner ? cfg.hub_ring_bytes : cfg.inbound_ring_bytes));
    free_slots_.reserve(cfg.max_conns);
    for (u32 i = cfg.max_conns; i-- > 0;) {
        conns_[i].slot = i;
        free_slots_.push_back(i);
    }
    io_open();
}

Reactor::~Reactor() {
    for (Conn& c : conns_) {
        if (c.fd >= 0) close_socket(c.fd);
        while (base::ByteBuf* b = c.send_head) {
            c.send_head = b->next;
            delete b;
        }
    }
    // Buffers that were in transit between the threads when the server stopped.
    for (auto& port : ports_) {
        base::ByteBuf* b;
        while (port->recycled.pop(b)) delete b;
        OutMsg m;
        while (port->outbox.pop(m)) delete m.buf;
    }
    io_close();
}

void Reactor::stop() {
    stop_.store(true, std::memory_order_release);
    wake_pending_.store(false);
    wake();
}

void Reactor::run_on_loop(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lk(task_mu_);
        tasks_.push_back(std::move(fn));
    }
    tasks_pending_.store(true, std::memory_order_release);
    wake();
}

// ---------------------------------------------------------------------------- loop

// What a pass of the loop does once the backend has handled its completions.
void Reactor::turn(u64& next_house) {
    if (tasks_pending_.load(std::memory_order_acquire)) drain_tasks();
    drain_outbox();

    for (usize i = 0; i < dirty_.size(); ++i) {  // sinks may dirty more connections while we flush
        Conn& c = conns_[dirty_[i]];
        flush_staged(c);
        if (c.open && c.close_after_send && !c.closing && !c.send_busy && !c.send_head) begin_linger(c);
    }
    dirty_.clear();

    // What found a ring full, in its order - and whatever this pass wrote after the completions
    // were handled (a Routed, a Leave) becomes visible.
    for (auto& port : ports_) {
        if (LIKELY(port->backlog.empty())) continue;
        usize sent = 0;
        while (sent < port->backlog.size() && try_control(*port, port->backlog[sent])) ++sent;
        port->backlog.erase(port->backlog.begin(), port->backlog.begin() + static_cast<std::ptrdiff_t>(sent));
    }
    publish_ports();

    const u64 now = base::now_ns();
    if (now >= next_house) {
        housekeeping(now);
        next_house = now + base::kNsPerSec;
    }
}

void Reactor::housekeeping(u64 now) {
    for (Conn& c : conns_) {
        if (!c.open || c.closing || c.zombie) continue;
        if ((c.phase != Phase::Play || c.close_after_send) && now > c.deadline_ns) close(c);
    }
}

void Reactor::drain_tasks() {
    std::vector<std::function<void()>> run;
    {
        std::lock_guard<std::mutex> lk(task_mu_);
        run.swap(tasks_);
        tasks_pending_.store(false, std::memory_order_release);
    }
    for (auto& fn : run) fn();
}

void Reactor::drain_outbox() {
    for (u32 owner = 0; owner < ports_.size(); ++owner) {
        OutMsg m;
        while (ports_[owner]->outbox.pop(m)) {
            Conn* c = m.slot < cfg_.max_conns ? &conns_[m.slot] : nullptr;
            // Only a connection's owner speaks for it: what another says of it is a mistake of
            // that owner's, and is not acted on. (A new owner's first word is posted after the old
            // one has read that it gave the connection up, which is after this loop took the Route.)
            const bool valid = c && c->open && c->gen == m.gen && c->phase == Phase::Play && c->owner == owner;
            DCHECK(valid || !c || !c->open || c->gen != m.gen);
            switch (m.kind) {
                case OutKind::Send:
                    if (valid && !c->closing && !c->close_after_send)
                        queue_send(*c, m.buf);
                    else
                        recycle(m.buf);
                    break;
                case OutKind::SendClose:
                    if (valid && !c->closing && !c->close_after_send) {
                        if (m.buf) queue_send(*c, m.buf);
                        c->close_after_send = true;
                        c->deadline_ns = base::now_ns() + kLingerNs;
                        if (!c->send_busy && !c->send_head) begin_linger(*c);
                    } else if (m.buf) {
                        recycle(m.buf);
                    }
                    break;
                case OutKind::Release:
                    if (valid && c->zombie) free_slot(*c);
                    break;
                case OutKind::Route:
                    // Whatever the old owner sent is queued (the Sends before this one in its
                    // outbox); what is read of the connection from here on goes to the new one. The
                    // old owner is told first: it passes the player on when it has read this.
                    if (valid && m.to < ports_.size() && m.to != owner) {
                        c->owner = static_cast<u8>(m.to);
                        const InHeader routed{m.slot, m.gen, InKind::Routed, 0};
                        push_control(*ports_[owner], routed);
                        push_control(*ports_[m.to], routed);
                    }
                    break;
            }
        }
    }
}

bool Reactor::try_control(Port& port, const InHeader& h) {
    u8* rec = port.inbound.alloc(sizeof h);
    if (!rec) return false;
    std::memcpy(rec, &h, sizeof h);
    port.inbound.commit();
    port.unseen = true;
    return true;
}

void Reactor::push_control(Port& port, const InHeader& h) {
    if (LIKELY(port.backlog.empty()) && LIKELY(try_control(port, h))) return;
    port.backlog.push_back(h);
}

void Reactor::publish_ports() {
    for (auto& port : ports_) {
        if (!port->unseen) continue;
        port->unseen = false;
        port->inbound.publish();
        if (port->bell) port->bell->ring();
    }
}

// ---------------------------------------------------------------------------- accept / recv

void Reactor::adopt(base::Socket fd) {
    if (free_slots_.empty()) {
        close_socket(fd);
        return;
    }
    Conn& c = conns_[free_slots_.back()];
    free_slots_.pop_back();
    c.fd = fd;
    c.open = true;
    sockets_.fetch_add(1, std::memory_order_relaxed);
    c.deadline_ns = base::now_ns() + cfg_.prelogin_timeout_ns;
    set_phase(c, Phase::Handshake);

    prepare_socket(fd, c.remote);
    sink_.on_open(*this, c);
    arm_recv(c);
}

HOT void Reactor::process(Conn& c, u8* data, u32 n) {
    if (c.encrypted) c.dec.decrypt(data, n);

    // Fast path: no partial frame pending -> parse straight out of the kernel-provided buffer.
    const bool direct = c.in.empty();
    const u8* p;
    const u8* end;
    if (LIKELY(direct)) {
        p = data;
        end = data + n;
    } else {
        c.in.append(data, n);
        p = c.in.data + c.in.rd;
        end = c.in.data + c.in.len;
    }

    for (;;) {
        std::span<const u8> frame;
        u32 used = 0;
        const proto::FrameStatus st = proto::frame_split(p, end, c.max_frame, frame, used);
        if (st == proto::FrameStatus::NeedMore) break;
        if (UNLIKELY(st == proto::FrameStatus::Bad)) {
            LOG_DEBUG("%s: bad frame", c.remote.c_str());
            close(c);
            return;
        }
        std::span<const u8> body = frame;
        if (c.threshold >= 0 && UNLIKELY(!proto::frame_inflate(frame, c.threshold, body))) {
            LOG_DEBUG("%s: bad compressed frame", c.remote.c_str());
            close(c);
            return;
        }
        p += used;

        if (LIKELY(c.phase == Phase::Play)) {
            Port& port = *ports_[c.owner];
            // (A port with a backlog is one whose ring was full a moment ago: nothing is written
            // past what waits there.)
            u8* rec =
                LIKELY(port.backlog.empty()) ? port.inbound.alloc(static_cast<u32>(sizeof(InHeader) + body.size())) : nullptr;
            if (UNLIKELY(!rec)) {  // its owner is not draining: shed this connection rather than block the loop
                LOG_WARN("%s: inbound ring full, dropping connection", c.remote.c_str());
                close(c);
                return;
            }
            const InHeader h{c.slot, c.gen, InKind::Packet, 0};
            std::memcpy(rec, &h, sizeof h);
            std::memcpy(rec + sizeof h, body.data(), body.size());
            port.inbound.commit();
            port.unseen = true;
        } else {
            sink_.on_frame(*this, c, body);
            if (c.closing || c.close_after_send) return;
            if (UNLIKELY(c.crypt_switched)) {  // rest of this buffer arrived under the new cipher
                c.crypt_switched = false;
                c.dec.decrypt(const_cast<u8*>(p), static_cast<usize>(end - p));
            }
        }
    }

    if (direct) {
        if (p != end) c.in.append(p, static_cast<usize>(end - p));
    } else {
        c.in.rd = static_cast<u32>(p - c.in.data);
        if (c.in.rd == c.in.len)
            c.in.clear();
        else if (c.in.rd >= 4096)
            c.in.compact();
    }
}

// ---------------------------------------------------------------------------- send

void Reactor::flush_staged(Conn& c) {
    c.dirty = false;
    if (!c.open || c.closing || c.fd < 0 || c.out.len == 0) {
        c.out.clear();
        return;
    }
    // Steal the staged storage instead of copying it; the connection gets a pooled buffer back.
    base::ByteBuf* b = pool_.get(1024);
    std::swap(b->data, c.out.data);
    std::swap(b->cap, c.out.cap);
    b->len = c.out.len;
    b->rd = 0;
    b->tag = kBufOwnerNet;
    c.out.len = 0;
    if (c.encrypted) c.enc.encrypt(b->data, b->len);
    queue_send(c, b);
}

void Reactor::queue_send(Conn& c, base::ByteBuf* b) {
    b->next = nullptr;
    b->rd = 0;
    if (c.send_tail)
        c.send_tail->next = b;
    else
        c.send_head = b;
    c.send_tail = b;
    if (!c.send_busy) start_send(c);
}

void Reactor::on_send(Conn& c, int res) {
    c.send_busy = false;
    if (c.closing) {
        finish_close(c);
        return;
    }
    if (res <= 0) {
        close(c);
        return;
    }
    base::ByteBuf* b = c.send_head;
    b->rd += static_cast<u32>(res);
    if (b->rd >= b->len) {
        c.send_head = b->next;
        if (!c.send_head) c.send_tail = nullptr;
        recycle(b);
    }
    if (c.send_head)
        start_send(c);
    else if (c.close_after_send && !c.dirty)
        begin_linger(c);
}

void Reactor::recycle(base::ByteBuf* b) {
    if (!b) return;
    b->next = nullptr;
    if (b->tag == kBufOwnerNet) {
        pool_.put(b);
    } else if (b->tag > ports_.size() || !ports_[b->tag - 1]->recycled.push(b)) {
        delete b;
    }
}

// ---------------------------------------------------------------------------- state changes / close

void Reactor::enable_encryption(Conn& c, const u8 key[16]) {
    flush_staged(c);  // anything staged so far belongs to the plaintext part of the stream
    c.enc.init(key);
    c.dec.init(key);
    c.encrypted = true;
    c.crypt_switched = true;
}

void Reactor::set_phase(Conn& c, Phase p) {
    c.phase = p;
    c.max_frame = max_frame_for(p);
}

bool Reactor::promote_to_play(Conn& c, std::span<const u8> blob) {
    flush_staged(c);
    Port& port = *ports_[kHubOwner];
    u8* rec = port.backlog.empty() ? port.inbound.alloc(static_cast<u32>(sizeof(InHeader) + sizeof(JoinTransport) + blob.size()))
                                   : nullptr;
    if (!rec) return false;
    const InHeader h{c.slot, c.gen, InKind::Join, 0};
    JoinTransport t;
    t.enc = c.enc;
    t.threshold = c.threshold;
    t.encrypted = c.encrypted ? 1 : 0;
    std::memcpy(rec, &h, sizeof h);
    std::memcpy(rec + sizeof h, &t, sizeof t);
    std::memcpy(rec + sizeof h + sizeof t, blob.data(), blob.size());
    port.inbound.commit();
    port.unseen = true;
    c.owner = kHubOwner;
    set_phase(c, Phase::Play);
    c.pre = nullptr;
    return true;
}

void Reactor::close_after_flush(Conn& c) {
    if (c.closing || c.close_after_send) return;
    c.close_after_send = true;
    c.deadline_ns = base::now_ns() + kLingerNs;
    mark_dirty(c);
}

// Half-close: our FIN goes out behind the queued data and we wait for the peer to close. A
// full close with unread input would turn into a RST and could eat the disconnect message.
void Reactor::begin_linger(Conn& c) {
    if (c.lingering || c.closing) return;
    c.lingering = true;
    shut(c, false);
}

void Reactor::close(Conn& c) {
    if (!c.open || c.fd < 0) return;
    if (!c.closing) {
        c.closing = true;
        shut(c, true);  // makes the armed recv / in-flight send complete
    }
    finish_close(c);
}

void Reactor::finish_close(Conn& c) {
    if (!c.closing || c.fd < 0 || c.recv_armed || c.send_busy) return;
    close_socket(c.fd);
    c.fd = base::kNoSocket;
    sockets_.fetch_sub(1, std::memory_order_relaxed);
    while (base::ByteBuf* b = c.send_head) {
        c.send_head = b->next;
        recycle(b);
    }
    c.send_tail = nullptr;
    if (c.phase == Phase::Play) {
        c.zombie = true;  // its owner still references this slot; wait for its Release
        push_control(*ports_[c.owner], {c.slot, c.gen, InKind::Leave, 0});
    } else {
        sink_.on_close(*this, c);
        free_slot(c);
    }
}

void Reactor::free_slot(Conn& c) {
    c.open = false;
    ++c.gen;
    c.phase = Phase::Handshake;
    c.encrypted = c.recv_armed = c.send_busy = c.closing = c.close_after_send = false;
    c.owner = 0;
    c.lingering = c.zombie = c.dirty = c.crypt_switched = false;
    c.threshold = proto::kNoCompression;
    c.pre = nullptr;
    c.remote.clear();
    if (c.in.cap > (64u << 10)) c.in.reset();
    c.in.clear();
    if (c.out.cap > (256u << 10)) c.out.reset();
    c.out.clear();
    free_slots_.push_back(c.slot);
}

}  // namespace net

// The backend, in this translation unit (reactor.hpp says why).
#if defined(_WIN32)
#include "net/reactor_iocp.inl"
#else
#include "net/reactor_uring.inl"
#endif
