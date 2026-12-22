// SPDX-License-Identifier: GPL-3.0-or-later
// Reactor: one event loop on one thread. Owns sockets, inbound decryption, frame
// splitting/inflating and the send queues. Everything protocol-specific before the play state
// is delegated to a PreSink on this same thread; play-state packets are copied into an SPSC
// byte ring for the connection's owner and never touch a lock.
//
// A connection in play has an owner: the hub (0), which every one of them is handed to first, or a
// game (its dimension's index + 1) - docs/conventions/dimensions.md, "A connection has one owner at
// a time". The reactor has a port for each: the ring its records go into, the ring its messages
// come out of, the ring its buffers go back by. The owner changes in one way only, by the owner's
// own word (OutKind::Route), because this loop is the one place that sees both the bytes going out
// and the records coming in.
//
// A ring is shared by every connection of its owner, and nobody pays for what another sends. Each has
// a share of it between two of the owner's drains; a packet that is over it, or finds no room, stays
// where it is - in its connection's own buffer - and is read when the owner has drained (hold(),
// begin_pass()). Order is kept, nothing is lost, and it is told from a slow line by nobody. Closed is
// only who lets megabytes wait (ReactorConfig::most_waiting).
//
// What asks the system is the backend: io_uring on Linux (reactor_uring.inl - what the server is
// built for and measured on), I/O completion ports on Windows (reactor_iocp.inl). Both report
// completions, one receive and one send in flight per connection at most, and everything else -
// this file and reactor.cpp - is the same for both. A backend is compiled into reactor.cpp, not
// beside it: nothing on the path of a packet is a call into another file.
//
// Thread rules (the whole design hangs on these):
//   * Conn and every method marked [loop] belong to the reactor thread only.
//   * An owner talks to a reactor only through its port - inbound() / recycled() / post() - and wake().
//   * Before promote_to_play() the reactor thread writes a connection's outbound stream; after
//     it, only the connection's owner does (the cipher state travels in the Join record, and with
//     the player from one owner to the next).
#pragma once

#if !defined(_WIN32)
#include <liburing.h>
#endif

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "base/bell.hpp"
#include "base/buf.hpp"
#include "base/platform.hpp"
#include "base/spsc.hpp"
#include "crypto/cfb8.hpp"
#include "proto/frame.hpp"

