// SPDX-License-Identifier: GPL-3.0-or-later
// Reactor: one event loop on one thread. Owns sockets, the cipher of both directions, frame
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
// begin_pass()). When enough waits there, no more is taken from the system (pace()), and TCP holds the
// client up. Order is kept, nothing is lost, nobody is closed for it, and it is told from a slow line
// by nobody.
//
// What is sent is enciphered here, just before it goes to the system: whoever writes to a connection posts plain bytes, and the
// cipher's state stays with the connection for as long as there is one (go_on(), encipher()). It costs an AES block a byte, so
// it is done for eight connections side by side, and in parts: with many milliseconds of it to do, the first are sent before the
// last are begun, and what comes meanwhile - from the system, from an owner - is seen to between two parts.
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
//     it, only the connection's owner does. The bytes are plain in either case: they are enciphered
//     in the order in which they were queued, whoever queued them (go_on).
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

// Join records carry what whoever writes to the connection has to know of it right after the header, then the sink's blob.
struct JoinTransport {
    i32 threshold = proto::kNoCompression;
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
    bool header_due = false;        // what stands in front of its first frame has not come yet (header_first)
    bool zombie = false;            // closed while in play; waiting for its owner's Release
    bool dirty = false;             // has staged pre-play output to flush
    bool crypt_switched = false;    // encryption was enabled while a recv buffer was being parsed
    bool held = false;              // in play: the packet at the front of `in` waits for room in its owner's ring
    bool awaited = false;           // in play: its owner has no player of it yet, and only keeps what it reads
    bool paused = false;            // held, and enough of it waits: nothing more is received
    // What is next of what waits to be sent goes through the cipher first, or waits for its turn to (encipher): little of it, or
    // much. Nothing of the connection is on its way to the system meanwhile.
    enum class InCipher : u8 { kNo, kLittle, kMuch } in_cipher = InCipher::kNo;
    i32 threshold = proto::kNoCompression;
    u32 max_frame = 0;
    // What it has put into its owner's ring in the epoch `epoch` of that port - awaited, since it is that owner's
    // (Reactor::Port).
    u32 epoch = 0;
    u32 had_bytes = 0;
    u32 had_packets = 0;
    u32 unsent = 0;   // bytes from send_head on that the system has not taken yet
    u32 ready = 0;    // ...of which so many may go as they are: enciphered, or queued while there was no cipher
    u32 went = 0;     // bytes it has taken since `took_ns`
    u64 took_ns = 0;  // when it had last taken kSendPiece more of them, or there was nothing to take
    base::ByteBuf* send_head = nullptr;
    base::ByteBuf* send_tail = nullptr;
    base::ByteBuf in;  // bytes of a frame that straddles recv buffers; of one that is held, all that came since
    crypto::Cfb8 dec;  // `encrypted`: of what comes...
    crypto::Cfb8 enc;  // ...and of what goes: its state behind the last byte that was enciphered
    // -- pre-play only
    base::ByteBuf out;    // staged pre-play output (plaintext until flushed)
    u64 deadline_ns = 0;  // must reach play (or finish closing) by then
    u64 told_ns = 0;      // when it was last told something, or came: since then it is its turn
    bool ours = false;    // ...or since then it is ours: its login waits for the session server, which we have asked
    void* pre = nullptr;  // PreSink's per-connection state
    std::string remote;   // "ip:port", for logs
};

// Protocol logic for handshake/status/login/configuration. Called on the reactor thread.
class PreSink {
  public:
    virtual void on_open(class Reactor&, Conn&) = 0;
    virtual void on_frame(class Reactor&, Conn&, std::span<const u8> body) = 0;
    virtual void on_close(class Reactor&, Conn&) = 0;  // only for connections that never reached play
    // Where ReactorConfig::header_first is set: what has come of a connection so far. Returns how long its header is, 0 while
    // more of it is to come, -1 to have the connection closed.
    virtual i32 on_header(class Reactor&, Conn&, std::span<const u8>) { return -1; }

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
    u32 there = ~0u;                    // ...of those that there are, a bit each: one that is not has no port
    u32 inbound_ring_bytes = 8u << 20;  // of a game's port: four times the largest body, at the least
    u32 hub_ring_bytes = 1u << 20;      // of the hub's: joins, and what little a connection sends before a game has it
    u64 prelogin_timeout_ns = 30ull * 1'000'000'000ull;
    // How long one that was told to go has to take what waits for it, the last of which says why - as long as vanilla's, whose
    // ReadTimeoutHandler closes a connection that it reads nothing of any more - and then to hang up.
    u64 last_words_ns = 30ull * 1'000'000'000ull, linger_ns = 5ull * 1'000'000'000ull;
    // How large the body of a play packet can be, and whether anybody reads it, by its id (proto/body_limits.hpp). Empty:
    // nobody looks.
    std::span<const proto::BodyLimit> play_limits;
    // For the tests (server::Settings::tick_on_ping): the id of a play packet that nobody reads, and what is called with the
    // number that ends one - when all that came before it can be read by its owner.
    u32 asking_id = ~0u;
    std::function<void(u32)> ask;
    // How large its frame can be: three bytes at the most for each of the 1024 letters of the host, and five numbers about it
    // (ClientIntentionPacket). A proxy may say in it whom it brings, and then it is larger.
    u32 most_handshake = 3 * 1024 + 32;
    bool header_first = false;  // whether a connection begins with something that is no frame (PreSink::on_header)

