// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/reactor.hpp"

#include <algorithm>
#include <cstdlib>

#include "base/clock.hpp"
#include "base/log.hpp"

namespace net {

namespace {
constexpr u64 kLingerNs = 5 * base::kNsPerSec;
constexpr usize kSlotsKeptFree = 16;  // Reactor::make_room
// What a buffer that has held much keeps of its memory once it is empty.
constexpr u32 kKeptBytes = 256u << 10;

// Before play a frame, and what it inflates to, is held to what the largest packet of the state comes to. In the
// configuration state that is a custom_click_action or a payload on a channel with a long name: 164 KB.
u32 max_frame_for(Phase p) {
    switch (p) {
        case Phase::Handshake:
        case Phase::Status: return 1024;
        case Phase::Login: return 64 * 1024;
        case Phase::Config: return 256 * 1024;
        default: return proto::kMaxFrame;
    }
}
}  // namespace

Reactor::Reactor(const ReactorConfig& cfg, PreSink& sink, u32 index)
    : cfg_(cfg), sink_(sink), index_(index), conns_(cfg.max_conns) {
    DCHECK(cfg.owners >= 1 && cfg.owners <= 250);
    for (u32 owner = 0; owner < cfg.owners; ++owner)
        ports_.push_back(
            std::make_unique<Port>(owner == kHubOwner ? cfg.hub_ring_bytes : cfg.inbound_ring_bytes, owner == kHubOwner));
    unsent_ = std::make_unique<std::atomic<u32>[]>(cfg.max_conns);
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

// What waits goes on before anything is read that has just come. First whoever has waited longest and got nothing; who
// got some of it done and waits again stands behind them.
void Reactor::begin_pass() {
    const u64 now = now_ns_ = base::now_ns();
    bool drained = false;
    for (u32 owner = 0; owner < ports_.size(); ++owner) {
        Port& port = *ports_[owner];
        const u64 read = port.inbound.consumed();
        const bool empty = read == port.inbound.produced();
        drained |= read != port.read;
        if (read == port.read && !(empty && now - port.began_ns >= kEmptyEpochNs)) continue;
        port.read = read;
        port.began_ns = now;
        if (owner == kHubOwner) continue;         // (one epoch for good: Port::share)
        if (UNLIKELY(++epochs_ == 0)) ++epochs_;  // (0 is the hub's)
        port.epoch = epochs_;
    }
    if (LIKELY(held_.empty())) return;
    // (While nobody drains, the answer is the one they had. What else changes it - a new owner, a backlog that has gone, the
    // epoch of an empty ring - is looked for as often as such an epoch ends.)
    if (!drained && now - asked_ns_ < kEmptyEpochNs) return;
    asked_ns_ = now;
    held_.swap(held_before_);
    for (const Held& h : held_before_) {
        Conn& c = conns_[h.slot];
        if (c.gen != h.gen || !c.held) continue;  // it has closed since
        c.held = false;
        if (c.closing || c.close_after_send) continue;
        const u32 waited = c.in.readable();
        read_kept(c);
        if (c.held && c.in.readable() != waited) {
            held_.pop_back();
            had_some_.push_back(h);
        }
    }
    held_before_.clear();
    held_.insert(held_.end(), had_some_.begin(), had_some_.end());
    had_some_.clear();
    publish_ports();
}

// A stop and the deadlines can wait a quarter of a second. Who waits for room in a ring cannot, and an owner tells nobody
// that it has drained: then the loop looks for itself.
u32 Reactor::wait_ms() const {
    bool waits = !held_.empty();
    for (const auto& port : ports_) waits |= !port->backlog.empty();
    return waits ? 5 : 250;
}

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
        while (sent < port->backlog.size() && try_record(*port, port->backlog[sent])) ++sent;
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
                        c->had_bytes = c->had_packets = 0;
                        const InHeader routed{m.slot, m.gen, InKind::Routed, 0};
                        push_control(*ports_[owner], routed);
                        push_control(*ports_[m.to], routed);
                    }
                    break;
            }
        }
    }
}

bool Reactor::try_record(Port& port, std::span<const u8> record) {
    u8* rec = port.inbound.alloc(static_cast<u32>(record.size()));
    if (!rec) return false;
    std::memcpy(rec, record.data(), record.size());
    port.inbound.commit();
    port.unseen = true;
    return true;
}