namespace net {

enum class Phase : u8 { Handshake, Status, Login, Config, Play };

// ---- net -> owner records (payloads of Reactor::inbound()) -------------------------------
// Of one connection an owner reads, in this order: Routed (or, the hub, Join) - what follows is
// yours; its packets; and then Leave - it has closed - or Routed: you gave it up (OutKind::Route),
// and nothing more of it comes.
enum class InKind : u32 { Packet, Join, Leave, Routed };
struct InHeader {
    u32 slot;
    u32 gen;
    InKind kind;
    u32 reserved;
};  // followed by: Packet -> packet body (id + payload); Join -> opaque join blob; Leave, Routed -> nothing

// Join records carry the outbound transport state right after the header, then the sink's blob.
struct JoinTransport {
    crypto::Cfb8 enc;
    i32 threshold;
    u32 encrypted;
};

// ---- owner -> net messages ---------------------------------------------------------------
enum class OutKind : u32 {
    Send,       // queue buf for sending
    SendClose,  // queue buf (may be null), then close once everything is flushed
    Release,    // the owner has forgotten the player: the slot may be reused
    // The owner gives the connection to the owner `to`: posted after the last Send it will ever
    // post for it. Each of the two is told (InKind::Routed). A connection that has closed is routed
    // like any other: its slot waits for the Release of whoever owns it last.
    Route,
};
struct OutMsg {
    u32 slot;
    u32 gen;
    OutKind kind;
    u32 to;  // Route: the new owner
    base::ByteBuf* buf;
};

struct Conn {
    // -- hot: touched on every recv/send completion
    base::Socket fd = base::kNoSocket;
    u32 slot = 0;
    u32 gen = 1;
    Phase phase = Phase::Handshake;
    bool open = false;
    bool encrypted = false;
    bool recv_armed = false;
    bool send_busy = false;
    bool closing = false;
    u8 owner = 0;                   // in play: whose port its records go to
    bool close_after_send = false;  // flush what is queued, then linger
    bool lingering = false;         // write side shut down; waiting for the peer's FIN (or the deadline)
    bool zombie = false;            // closed while in play; waiting for its owner's Release
    bool dirty = false;             // has staged pre-play output to flush
    bool crypt_switched = false;    // encryption was enabled while a recv buffer was being parsed
    bool held = false;              // in play: the packet at the front of `in` waits for room in its owner's ring
    i32 threshold = proto::kNoCompression;
    u32 max_frame = 0;
    // What it has put into its owner's ring in the epoch `epoch` of that port (Reactor::Port).
    u32 epoch = 0;
    u32 had_bytes = 0;
    u32 had_packets = 0;
    u32 unsent = 0;   // bytes from send_head on that the system has not taken yet
    u64 took_ns = 0;  // when it last took some, or there was nothing to take
    base::ByteBuf* send_head = nullptr;
    base::ByteBuf* send_tail = nullptr;
    base::ByteBuf in;  // bytes of a frame that straddles recv buffers; of one that is held, all that came since
    crypto::Cfb8 dec;
    // -- pre-play only
    crypto::Cfb8 enc;
    base::ByteBuf out;    // staged pre-play output (plaintext until flushed)
    u64 deadline_ns = 0;  // must reach play (or finish closing) by then
    void* pre = nullptr;  // PreSink's per-connection state
    std::string remote;   // "ip:port", for logs
};

// Protocol logic for handshake/status/login/configuration. Called on the reactor thread.
class PreSink {
  public:
    virtual void on_open(class Reactor&, Conn&) = 0;
    virtual void on_frame(class Reactor&, Conn&, std::span<const u8> body) = 0;
    virtual void on_close(class Reactor&, Conn&) = 0;  // only for connections that never reached play
  protected:
    ~PreSink() = default;
};

// The owner every connection that reaches play is handed to first.
inline constexpr u32 kHubOwner = 0;

// base::ByteBuf::tag values: whose pool a sent buffer goes back to - the reactor's own, or an
// owner's, by the port's ring.
inline constexpr u32 kBufOwnerNet = 0;
constexpr u32 buf_tag(u32 owner) { return owner + 1; }

struct ReactorConfig {
    std::string bind_ip = "0.0.0.0";
    u16 port = 25565;  // 0: any that is free (Reactor::port() says which)
    u32 max_conns = 2048;
    u32 recv_bufs = 2048;  // io_uring: provided-buffer ring entries (power of two)
    u32 recv_buf_size = 2048;
    u32 owners = 2;                     // the hub and the games: a port each
    u32 inbound_ring_bytes = 8u << 20;  // of a game's port: four times the largest body, at the least
    u32 hub_ring_bytes = 1u << 20;      // of the hub's: joins, and what little a connection sends before a game has it
    u64 prelogin_timeout_ns = 30ull * 1'000'000'000ull;
    // How large the body of a play packet can be, and whether anybody reads it, by its id (proto/body_limits.hpp). Empty:
    // nobody looks.
    std::span<const proto::BodyLimit> play_limits;

    // ---- the last resort: who is closed for what waits. Bounds of this server's own, far from an honest client.
    // Of what it sent before it plays, as it inflates. A vanilla client's login is half a kilobyte.
    u32 most_before_play = 1u << 20;
    // Of what it sent in play and nobody has had room for. An honest client sends a move and the end of its tick 20 times
    // a second, 780 bytes: 23 KB in the half minute after which a game that did not answer has lost it anyway. The most there
    // can be is a creative player's saved hotbar, nine stacks of the largest that is kept (item::kMaxPatchBytes, 1 MiB): of
    // those the ring takes three or four at once, and the others wait.
    u32 most_waiting = 8u << 20;
    // Of what is to be sent to it, while none of it goes: a piece of kSendPiece not taken in `no_progress_ns`. At that pace
    // the 16 MiB would take 160 seconds, and the keep-alive gives a client 30: this only spares what a tick after the other
    // would have piled up until then. An honest client on a line that carries little has 4 MiB of chunks and one batch more
    // waiting at the most, whatever its view distance (Game::send_chunks), and what goes on around it: with 500 players in
    // view 100 KB a second (measured: crowd_500). So one whose line stands still for ten seconds, and then carries again,
    // is far from this too.
    u32 most_unsent = 16u << 20;
    u64 no_progress_ns = 10ull * 1'000'000'000ull;
    // ...and whatever goes: what a line of 50 megabits carries in the 45 seconds that an unanswered keep-alive can take.
    u32 never_more_unsent = 256u << 20;
};

// A large buffer is sent in pieces of this size, so that it is seen whether any of it goes.
inline constexpr u32 kSendPiece = 1u << 20;

class Reactor {
  public:
    Reactor(const ReactorConfig& cfg, PreSink& sink, u32 index);
    ~Reactor();
    Reactor(const Reactor&) = delete;
    Reactor& operator=(const Reactor&) = delete;

    bool listen(std::string& err);  // bind + listen; call before run()
    void run();                     // blocks until stop(); call on the reactor's own thread
    void stop();                    // any thread

