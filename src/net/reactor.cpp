// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/reactor.hpp"

#include <algorithm>
#include <cstdlib>

#include "base/clock.hpp"
#include "base/log.hpp"

namespace net {

namespace {
constexpr usize kSlotsKeptFree = 16;  // Reactor::make_room
// ...and how many times sooner than in the configuration state, where it reads the registries, an honest client has done
// what it is its turn to do in each of the phases before: it sends its first packet with the connection, it asks for the ping
// when it has read the status, and its login is three answers (what waits for the session server is not its own to do:
// Conn::ours).
constexpr u64 kHaste[] = {6, 3, 2, 1};
static_assert(static_cast<u32>(Phase::Handshake) == 0 && static_cast<u32>(Phase::Status) == 1 &&
              static_cast<u32>(Phase::Login) == 2 && static_cast<u32>(Phase::Config) == 3);
// What an owner is handed of one packet at the most: pass_on() cuts the rest.
constexpr u32 kMostHandedOn = proto::kVarIntMaxBytes + proto::kMaxInflated + 1;
// What a buffer that has held much keeps of its memory once it is empty.
constexpr u32 kKeptBytes = 256u << 10;

// Before play a frame, and what it inflates to, is held to what the largest packet of the state comes to. In the
// configuration state that is a custom_click_action or a payload on a channel with a long name, 164 KB - and by its codec
// a select_known_packs of sixty-four packs with names of 98 KB, but a client names packs that it was offered: one here.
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
    DCHECK(cfg.owners >= 1 && cfg.owners <= 32);  // (a bit each: ReactorConfig::there)
    for (u32 owner = 0; owner < cfg.owners; ++owner)
        ports_.push_back(owner != kHubOwner && !(cfg.there >> owner & 1)
                             ? nullptr
                             : std::make_unique<Port>(owner == kHubOwner ? cfg.hub_ring_bytes : cfg.inbound_ring_bytes));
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
        if (!port) continue;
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

// Who has drained is seen here and nowhere else in a pass, and what waited for it goes first: the records that found a ring
// full, then the connections that are held - before anything is read that has just come.
void Reactor::begin_pass() {
    const u64 now = now_ns_ = base::now_ns();
    for (const auto& of_owner : ports_) {
        if (!of_owner) continue;
        Port& port = *of_owner;
        const u64 read = port.inbound.look();
        if (read != port.read || (read == port.inbound.produced() && now - port.began_ns >= kEmptyEpochNs)) {
            port.read = read;
            port.began_ns = now;
            port.heavy -= std::min(port.heavy, port.share);
            port.epoch = ++epochs_;
            ask_ = true;
        }
        if (UNLIKELY(!port.backlog.empty())) send_backlog(port);
    }
    // (Until an epoch ends the answer is the one they had - but for one that has a new owner, or whose player has come:
    // drain_outbox.)
    if (UNLIKELY(!held_.empty()) && ask_) ask_held();
    ask_ = false;
}

// Whoever is held, again. First who has waited longest and got nothing; who got some of it done and waits again stands
// behind them.
void Reactor::ask_held() {
    held_.swap(held_before_);
    for (const Held& h : held_before_) {
        Conn& c = conns_[h.slot];
        if (c.gen != h.gen || !c.held) continue;  // it has closed since
        c.held = false;
        if (!c.closing && !c.close_after_send) {
            const u32 waited = c.in.readable();
            read_kept(c);
            if (c.held && c.in.readable() != waited) {
                held_.pop_back();
                had_some_.push_back(h);
            }
        }
        pace(c);
    }
    held_before_.clear();
    held_.insert(held_.end(), had_some_.begin(), had_some_.end());
    had_some_.clear();
}

// A stop and the deadlines can wait a quarter of a second. Who waits for room in a ring cannot, and an owner tells nobody
// that it has drained: then the loop looks for itself. And while there is something to encipher it does not sleep at all.
u32 Reactor::wait_ms() const {
    if (lanes_.count() != 0 || !little_.empty() || !much_.empty()) return 0;
    bool waits = !held_.empty();
    for (const auto& port : ports_) waits |= port && !port->backlog.empty();
    // (With no connection there is no deadline either, and who posts something wakes it, as who stops it does. Under a second: a
    // backend may make nanoseconds of this alone.)
    return waits ? 5 : sockets() != 0 ? 250 : 900;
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

    publish_ports();  // what this pass wrote after the completions were handled: a Routed, a Leave

    const u64 now = base::now_ns();
    if (now >= next_house) {
        housekeeping(now);
        next_house = now + base::kNsPerSec;
    }
    // Last: nobody waits for it who is waited for. And an owner that rings meanwhile is heard ahead of the system, which has what
    // was enciphered to send first: what it posted may be a Route, and it waits for the answer (Game::finish_departures). (That
    // it has rung stands until the system says so: what is posted from here on is read then.)
    if (encipher()) {
        drain_outbox();
        publish_ports();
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
        if (!ports_[owner]) continue;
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
                    if (valid && !c->closing && !c->close_after_send) {
                        // The first word of a game to it: its player is there, and what it sends is read.
                        if (UNLIKELY(c->awaited) && owner != kHubOwner) {
                            c->awaited = false;
                            c->had_bytes = c->had_packets = 0;
                            ask_ = true;
                        }
                        queue_send(*c, m.buf);
                    } else {
                        recycle(m.buf);
                    }
                    break;
                case OutKind::SendClose:
                    if (valid && !c->closing && !c->close_after_send) {
                        if (m.buf) queue_send(*c, m.buf);
                        tell_to_go(*c);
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
                    if (valid && m.to < ports_.size() && ports_[m.to] && m.to != owner) {
                        c->owner = static_cast<u8>(m.to);
                        c->awaited = true;
                        c->had_bytes = c->had_packets = 0;
                        ask_ = true;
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
    if (!port.inbound.has_room(static_cast<u32>(record.size()), 0)) return false;
    u8* rec = port.inbound.alloc(static_cast<u32>(record.size()));
    DCHECK(rec);
    if (UNLIKELY(!rec)) return false;
    std::memcpy(rec, record.data(), record.size());
    port.inbound.commit();
    port.unseen = true;
    return true;
}

void Reactor::push_record(Port& port, std::span<const u8> record) {
    if (LIKELY(port.backlog.empty()) && LIKELY(try_record(port, record))) return;
    port.backlog.emplace_back(record.begin(), record.end());
}

void Reactor::send_backlog(Port& port) {
    usize sent = 0;
    while (sent < port.backlog.size() && try_record(port, port.backlog[sent])) ++sent;
    port.backlog.erase(port.backlog.begin(), port.backlog.begin() + static_cast<std::ptrdiff_t>(sent));
}

void Reactor::publish_ports() {
    for (auto& port : ports_) {
        if (!port || !port->unseen) continue;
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
    c.told_ns = now_ns_;
    c.deadline_ns = base::now_ns() + cfg_.prelogin_timeout_ns;
    set_phase(c, Phase::Handshake);
    c.max_frame = cfg_.most_handshake;
    c.header_due = cfg_.header_first;

    prepare_socket(fd, c.remote);
    sink_.on_open(*this, c);
    arm_recv(c);
    if (UNLIKELY(free_slots_.size() < std::min<usize>(kSlotsKeptFree, cfg_.max_conns / 8))) make_room(c);
}

// The slots are nearly all taken: one connection makes way for the next that comes. One that was told to go and has not gone,
// if there is any, the one told first; else, of those that are no players, the one that has let us wait longest - since it
// came, or was last told something - for what an honest client does soon (kHaste). Nobody is safe for how far it has come:
// on an offline server three packets lead into the configuration state, and whoever stood there would keep everyone out
// for as long as a login may take. So whoever wants to be in the way of an honest login has to open as many connections as
// there are slots within one round trip of it - or, in online mode, within the second or so that the session server takes to
// answer for it, which is counted from when it was asked and weighs the least -, and not within half a minute. (Vanilla has
// no slots, and no limit of connections by address or at all: a thread for each login.) With no more than Settings::seats() + 240
// connections at a time nobody makes way.
void Reactor::make_room(const Conn& but) {
    Conn* first = nullptr;
    u64 most = 0;
    for (Conn& c : conns_) {
        if (!c.open || c.closing || &c == &but || (c.phase == Phase::Play && !c.close_after_send)) continue;
        const u64 waited = c.close_after_send ? ~0ull - c.deadline_ns
                                              : (now_ns_ - c.told_ns) * (c.ours ? 1 : kHaste[static_cast<usize>(c.phase)]);
        if (first && waited <= most) continue;
        first = &c;
        most = waited;
    }
    if (!first) return;
    LOG_DEBUG("%s: makes way for others that log in", first->remote.c_str());
    close(*first);
}

// Whether the owner of this connection takes a packet of this size from it now (Port says what the bounds are).
ALWAYS_INLINE bool Reactor::admits(Port& port, Conn& c, u32 size) {
    if (c.epoch != port.epoch) {
        c.epoch = port.epoch;
        if (LIKELY(!c.awaited)) c.had_bytes = c.had_packets = 0;
    }
    if (UNLIKELY(!port.backlog.empty())) return false;  // (its ring was full a moment ago: nothing goes past what waits there)
    if (UNLIKELY(c.had_packets >= kSharePackets)) return false;
    const u32 bytes = c.had_bytes + size;
    const u32 room = static_cast<u32>(sizeof(InHeader)) + std::min(size, kMostHandedOn);
    if (UNLIKELY(c.awaited)) return bytes <= cfg_.most_awaited && port.inbound.has_room(room, port.spare);
    if (LIKELY(bytes <= port.light)) return port.inbound.has_room(room, 0);
    // (The first packet of an epoch is taken whatever its size: there is none that could never go.)
    if (bytes > port.share && c.had_packets) return false;
    return (port.heavy == 0 || port.heavy + size <= port.share) && port.inbound.has_room(room, port.spare);
}

// A packet that was admitted, into the ring. Of one that is longer than its id can be, the reader is given a byte more than
// that, and of an id there is not, the id: either way it finds the packet malformed, and tells the client so
// (Game::on_packet). One that nobody reads costs what it cost to inflate, and is not copied. (Nor is there a way to that id
// that costs less: libdeflate inflates a body or says nothing of what it wrote.)
ALWAYS_INLINE void Reactor::pass_on(Port& port, Conn& c, std::span<const u8> body) {
    u32 n = static_cast<u32>(body.size());
    c.had_bytes += n;
    ++c.had_packets;
    if (UNLIKELY(c.had_bytes > port.light)) port.heavy += n;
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
                if (UNLIKELY(id == cfg_.asking_id)) {
                    publish_ports();  // (what came before it, of whichever connection: that is what it is said behind)
                    cfg_.ask(n - head >= 4 ? load_be32(body.data() + n - 4) : 0);
                }
                if (!longer) return;
                n = head;
            } else if (UNLIKELY(longer)) {
                n = head + limit.bytes + 1;
            }
        }
    }
    n = std::min(n, kMostHandedOn);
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

// Of one that is held no more is taken from the system than ReactorConfig::most_waiting: the rest waits where it is, in the
// system's buffer and then with its sender, as on a line that carries less - until it is held no more. (That it has hung up
// is heard then too: behind what it sent, which is the order of things.)
void Reactor::pace(Conn& c) {
    const bool enough = c.held && c.in.readable() >= cfg_.most_waiting;
    if (enough == c.paused) return;
    c.paused = enough;
    if (enough) {
        if (c.recv_armed) stop_recv(c);
    } else if (c.open && !c.closing && !c.recv_armed && c.fd >= 0) {
        arm_recv(c);
    }
}

// What comes in front of a connection's first frame, for as long as it does; what follows it in the same bytes is read as ever.
void Reactor::read_header(Conn& c, const u8* data, u32 n) {
    c.in.append(data, n);
    const i32 length = sink_.on_header(*this, c, {c.in.data + c.in.rd, c.in.readable()});
    if (length == 0) return;
    if (length < 0) {
        close(c);
        return;
    }
    c.header_due = false;
    c.in.rd += static_cast<u32>(length);
    read_kept(c);
    if (c.held) pace(c);
}

HOT void Reactor::process(Conn& c, u8* data, u32 n) {
    if (UNLIKELY(c.header_due)) return read_header(c, data, n);
    if (c.encrypted) c.dec.decrypt(data, n);

    // Fast path: no partial frame pending -> parse straight out of the kernel-provided buffer.
    if (LIKELY(c.in.empty())) {
        const u8* p = data;
        const u8* const end = data + n;
        if (!read_frames(c, p, end)) return;
        if (p != end) c.in.append(p, static_cast<usize>(end - p));
    } else {
        // (Moved to the front when half of the buffer has been read, not sooner: much may wait behind a few packets.)
        if (c.in.rd >= 4096 && c.in.rd >= c.in.len / 2) c.in.compact();
        c.in.append(data, n);
        if (!c.held) read_kept(c);
    }
    if (UNLIKELY(c.held)) pace(c);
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
        const u32 most = LIKELY(play) ? proto::kMaxBody : c.max_frame;  // (in play what a vanilla client sends at the most)
        std::span<const u8> body = frame;
        const bool sized = size <= most;
        if (LIKELY(sized) && LIKELY(play) && UNLIKELY(!admits(*ports_[c.owner], c, size))) {  // (before it is inflated)
            hold(c);
            return true;
        }
        if (UNLIKELY(!sized) || (c.threshold >= 0 && UNLIKELY(!proto::frame_inflate(frame, c.threshold, body, most)))) {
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
    c.told_ns = now_ns_;
    queue_send(c, b);
}

void Reactor::queue_send(Conn& c, base::ByteBuf* b) {
    b->next = nullptr;
    b->rd = 0;
    if (c.send_tail) {
        c.send_tail->next = b;
    } else {
        c.send_head = b;
        c.took_ns = now_ns_, c.went = 0;
    }
    c.send_tail = b;
    c.unsent += b->len;
    if (!c.encrypted) c.ready += b->len;
    unsent_in_all_ += b->len;
    unsent_[c.slot].store(c.unsent, std::memory_order_relaxed);
    if (UNLIKELY(c.unsent > cfg_.most_unsent) &&
        (now_ns_ - c.took_ns > cfg_.no_progress_ns || c.unsent > cfg_.never_more_unsent)) {
        LOG_WARN("%s: does not read what it is sent, and %u bytes of it wait: dropping connection", c.remote.c_str(), c.unsent);
        close(c);
        return;
    }
    go_on(c);
    if (UNLIKELY(unsent_in_all_ > cfg_.most_unsent_in_all)) close_who_has_most();
}

// What is next of what waits to be sent to a connection goes to the system, unless something of it is on its way there: as it is,
// or through the cipher first. A connection is in a line for the cipher, or in a lane, or has a send out - one of the three -,
// so its bytes are enciphered in the order in which they were queued, each once: whoever queued them, and however they are cut.
void Reactor::go_on(Conn& c) {
    if (c.send_busy || c.in_cipher != Conn::InCipher::kNo || !c.send_head) return;
    if (c.ready != 0) return start_send(c);
    const bool much = c.send_head->readable() > kCipherLittle;
    c.in_cipher = much ? Conn::InCipher::kMuch : Conn::InCipher::kLittle;
    (much ? much_ : little_).push({c.slot, c.gen});
}

// The next in line into a lane. A lane is free again as soon as its stream is through, so nobody waits for a longer one beside
// it; but one that is alone in the end goes at a quarter of the speed (Cfb8Lanes). So who is sent much is begun first, beside
// each other - and in half of the lanes while there is anybody who is told little: a hundred who join and are sent the ground
// they stand on do not hold up what four hundred others are told of a tick.
bool Reactor::fill_lane() {
    while (!little_.empty() || !much_.empty()) {
        u32 of_much = 0;
        for (u32 l = 0; l < lanes_.count(); ++l) of_much += conns_[lanes_[l].who].in_cipher == Conn::InCipher::kMuch;
        const bool much = !much_.empty() && (of_much < crypto::Cfb8Lanes::kLanes / 2 || little_.empty());
        const Held h = (much ? much_ : little_).pop();
        Conn& c = conns_[h.slot];
        if (UNLIKELY(c.gen != h.gen || c.in_cipher == Conn::InCipher::kNo)) continue;  // it has closed since
        base::ByteBuf* b = c.send_head;
        lanes_.add(&c.enc, b->data + b->rd, std::min(b->readable(), kCipherPiece), c.slot);
        return true;
    }
    return false;
}

// A pass's part of what is to be enciphered. Whoever is through is sent at once: with the next call of the system, which is
// when this returns. That is after kCipherPass bytes of each, or kCipherSends of them that are through - or sooner, when an
// owner has rung: true.
HOT bool Reactor::encipher() {
    u32 sends = 0;
    for (u32 left = kCipherPass; left != 0 && sends < kCipherSends;) {
        while (!lanes_.full() && fill_lane()) {}
        if (lanes_.count() == 0) return false;
        left -= static_cast<u32>(lanes_.run(std::min(left, kCipherLook)));
        for (u32 l = 0; l < lanes_.count();) {
            const crypto::Cfb8Lanes::Lane& lane = lanes_[l];
            if (lane.left != 0) {
                ++l;
                continue;
            }
            Conn& c = conns_[lane.who];
            c.ready = static_cast<u32>(lane.at - (c.send_head->data + c.send_head->rd));
            c.in_cipher = Conn::InCipher::kNo;
            lanes_.drop(l);  // (another has this one now, and is looked at next)
            start_send(c);
            ++sends;
        }
        if (wake_pending_.load(std::memory_order_acquire)) return true;
    }
    return false;
}

// It closes: what waits for it is not enciphered any more. (In a line it is passed over when its turn comes.)
void Reactor::leave_cipher(Conn& c) {
    if (c.in_cipher == Conn::InCipher::kNo) return;
    c.in_cipher = Conn::InCipher::kNo;
    for (u32 l = 0; l < lanes_.count(); ++l)
        if (lanes_[l].who == c.slot) return lanes_.drop(l);
}

// What waits to be sent to all of them together is more than this server keeps: whoever has the most of it goes.
void Reactor::close_who_has_most() {
    Conn* most = nullptr;
    for (Conn& c : conns_)  // (a player's: before play it is a login's worth)
        if (c.phase == Phase::Play && !c.closing && c.unsent > (most ? most->unsent : 0)) most = &c;
    if (!most) return;
    LOG_WARN("%s: %llu bytes wait to be sent to all connections, and %u of them to it: dropping connection", most->remote.c_str(),
             static_cast<unsigned long long>(unsent_in_all_), most->unsent);
    close(*most);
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
    c.went += static_cast<u32>(res);
    if (c.went >= kSendPiece) c.took_ns = now_ns_, c.went = 0;
    c.unsent -= static_cast<u32>(res);
    c.ready -= static_cast<u32>(res);
    unsent_in_all_ -= static_cast<u32>(res);
    unsent_[c.slot].store(c.unsent, std::memory_order_relaxed);
    base::ByteBuf* b = c.send_head;
    b->rd += static_cast<u32>(res);
    if (b->rd >= b->len) {
        c.send_head = b->next;
        if (!c.send_head) c.send_tail = nullptr;
        recycle(b);
    }
    if (c.send_head)
        go_on(c);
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

void Reactor::enable_encryption(Conn& c, const crypto::StreamKey& in, const crypto::StreamKey& out) {
    flush_staged(c);  // anything staged so far belongs to the plaintext part of the stream, and is queued as such (Conn::ready)
    c.enc.init(out);
    c.dec.init(in);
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
    const JoinTransport t{c.threshold};
    std::memcpy(rec.data(), &h, sizeof h);
    std::memcpy(rec.data() + sizeof h, &t, sizeof t);
    copy_bytes(rec.data() + sizeof h + sizeof t, blob.data(), blob.size());
    push_record(port, rec);  // (a ring that is full just now is no reason to turn a player away)
    c.owner = kHubOwner;
    c.awaited = true;
    c.had_bytes = c.had_packets = 0;
    set_phase(c, Phase::Play);
    c.pre = nullptr;
    return true;
}

void Reactor::close_after_flush(Conn& c) {
    if (c.closing || c.close_after_send) return;
    tell_to_go(c);
    mark_dirty(c);
}

// What waits for it is the last that it is sent.
void Reactor::tell_to_go(Conn& c) {
    c.close_after_send = true;
    c.deadline_ns = base::now_ns() + cfg_.last_words_ns;
}

// Half-close: our FIN goes out behind the queued data and we wait for the peer to close. A
// full close with unread input would turn into a RST and could eat the disconnect message.
void Reactor::begin_linger(Conn& c) {
    if (c.lingering || c.closing) return;
    c.lingering = true;
    c.deadline_ns = std::min(c.deadline_ns, base::now_ns() + cfg_.linger_ns);
    shut(c, false);
}

void Reactor::close(Conn& c) {
    if (!c.open || c.fd < 0) return;
    if (!c.closing) {
        c.closing = true;
        leave_cipher(c);
        unsent_in_all_ -= c.unsent;  // (what waited for it goes with it, as soon as nothing of it is in flight)
        c.unsent = c.ready = 0;
        unsent_[c.slot].store(0, std::memory_order_relaxed);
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
    c.held = c.paused = false;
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
    c.lingering = c.zombie = c.dirty = c.crypt_switched = c.held = c.awaited = c.paused = c.ours = false;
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