    // ---- what may wait. Bounds of this server's own.
    // Of what a connection sent in play and there was no room for: with so much of it here no more is received (pace()).
    // An honest client sends 780 bytes a second when it runs. (Beside it a frame that is still coming: two megabytes at the
    // most, for each byte of which its sender has sent one.)
    u32 most_waiting = 256u << 10;
    // Of what is handed to an owner that has no player of the connection yet, in all: it only keeps it for whoever will.
    u32 most_awaited = 64u << 10;

    // ---- the last resort: who is closed. Far from an honest client.
    // For what it sent before it plays, as it inflates. A vanilla client's login is half a kilobyte.
    u32 most_before_play = 1u << 20;
    // Of what is to be sent to it, while next to none of it goes: less than kSendPiece in `no_progress_ns`, in however many
    // pieces. At that pace the 16 MiB would take 160 seconds, and the keep-alive gives a client 15: this only spares what a tick
    // after the other would have piled up until then. An honest client on a line that carries little has a megabyte of chunks and
    // one batch more waiting at the most, whatever its view distance (Game::send_chunks), and what goes on around it: with 500
    // players in view 100 KB a second (measured: crowd_500). So one whose line stands still for ten seconds, and then carries
    // again, is far from this too.
    u32 most_unsent = 16u << 20;
    u64 no_progress_ns = 10ull * 1'000'000'000ull;
    // ...and whatever goes: what a line of 70 megabits carries in the 30 seconds that an unanswered keep-alive can take.
    u32 never_more_unsent = 256u << 20;
    // ...and of all connections of a reactor together: then whoever has the most is closed. When it is the server's own line that
    // stands still, everybody's waits: of 500 honest clients in one crowd, after half a minute of it, five megabytes each.
    u64 most_unsent_in_all = 4ull << 30;
};

// A large buffer is sent in pieces of this size, so that it is seen whether any of it goes.
inline constexpr u32 kSendPiece = 1u << 20;

