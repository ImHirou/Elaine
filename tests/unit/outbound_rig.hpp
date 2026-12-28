// SPDX-License-Identifier: GPL-3.0-or-later
// A reactor whose system is whoever holds it: what is posted for a connection goes through the queue, the cipher and the sends
// as in Reactor::run, a pass at a time, and a send that was begun stands in `out` until it is said how much of it was taken. No
// socket, no thread, no clock. (tests/unit/reactor_cipher_test.cpp, bench/net_bench.cpp. Of the io_uring backend: a send is
// read off the request that was written for it, which is never handed in.)
#pragma once

#if !defined(_WIN32)

#include <fcntl.h>
#include <liburing.h>

#include <cstdlib>
#include <vector>

#include "net/reactor.hpp"

namespace net {

struct OutboundRig {
    struct Nobody final : PreSink {
        void on_open(Reactor&, Conn&) override {}
        void on_frame(Reactor&, Conn&, std::span<const u8>) override {}
        void on_close(Reactor&, Conn&) override {}
    } nobody;
    Reactor r;
    struct Begun {
        u32 slot;
        const u8* at;
        u32 bytes;
    };
    std::vector<Begun> out;

    static ReactorConfig config(u32 conns, u32 owners = 2) {
        ReactorConfig rc;
        rc.max_conns = conns;
        rc.owners = owners;
        rc.inbound_ring_bytes = rc.hub_ring_bytes = 1u << 16;  // (nobody says anything: a word of who has gone or was handed on)
        return rc;
    }
    explicit OutboundRig(const ReactorConfig& rc) : r(rc, nobody, 0) {
        if (io_uring_queue_init(4096, &r.ring_, 0) < 0) std::abort();
        r.ring_ok_ = true;
    }

    Conn& conn(u32 slot) { return r.conns_[slot]; }
    u64 unsent_in_all() const { return r.unsent_in_all_; }
    // It would sleep now: nothing waits for the cipher.
    bool idle() const { return r.wait_ms() != 0; }
    // A wake has come, as the loop hears it.
    void unring() { r.woken(); }
    // ...and what the owners posted is read, and nothing else is done.
    void hear() {
        r.woken();
        r.drain_outbox();
    }
    void ring() { r.wake_pending_.store(true); }  // (without the word to the system)
    bool rung() const { return r.wake_pending_.load(); }

    // A connection that has just come; in play, and `owner`'s, with a key for what it is sent.
    Conn& connect() {
        Conn& c = r.conns_[r.free_slots_.back()];
        r.free_slots_.pop_back();
        c.fd = ::open("/dev/null", O_RDWR | O_CLOEXEC);  // (something that can be closed)
        c.open = true;
        r.sockets_.fetch_add(1);
        r.set_phase(c, Phase::Login);
        return c;
    }
    Conn& play(u32 owner, const crypto::StreamKey* key) {
        Conn& c = connect();
        if (key) r.enable_encryption(c, {}, *key);
        r.set_phase(c, Phase::Play);
        c.owner = static_cast<u8>(owner);
        return c;
    }
    Conn& play(u32 owner, const crypto::StreamKey& key) { return play(owner, &key); }

    usize free_slots() const { return r.free_slots_.size(); }
    // Its line breaks, as a receive tells: whatever is out fails (taken(i, -1)).
    void break_off(u32 slot) { r.close(r.conns_[slot]); }

    void pass() {
        r.begin_pass();
        u64 never = ~u64{0};
        r.turn(never);
        collect();
    }
    // Of a send that was begun `res` bytes were taken; 0 or less: it failed. (The connection may have begun its next by then.)
    void taken(usize i, i32 res) {
        const u32 slot = out[i].slot;
        out[i] = out.back();
        out.pop_back();
        r.on_send(r.conns_[slot], res);
        collect();
    }

  private:
    void collect() {
        io_uring_sq& sq = r.ring_.sq;
        for (u32 i = sq.sqe_head; i != sq.sqe_tail; ++i) {
            const io_uring_sqe& s = sq.sqes[i & sq.ring_mask];
            if (s.opcode == IORING_OP_SEND)
                out.push_back({static_cast<u32>(s.user_data), reinterpret_cast<const u8*>(s.addr), s.len});
        }
        sq.sqe_tail = sq.sqe_head;
    }
};

}  // namespace net

#endif