    // How many reactors may listen on one port: on Linux each has a listener of its own
    // (SO_REUSEPORT), and Windows has nothing of the kind.
#if defined(_WIN32)
    static constexpr u32 kMaxThreads = 1;
#else
    static constexpr u32 kMaxThreads = 0xFFFFFFFF;
#endif

    u32 index() const { return index_; }
    u32 max_conns() const { return cfg_.max_conns; }
    u32 owners() const { return static_cast<u32>(ports_.size()); }
    u16 port() const { return listen_port_; }  // what it listens on, once listen() has returned

    // ---- an owner's side: its port --------------------------------------------------------
    base::SpscBytes& inbound(u32 owner) { return ports_[owner]->inbound; }
    base::SpscRing<base::ByteBuf*>& recycled(u32 owner) { return ports_[owner]->recycled; }
    bool post(u32 owner, const OutMsg& m) { return ports_[owner]->outbox.push(m); }
    // What is rung when `owner`'s inbound has something new - for an owner that sleeps until it
    // has (the hub). Before run(); none: its owner looks when its loop comes round.
    void set_bell(u32 owner, base::Bell* bell) { ports_[owner]->bell = bell; }
    void wake();  // any thread; coalesces with other pending wakes
    // Any thread: the connections whose socket is still open (a count kept by the loop; whoever
    // reads it sees what it was a moment ago).
    u32 sockets() const { return sockets_.load(std::memory_order_relaxed); }
    // Any thread, as of a moment ago: the bytes that were posted for a connection and that the system has not taken
    // from us yet. Nothing, as a rule: what a tick sends is gone before the next one.
    u32 unsent(u32 slot) const { return unsent_[slot].load(std::memory_order_relaxed); }

    // ---- any thread: run fn on the reactor thread (cold path: auth results, admin actions) --
    void run_on_loop(std::function<void()> fn);

    // ---- [loop] API for PreSink -------------------------------------------------------------
    Conn* lookup(u32 slot, u32 gen) {
        if (slot >= cfg_.max_conns) return nullptr;
        Conn& c = conns_[slot];
        return (c.open && c.gen == gen && !c.closing) ? &c : nullptr;
    }
    template <class P>
    void send(Conn& c, const P& pkt) {
        proto::write_packet(c.out, c.threshold, pkt);
        mark_dirty(c);
    }
    void send_raw_frames(Conn& c, std::span<const u8> framed) {  // bytes framed for c.threshold already
        c.out.append(framed.data(), framed.size());
        mark_dirty(c);
    }
    void enable_encryption(Conn& c, const u8 key[16]);
    void set_compression(Conn& c, i32 threshold) { c.threshold = threshold; }
    void set_phase(Conn& c, Phase p);
    void close(Conn& c);              // drop now
    void close_after_flush(Conn& c);  // send what is staged/queued, then drop
    // Hand the connection to the hub: emits a Join record [InHeader][JoinTransport][blob] into
    // its port. From here on the reactor never writes this connection's outbound stream again.
    // False: the blob is larger than the hub's ring can ever take.
    bool promote_to_play(Conn& c, std::span<const u8> blob);

  private:
    friend struct InboundBench;  // (bench/bench.cpp: a packet's way from a receive buffer to its game, without a socket)

    // ---- the backend's (with listen(), run() and wake()) ------------------------------------
    void io_open();                 // in the constructor: what it needs before listen()
    void io_close();                // in the destructor, after the connections' sockets
    void arm_recv(Conn& c);         // one receive in flight: sets c.recv_armed
    void stop_recv(Conn& c);        // c.paused is set: the receive in flight ends, and none is armed until it is not
    void start_send(Conn& c);       // send what is at c.send_head: sets c.send_busy
    void shut(Conn& c, bool both);  // our FIN (and, with `both`, whatever makes the operations in flight complete)
    static void close_socket(base::Socket fd);
    // TCP_NODELAY, and "ip:port" of the other end.
    static void prepare_socket(base::Socket fd, std::string& remote);