void Reactor::push_record(Port& port, std::span<const u8> record) {
    if (LIKELY(port.backlog.empty()) && LIKELY(try_record(port, record))) return;
    port.backlog.emplace_back(record.begin(), record.end());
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
    if (UNLIKELY(free_slots_.empty())) {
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
    if (UNLIKELY(free_slots_.size() < std::min<usize>(kSlotsKeptFree, cfg_.max_conns / 8))) make_room(c);
}

// The slots are nearly all taken: of the connections that are nobody's yet, the one with the least time left makes way for the
// next that comes - of those that have not logged in, and only then of the others. Whoever opened connections and said nothing
// would otherwise keep everyone out for as long as a login may take, with as few as there are slots; now they have to open that
// many in the second or two an honest login lasts. (Vanilla has no slots and no limit of connections, by address or at all: a
// thread for each login.) With no more than max_players + 240 connections at a time nobody ever makes way.
void Reactor::make_room(const Conn& but) {
    Conn* first = nullptr;
    for (Conn& c : conns_) {
        if (!c.open || c.closing || c.phase == Phase::Play || &c == &but) continue;
        const bool in = c.phase == Phase::Config;
        const bool first_in = first && first->phase == Phase::Config;
        if (!first || (in == first_in ? c.deadline_ns < first->deadline_ns : first_in)) first = &c;
    }
    if (!first) return;
    LOG_DEBUG("%s: makes way for others that log in", first->remote.c_str());
    close(*first);
}

// Whether the ring of its owner takes a packet of this size from this connection now (Port says what the bounds are).
ALWAYS_INLINE bool Reactor::admits(Port& port, Conn& c, u32 size) {
    if (c.epoch != port.epoch) {
        c.epoch = port.epoch;
        c.had_bytes = c.had_packets = 0;
    }
    if (UNLIKELY(!port.backlog.empty())) return false;  // (its ring was full a moment ago: nothing goes past what waits there)
    const u32 bytes = c.had_bytes + size;
    if (UNLIKELY(bytes > port.share || c.had_packets >= kSharePackets) && (c.had_packets || &port == ports_[kHubOwner].get()))
        return false;
    return port.inbound.has_room(static_cast<u32>(sizeof(InHeader)) + size, LIKELY(bytes <= port.light) ? 0 : port.spare);
}

// A packet that was admitted, into the ring. Of one that is longer than its id can be, the reader is given a byte more than
// that, and of an id there is not, the id: either way it finds the packet malformed, and tells the client so
// (Game::on_packet). One that nobody reads costs what it cost to inflate, and is not copied.
ALWAYS_INLINE void Reactor::pass_on(Port& port, Conn& c, std::span<const u8> body) {
    u32 n = static_cast<u32>(body.size());
    c.had_bytes += n;
    ++c.had_packets;
    if (LIKELY(!cfg_.play_limits.empty())) {
        u32 id = 0;
        const u32 head = proto::get_varint(body.data(), body.data() + n, id);
        if (UNLIKELY(head == 0 || head == ~0u)) {
            n = std::min(n, proto::kVarIntMaxBytes);
        } else if (UNLIKELY(id >= cfg_.play_limits.size())) {
            n = head;
        } else {
            const proto::BodyLimit limit = cfg_.play_limits[id];
            const bool longer = n - head > limit.bytes;
            if (UNLIKELY(!limit.read)) {
                if (!longer) return;
                n = head;
            } else if (UNLIKELY(longer)) {
                n = head + limit.bytes + 1;
            }
        }
    }
    u8* rec = port.inbound.alloc(static_cast<u32>(sizeof(InHeader)) + n);
    DCHECK(rec);  // admits() has seen the room, and nobody else writes here
    if (UNLIKELY(!rec)) return;
    const InHeader h{c.slot, c.gen, InKind::Packet, 0};
    std::memcpy(rec, &h, sizeof h);
    std::memcpy(rec + sizeof h, body.data(), n);
    port.inbound.commit();
    port.unseen = true;
}

void Reactor::hold(Conn& c) {
    c.held = true;
    held_.push_back({c.slot, c.gen});
}

HOT void Reactor::process(Conn& c, u8* data, u32 n) {
    if (c.encrypted) c.dec.decrypt(data, n);

    // Fast path: no partial frame pending -> parse straight out of the kernel-provided buffer.
    if (LIKELY(c.in.empty())) {
        const u8* p = data;
        const u8* const end = data + n;
        if (read_frames(c, p, end) && p != end) c.in.append(p, static_cast<usize>(end - p));
        return;
    }
    if (UNLIKELY(c.held) && c.in.readable() + n > cfg_.most_waiting) {
        LOG_WARN("%s: %u bytes of what it sent wait to be read, and more keep coming: dropping connection", c.remote.c_str(),
                 c.in.readable());
        close(c);
        return;
    }
    // (Moved to the front when half of the buffer has been read, not sooner: megabytes may wait behind a few packets.)
    if (c.in.rd >= 4096 && c.in.rd >= c.in.len / 2) c.in.compact();
    c.in.append(data, n);
    if (!c.held) read_kept(c);
}

// What has been kept of a connection's bytes, as far as it is whole frames.
void Reactor::read_kept(Conn& c) {
    const u8* p = c.in.data + c.in.rd;
    if (!read_frames(c, p, c.in.data + c.in.len)) return;
    c.in.rd = static_cast<u32>(p - c.in.data);
    if (!c.in.empty()) return;
    if (c.in.cap > kKeptBytes)
        c.in.reset();
    else
        c.in.clear();
}

// Frame by frame, a play packet into its owner's ring and any other to the sink. `p` is left at the first byte that was
// not read: of half a frame, or of a packet that is held. False: the connection is closed or closing, and what is left of
// its bytes is nobody's.
HOT bool Reactor::read_frames(Conn& c, const u8*& p, const u8* end) {
    const u32 gen = c.gen;
    for (;;) {
        std::span<const u8> frame;
        u32 used = 0;
        const proto::FrameStatus st = proto::frame_split(p, end, c.max_frame, frame, used);
        if (st == proto::FrameStatus::NeedMore) return true;
        if (UNLIKELY(st == proto::FrameStatus::Bad)) {
            LOG_DEBUG("%s: bad frame", c.remote.c_str());
            close(c);
            return false;
        }
        const bool play = c.phase == Phase::Play;
        const u32 size = proto::body_size(frame, c.threshold);
        std::span<const u8> body = frame;
        const bool sized = size <= (play ? proto::kMaxInflated : c.max_frame);
        if (LIKELY(sized) && LIKELY(play) && UNLIKELY(!admits(*ports_[c.owner], c, size))) {  // (before it is inflated)
            hold(c);
            return true;
        }
        if (UNLIKELY(!sized) || (c.threshold >= 0 && UNLIKELY(!proto::frame_inflate(frame, c.threshold, body)))) {
            LOG_DEBUG("%s: bad compressed frame", c.remote.c_str());
            close(c);
            return false;
        }
        p += used;

        if (LIKELY(play)) {
            pass_on(*ports_[c.owner], c, body);
            continue;
        }
        c.had_bytes += size;
        if (UNLIKELY(c.had_bytes > cfg_.most_before_play)) {
            LOG_DEBUG("%s: %u bytes before it has joined", c.remote.c_str(), c.had_bytes);
            close(c);
            return false;
        }
        sink_.on_frame(*this, c, body);
        // (Closed on the spot, where nothing of it was in flight: its slot is free already.)
        if (c.gen != gen || c.closing || c.close_after_send) return false;
        if (UNLIKELY(c.crypt_switched)) {  // rest of this buffer arrived under the new cipher
            c.crypt_switched = false;
            c.dec.decrypt(const_cast<u8*>(p), static_cast<usize>(end - p));
        }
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
    if (c.send_tail) {
        c.send_tail->next = b;
    } else {
        c.send_head = b;
        c.took_ns = now_ns_;
    }
    c.send_tail = b;
    c.unsent += b->len;
    unsent_[c.slot].store(c.unsent, std::memory_order_relaxed);
    if (UNLIKELY(c.unsent > cfg_.most_unsent) &&
        (now_ns_ - c.took_ns > cfg_.no_progress_ns || c.unsent > cfg_.never_more_unsent)) {
        LOG_WARN("%s: does not read what it is sent, and %u bytes of it wait: dropping connection", c.remote.c_str(), c.unsent);
        close(c);
        return;
    }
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
    c.took_ns = now_ns_;
    c.unsent -= static_cast<u32>(res);
    unsent_[c.slot].store(c.unsent, std::memory_order_relaxed);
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
    std::vector<u8> rec(sizeof(InHeader) + sizeof(JoinTransport) + blob.size());
    if (rec.size() > port.inbound.largest()) return false;
    const InHeader h{c.slot, c.gen, InKind::Join, 0};
    JoinTransport t;
    t.enc = c.enc;
    t.threshold = c.threshold;
    t.encrypted = c.encrypted ? 1 : 0;
    std::memcpy(rec.data(), &h, sizeof h);
    std::memcpy(rec.data() + sizeof h, &t, sizeof t);
    copy_bytes(rec.data() + sizeof h + sizeof t, blob.data(), blob.size());
    push_record(port, rec);  // (a ring that is full just now is no reason to turn a player away)
    c.owner = kHubOwner;
    c.had_bytes = c.had_packets = 0;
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
    c.unsent = 0;
    unsent_[c.slot].store(0, std::memory_order_relaxed);
    c.held = false;
    // (What waited in it nobody reads: in vanilla too a packet of a connection that has closed is not handled any more,
    // PacketListener.shouldHandleMessage.)
    if (c.in.cap > kKeptBytes) c.in.reset();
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
    c.lingering = c.zombie = c.dirty = c.crypt_switched = c.held = false;
    c.had_bytes = c.had_packets = 0;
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