// What is enciphered of a connection before it is sent, and others have their turn: a larger buffer goes in pieces of this size.
// (1.5 ms with eight side by side, 0.8 ms alone, on the i5-9300H of docs/architecture.md, "AES-CFB8". A send costs some
// microseconds: a hundredth of it.)
inline constexpr u32 kCipherPiece = 64u << 10;
// Up to here a connection is one of those that are told little: what a tick says of the world. Who is sent chunks has more.
inline constexpr u32 kCipherLittle = 16u << 10;
// So much of each stream is enciphered in one pass of the loop (0.2 ms of eight), which then sees what has come; and after so
// much it looks whether an owner has rung. (A pass costs a call of the system, a microsecond or two.)
inline constexpr u32 kCipherPass = 8u << 10;
inline constexpr u32 kCipherLook = 2u << 10;
// ...and no more sends than this come of a pass, however little each of them is: the system carries them all out in one call,
// some microseconds or some ten for each, and hears nobody meanwhile.
inline constexpr u32 kCipherSends = 16;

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
    // Null: it is gone - or was told to go meanwhile (close_after_flush): an answer that was asked for it is nobody's then.
    Conn* lookup(u32 slot, u32 gen) {
        if (slot >= cfg_.max_conns) return nullptr;
        Conn& c = conns_[slot];
        return (c.open && c.gen == gen && !c.closing && !c.close_after_send) ? &c : nullptr;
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
    // From here on: what is read behind the frame that is being handled (PreSink::on_frame), and what is sent behind what was
    // staged up to now.
    void enable_encryption(Conn& c, const crypto::StreamKey& in, const crypto::StreamKey& out);
    void set_compression(Conn& c, i32 threshold) { c.threshold = threshold; }  // the same, of both
    void set_phase(Conn& c, Phase p);
    void close(Conn& c);              // drop now
    void close_after_flush(Conn& c);  // send what is staged/queued, then drop
    // Whose turn it is with one that is no player yet: ours, while its login waits for the session server (make_room).
    void is_ours(Conn& c, bool yes) { c.ours = yes, c.told_ns = now_ns_; }
    // Hand the connection to the hub: emits a Join record [InHeader][JoinTransport][blob] into
    // its port. From here on the reactor never writes this connection's outbound stream again.
    // False: the blob is larger than the hub's ring can ever take.
    bool promote_to_play(Conn& c, std::span<const u8> blob);

  private:
    friend struct InboundBench;  // (bench/bench.cpp: a packet's way from a receive buffer to its game, without a socket)
    friend struct OutboundRig;   // (tests/unit/outbound_rig.hpp: what is posted, on its way to the system, without a socket)

    // ---- the backend's (with listen(), run() and wake()) ------------------------------------
    void io_open();                 // in the constructor: what it needs before listen()
    void io_close();                // in the destructor, after the connections' sockets
    void arm_recv(Conn& c);         // one receive in flight: sets c.recv_armed
    void stop_recv(Conn& c);        // c.paused is set: the receive in flight ends, and none is armed until it is not
    void start_send(Conn& c);       // send what is at c.send_head, as far as it is `ready`: sets c.send_busy
    void shut(Conn& c, bool both);  // our FIN (and, with `both`, whatever makes the operations in flight complete)
    static void close_socket(base::Socket fd);
    // TCP_NODELAY, and "ip:port" of the other end.
    static void prepare_socket(base::Socket fd, std::string& remote);

    // ---- shared ------------------------------------------------------------------------------
    struct Port;
    // A wake has come: before anything is looked at that it may be for. Whoever finds `wake_pending_` set does not ring, because
    // the loop has yet to look; so where it is cleared the loop has to see all that was pushed by those who found it set - which
    // an exchange does, and a store does not: the processor may read the rings before others see the store, and then a push
    // between the two is neither seen nor rung for, and waits for whatever wakes the loop next
    // (tests/unit/reactor_wake_test.cpp).
    void woken() { wake_pending_.exchange(false, std::memory_order_acq_rel); }
    void adopt(base::Socket fd);  // a connection that was accepted: a slot, the sink, the first receive
    void make_room(const Conn& but);
    void begin_pass();           // what a pass of the loop does before the completions are handled
    void ask_held();             // ...with whoever is held
    void turn(u64& next_house);  // ...and once they are
    u32 wait_ms() const;         // how long the loop sleeps when nothing is reported
    void on_send(Conn& c, int res);
    void process(Conn& c, u8* data, u32 n);
    void read_header(Conn& c, const u8* data, u32 n);
    void read_kept(Conn& c);
    bool read_frames(Conn& c, const u8*& p, const u8* end);
    bool admits(Port& port, Conn& c, u32 size);
    void pass_on(Port& port, Conn& c, std::span<const u8> body);
    void hold(Conn& c);
    void pace(Conn& c);
    void close_who_has_most();
    void mark_dirty(Conn& c) {
        if (!c.dirty) {
            c.dirty = true;
            dirty_.push_back(c.slot);
        }
    }
    void flush_staged(Conn& c);
    void queue_send(Conn& c, base::ByteBuf* b);
    void go_on(Conn& c);
    bool encipher();
    bool fill_lane();
    void leave_cipher(Conn& c);
    void finish_close(Conn& c);
    void tell_to_go(Conn& c);
    void begin_linger(Conn& c);
    void free_slot(Conn& c);
    void recycle(base::ByteBuf* b);
    void drain_outbox();
    void drain_tasks();
    void housekeeping(u64 now);
    // An owner's three rings, and what the loop keeps for them.
    struct Port {
        explicit Port(u32 inbound_bytes)
            : inbound(inbound_bytes),
              recycled(16384),
              outbox(16384),
              share(inbound_bytes / 2),
              light(inbound_bytes / 128),
              spare(inbound_bytes / 4) {}
        base::SpscBytes inbound;                  // net -> owner
        base::SpscRing<base::ByteBuf*> recycled;  // net -> owner: the owner's buffers, sent
        base::SpscRing<OutMsg> outbox;            // owner -> net
        base::Bell* bell = nullptr;
        bool unseen = false;  // [loop] committed to `inbound` since it was last published
        // [loop] Records that must not be lost - a Join, a Leave, a Routed - and found the ring full, in the order they
        // are to be read in. While there are any, nothing else is written: a record never overtakes one. They go before
        // everybody else when the owner has drained (begin_pass).
        std::vector<std::vector<u8>> backlog;

        // [loop] What one connection may put into `inbound` in an epoch: from one drain of the owner's to the next (its
        // drains take all there is). `share` bytes - half of the ring: the 4 MiB of heavy stacks that a game takes of a
        // client in one burst (Game::kHeavyInflowLimit), and twice the largest packet -, and kSharePackets packets. What
        // is over that waits.
        // The last `spare` bytes are for connections that have put in less than `light` (64 KiB): however many fill their
        // share, one that says where it is and little else goes on finding room. A tick of a client that stands is 32
        // bytes here and one of a client that runs 96: of 500 clients 0.3 and 1 MB a second. The ring holds 26 and 8
        // seconds of a game that does not drain it; what comes after that waits.
        //   Of a connection that is `awaited` - the hub's, all of them, and one that was given to a game which has not said
        // anything to it yet, for its player is still on its way there - the owner only keeps what it reads (Strays), for
        // as long as that takes: ReactorConfig::most_awaited bytes of it and kSharePackets packets in all, and nothing over
        // it. The rest waits here, for whoever will read it.
        const u32 share, light, spare;
        // What this loop does for all of them together is bounded beside it. A packet that nobody reads takes no room in the
        // ring, nor does what is cut off one that is too long - but each was inflated, up to eight megabytes of noughts from
        // eight kilobytes. So what connections send over their `light` part is `heavy` whatever becomes of it, and there is
        // `share` of it for all of them in an epoch, 4 MiB (what that takes: bench, "inflate 2 MiB of noughts"). One larger
        // packet goes when there is none, and is taken from the epochs behind it.
        u32 heavy = 0;
        u32 epoch = 0;  // no two ports are in one epoch, so a connection that changes hands begins anew
        u64 read = 0;   // where its owner had come to when it began
        u64 began_ns = 0;
    };
    // Of an honest client, which sends 40 packets a second when it runs and five a tick when it fights: two seconds of them
    // that come at once are read at once. More are read a tick later.
    static constexpr u32 kSharePackets = 256;
    // An epoch of a port whose ring stands empty ends by the clock: a packet that nobody reads is counted too, and leaves
    // nothing in the ring for an owner to drain.
    static constexpr u64 kEmptyEpochNs = 50'000'000;

    // A record that must not be lost into a port: now, or from its backlog as soon as there is room.
    void push_record(Port& port, std::span<const u8> record);
    void push_control(Port& port, const InHeader& h) { push_record(port, {reinterpret_cast<const u8*>(&h), sizeof h}); }
    static bool try_record(Port& port, std::span<const u8> record);
    static void send_backlog(Port& port);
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
    // Who waits for the cipher, first come first served; and whose turn it is: `who` of a lane is a slot.
    struct Line {
        std::vector<Held> who;
        usize first = 0;
        bool empty() const { return first == who.size(); }
        void push(Held h) {
            if (first >= 64 && first >= who.size() / 2) {  // (a line that never empties does not grow for that)
                who.erase(who.begin(), who.begin() + static_cast<std::ptrdiff_t>(first));
                first = 0;
            }
            who.push_back(h);
        }
        Held pop() {
            const Held h = who[first++];
            if (empty()) who.clear(), first = 0;
            return h;
        }
    };
    Line little_, much_;
    crypto::Cfb8Lanes lanes_;
    bool ask_ = false;                            // whether there is room for them may have changed: they are asked again
    u32 epochs_ = 0;                              // the number of the last epoch that began, of any port
    u64 now_ns_ = 0;                              // when this pass of the loop began
    std::unique_ptr<std::atomic<u32>[]> unsent_;  // by slot: Conn::unsent, for the owners to read
    u64 unsent_in_all_ = 0;                       // the sum of it, of all that are not closing
    base::BufPool pool_;                          // reactor-owned buffers (pre-play output)
    u16 listen_port_ = 0;

    std::vector<std::unique_ptr<Port>> ports_;  // by owner; none of one that is not there (ReactorConfig::there)

    std::mutex task_mu_;
    std::vector<std::function<void()>> tasks_;
    std::atomic<bool> tasks_pending_{false};
};

}  // namespace net