    // ---- shared ------------------------------------------------------------------------------
    struct Port;
    void adopt(base::Socket fd);  // a connection that was accepted: a slot, the sink, the first receive
    void make_room(const Conn& but);
    void begin_pass();           // what a pass of the loop does before the completions are handled
    void turn(u64& next_house);  // ...and once they are
    u32 wait_ms() const;         // how long the loop sleeps when nothing is reported
    void on_send(Conn& c, int res);
    void process(Conn& c, u8* data, u32 n);
    void read_kept(Conn& c);
    bool read_frames(Conn& c, const u8*& p, const u8* end);
    bool admits(Port& port, Conn& c, u32 size);
    void pass_on(Port& port, Conn& c, std::span<const u8> body);
    void hold(Conn& c);
    void mark_dirty(Conn& c) {
        if (!c.dirty) {
            c.dirty = true;
            dirty_.push_back(c.slot);
        }
    }
    void flush_staged(Conn& c);
    void queue_send(Conn& c, base::ByteBuf* b);
    void finish_close(Conn& c);
    void begin_linger(Conn& c);
    void free_slot(Conn& c);
    void recycle(base::ByteBuf* b);
    void drain_outbox();
    void drain_tasks();
    void housekeeping(u64 now);
    // An owner's three rings, and what the loop keeps for them.
    struct Port {
        Port(u32 inbound_bytes, bool hub)
            : inbound(inbound_bytes),
              recycled(16384),
              outbox(16384),
              share(inbound_bytes / (hub ? 16 : 2)),
              light(inbound_bytes / 128),
              spare(inbound_bytes / 4) {}
        base::SpscBytes inbound;                  // net -> owner
        base::SpscRing<base::ByteBuf*> recycled;  // net -> owner: the owner's buffers, sent
        base::SpscRing<OutMsg> outbox;            // owner -> net
        base::Bell* bell = nullptr;
        bool unseen = false;  // [loop] committed to `inbound` since it was last published
        // [loop] Records that must not be lost - a Join, a Leave, a Routed - and found the ring full, in the order they
        // are to be read in. While there are any, nothing else is written: a record never overtakes one.
        std::vector<std::vector<u8>> backlog;

        // [loop] What one connection may put into `inbound` in an epoch: from one drain of the owner's to the next (its
        // drains take all there is). `share` bytes, and kSharePackets packets. What it is over that waits.
        //   A game's: half of the ring - the 4 MiB of heavy stacks that a game takes of a client in one burst
        // (Game::kHeavyInflowLimit) -, and the first packet of an epoch whatever its size.
        //   The hub's: a sixteenth (64 KiB) for as long as the hub owns it, and nothing over it. The hub keeps what it
        // reads of a connection for the game that will have it, and no more than Strays::kMaxBytes: the rest waits here,
        // for that game.
        // The last `spare` bytes are for connections that have put in less than `light` (64 KiB): however many fill their
        // share, one that says where it is and little else goes on finding room. A tick of a client that stands is 32
        // bytes here and one of a client that runs 96: of 500 clients 0.3 and 1 MB a second. The ring holds 26 and 8
        // seconds of a game that does not drain it; what comes after that waits.
        const u32 share, light, spare;
        u32 epoch = 0;  // no two ports are in one epoch, so a connection that changes hands begins anew
        u64 read = 0;   // where the owner had come to when it began
        u64 began_ns = 0;
    };
    static constexpr u32 kSharePackets = 1024;  // of an honest client, which sends 40 a second, what comes in 25 seconds
    // An epoch of a port whose ring stands empty ends by the clock: a packet that nobody reads is counted too - what it
    // costs is to be inflated - and leaves nothing in the ring for an owner to drain.
    static constexpr u64 kEmptyEpochNs = 50'000'000;

    // A record that must not be lost into a port: now, or from its backlog as soon as there is room.
    void push_record(Port& port, std::span<const u8> record);
    void push_control(Port& port, const InHeader& h) { push_record(port, {reinterpret_cast<const u8*>(&h), sizeof h}); }
    static bool try_record(Port& port, std::span<const u8> record);
    void publish_ports();  // what was written becomes visible to the owners, and who sleeps on it is rung

    ReactorConfig cfg_;
    PreSink& sink_;
    u32 index_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> wake_pending_{false};
    std::atomic<u32> sockets_{0};

    // What the backend adds to the class: its handles, its own methods.
#if defined(_WIN32)
#include "net/reactor_iocp_members.inl"
#else
#include "net/reactor_uring_members.inl"
#endif

    std::vector<Conn> conns_;
    std::vector<u32> free_slots_;
    std::vector<u32> dirty_;
    // Who is held, in the order their turn comes. (The slot may be another connection's by then: `gen` tells.)
    struct Held {
        u32 slot, gen;
    };
    std::vector<Held> held_, held_before_, had_some_;
    u64 asked_ns_ = 0;                            // when they were last asked whether there is room
    u32 epochs_ = 0;                              // the number of the last epoch that began, of any port
    u64 now_ns_ = 0;                              // when this pass of the loop began
    std::unique_ptr<std::atomic<u32>[]> unsent_;  // by slot: Conn::unsent, for the owners to read
    base::BufPool pool_;                          // reactor-owned buffers (pre-play output)
    u16 listen_port_ = 0;

    std::vector<std::unique_ptr<Port>> ports_;  // by owner

    std::mutex task_mu_;
    std::vector<std::function<void()>> tasks_;
    std::atomic<bool> tasks_pending_{false};
};

}  // namespace net
