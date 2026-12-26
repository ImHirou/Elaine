// SPDX-License-Identifier: GPL-3.0-or-later
// What is posted for a connection, on its way through the reactor's cipher (net::Reactor::go_on, encipher): every byte once and
// in its order, whoever posted it and however the system takes it; who is served before whom; and what does not wait for it.
// Without a socket: tests/unit/outbound_rig.hpp. (With one: ReactorPorts, hub_test.cpp.)
#include <gtest/gtest.h>

#if !defined(_WIN32)

#include <algorithm>
#include <array>
#include <random>
#include <vector>

#include "cfb8_ref.hpp"
#include "net/reactor.hpp"
#include "outbound_rig.hpp"
#include "server/settings.hpp"

namespace {

using net::OutboundRig;
using net::OutKind;
using Key = std::array<u8, 16>;

Key key_of(std::mt19937& rng) {
    Key key;
    for (u8& b : key) b = static_cast<u8>(rng());
    return key;
}

base::ByteBuf* buffer(u32 n, u32 owner, u8 of = 's') {
    auto* b = new base::ByteBuf(n);
    std::memset(b->reserve(n), of, n);
    b->len = n;
    b->tag = net::buf_tag(owner);
    return b;
}

// Every send that is out is taken whole, and whatever comes of that.
void take_all(OutboundRig& rig) {
    while (!rig.out.empty()) rig.taken(0, static_cast<i32>(rig.out[0].bytes));
}

// The buffers that came back to an owner, freed.
u32 free_returned(OutboundRig& rig, u32 owner) {
    u32 n = 0;
    for (base::ByteBuf* b; rig.r.recycled(owner).pop(b); ++n) delete b;
    return n;
}

}  // namespace

// Three owners write to a few connections, hand them to each other, tell some to go; the system takes what it is given in pieces
// of any size; some connections break in the middle. Whoever is at the other end reads what was written to it, and nothing else.
TEST(ReactorCipher, EveryByteGoesOnceAndInOrder) {
    constexpr u32 kConns = 24, kOwners = 3, kSteps = 2000;
    struct End {
        u32 slot = 0, gen = 0, owner = 0;
        bool enciphered = false, told_to_go = false, broken = false;
        Key key{};
        std::vector<u8> said, came;
    };
    for (u32 seed = 1; seed <= 3; ++seed) {
        std::mt19937 rng(seed);
        net::ReactorConfig rc = OutboundRig::config(kConns, kOwners);
        OutboundRig rig(rc);
        std::vector<End> ends;
        std::array<i32, kConns> at{};  // by slot: whose it is, among `ends`
        at.fill(-1);
        const auto connect = [&] {
            End e;
            e.key = key_of(rng);
            e.enciphered = rng() % 6 != 0;
            e.owner = rng() % kOwners;
            const net::Conn& c = rig.play(e.owner, e.enciphered ? e.key.data() : nullptr);
            e.slot = c.slot, e.gen = c.gen;
            at[c.slot] = static_cast<i32>(ends.size());
            ends.push_back(std::move(e));
        };
        const auto size = [&]() -> u32 {
            switch (rng() % 16) {
                case 0: return 1 + rng() % (200u << 10);
                case 1:
                case 2:
                case 3: return 1 + rng() % (40u << 10);
                case 4: return net::kCipherPiece * (1 + rng() % 2);
                case 5: return net::kCipherLittle + rng() % 2;
                default: return 1 + rng() % 900;
            }
        };
        // One of the sends that are out: what was taken of it is what the other end reads next.
        const auto take = [&](bool all) {
            if (rig.out.empty()) return;
            const usize i = rng() % rig.out.size();
            const OutboundRig::Begun sent = rig.out[i];
            ASSERT_GE(at[sent.slot], 0);
            End& e = ends[static_cast<usize>(at[sent.slot])];
            ASSERT_GT(sent.bytes, 0u);
            ASSERT_LE(sent.bytes, e.enciphered ? net::kCipherPiece : net::kSendPiece);
            if (e.broken) return rig.taken(i, -1);  // (its socket is shut: what was out fails)
            const u32 n = all || rng() % 4 ? sent.bytes : 1 + rng() % sent.bytes;
            e.came.insert(e.came.end(), sent.at, sent.at + n);
            rig.taken(i, static_cast<i32>(n));
        };
        // Who has gone is let go of by its owner, and its slot is another's.
        const auto read_ports = [&] {
            for (u32 owner = 0; owner < kOwners; ++owner) {
                free_returned(rig, owner);
                const u8* rec;
                u32 n;
                while (rig.r.inbound(owner).front(rec, n)) {
                    net::InHeader h;
                    std::memcpy(&h, rec, sizeof h);
                    if (h.kind == net::InKind::Leave) {
                        ASSERT_TRUE(ends[static_cast<usize>(at[h.slot])].broken);
                        ASSERT_TRUE(rig.r.post(owner, {h.slot, h.gen, OutKind::Release, 0, nullptr}));
                        at[h.slot] = -1;
                    }
                    rig.r.inbound(owner).pop(n);
                }
                rig.r.inbound(owner).release();
            }
        };
        for (u32 i = 0; i < kConns / 2; ++i) connect();
        for (u32 step = 0; step < kSteps; ++step) {
            const u32 slot = rng() % kConns;
            End* e = at[slot] >= 0 ? &ends[static_cast<usize>(at[slot])] : nullptr;
            const u32 what = rng() % 1000;
            if (what < 450) {
                if (!e || e->broken) continue;
                base::ByteBuf* b = buffer(size(), e->owner);
                const u32 first = rng();
                for (u32 i = 0; i < b->len; ++i) b->data[i] = static_cast<u8>((first + i * 2654435761u) >> 24);
                // (What is posted behind the word to go is sent to nobody.)
                if (!e->told_to_go) e->said.insert(e->said.end(), b->data, b->data + b->len);
                const bool go = !e->told_to_go && rng() % 400 == 0;
                e->told_to_go |= go;
                ASSERT_TRUE(rig.r.post(e->owner, {e->slot, e->gen, go ? OutKind::SendClose : OutKind::Send, 0, b}));
            } else if (what < 500) {
                if (!e || e->broken) continue;
                const u32 to = (e->owner + 1 + rng() % (kOwners - 1)) % kOwners;
                ASSERT_TRUE(rig.r.post(e->owner, {e->slot, e->gen, OutKind::Route, to, nullptr}));
                rig.pass();  // (the new owner says nothing before it has read that the connection is its)
                e->owner = to;
            } else if (what < 504) {
                if (!e || e->broken) continue;
                rig.pass();  // (what was posted for it is with the reactor)
                e->broken = true;
                rig.break_off(slot);
            } else if (what < 510) {
                rig.pass();
                read_ports();
                rig.pass();
                if (rig.free_slots() != 0) connect();
            } else if (what < 800) {
                take(false);
            } else {
                if (rng() % 8 == 0) rig.r.wake();
                rig.pass();
                rig.unring();
                read_ports();
            }
            if (HasFatalFailure()) return;
        }
        for (u32 passes = 0; !rig.idle() || !rig.out.empty(); ++passes) {
            ASSERT_LT(passes, 100000u);
            rig.pass();
            while (!rig.out.empty()) {
                take(true);
                if (HasFatalFailure()) return;
            }
        }
        rig.pass();
        read_ports();
        usize whole = 0;
        for (End& e : ends) {
            if (e.enciphered) {
                Cfb8Ref ref(e.key.data(), false);
                ref.run(e.came.data(), e.came.size());
            }
            if (e.broken) {
                ASSERT_LE(e.came.size(), e.said.size());
                e.said.resize(e.came.size());
            } else {
                EXPECT_EQ(rig.r.unsent(e.slot), 0u);
                ++whole;
            }
            EXPECT_TRUE(e.came == e.said) << "seed " << seed << ", slot " << e.slot << ": " << e.came.size() << " bytes came, "
                                          << e.said.size() << " were sent";
        }
        EXPECT_GT(whole, 4u);
        EXPECT_GT(ends.size(), whole);
        EXPECT_EQ(rig.unsent_in_all(), 0u);
    }
}

// Much to do at once: the first have theirs while the last are not begun, eight at a time and a part of it in a pass - and the
// loop does not sleep before all of it is done.
TEST(ReactorCipher, TheFirstAreSentBeforeTheLastAreBegun) {
    constexpr u32 kConns = 64, kBytes = 32u << 10;
    OutboundRig rig(OutboundRig::config(kConns));
    std::mt19937 rng(1);
    std::vector<base::ByteBuf*> bufs;
    for (u32 i = 0; i < kConns; ++i) {
        const Key key = key_of(rng);
        const net::Conn& c = rig.play(1, key.data());
        bufs.push_back(buffer(kBytes, 1));
        ASSERT_TRUE(rig.r.post(1, {c.slot, c.gen, OutKind::Send, 0, bufs.back()}));
    }
    const auto untouched = [&] {
        return static_cast<u32>(std::ranges::count_if(bufs, [](const base::ByteBuf* b) {
            return std::all_of(b->data, b->data + 32, [](u8 byte) { return byte == 's'; });
        }));
    };
    EXPECT_TRUE(rig.idle());
    u32 passes = 0;
    while (rig.out.empty()) {
        rig.pass();
        ASSERT_LE(++passes, kBytes / net::kCipherPass);
        EXPECT_FALSE(rig.idle());
    }
    EXPECT_EQ(passes, kBytes / net::kCipherPass);  // (each pass did its part of the first eight and no more)
    EXPECT_EQ(rig.out.size(), 8u);
    EXPECT_GE(untouched(), kConns - 16);
    while (!rig.idle()) {
        rig.pass();
        ASSERT_LE(++passes, (kConns / 8 + 1) * (kBytes / net::kCipherPass));
    }
    EXPECT_EQ(rig.out.size(), kConns);
    EXPECT_EQ(untouched(), 0u);
    take_all(rig);
    EXPECT_EQ(free_returned(rig, 1), kConns);
}

// Forty who are sent the ground they stand on, 256 KiB each and posted first, and a hundred who are told what a tick has to
// say: those do not wait for the forty, each of whom has not even had its first piece by then - and the forty go on meanwhile.
TEST(ReactorCipher, WhoIsToldLittleDoesNotWaitForWhoIsSentMuch) {
    constexpr u32 kMuch = 40, kLittle = 100;
    OutboundRig rig(OutboundRig::config(kMuch + kLittle));
    std::mt19937 rng(2);
    std::vector<bool> little(kMuch + kLittle);
    for (u32 i = 0; i < kMuch + kLittle; ++i) {
        const Key key = key_of(rng);
        const net::Conn& c = rig.play(1, key.data());
        little[c.slot] = i >= kMuch;
        ASSERT_TRUE(rig.r.post(1, {c.slot, c.gen, OutKind::Send, 0, buffer(i < kMuch ? 256u << 10 : 4000, 1)}));
    }
    u32 told = 0;
    u64 sent = 0;
    const auto take = [&] {
        while (!rig.out.empty()) {
            const OutboundRig::Begun s = rig.out[0];
            if (little[s.slot])
                ++told;
            else
                sent += s.bytes;
            rig.taken(0, static_cast<i32>(s.bytes));
        }
    };
    while (told < kLittle) {
        rig.pass();
        take();
        ASSERT_FALSE(rig.idle());
    }
    EXPECT_GT(sent, 0u);
    EXPECT_LT(sent, u64{kMuch / 2} * net::kCipherPiece);
    while (!rig.idle()) {
        rig.pass();
        take();
    }
    EXPECT_EQ(sent, u64{kMuch} * (256u << 10));
    EXPECT_EQ(free_returned(rig, 1), kMuch + kLittle);
}

// An owner that has rung is heard after a look's worth of it, not after a pass's: what it posted may be a Route, and it waits.
TEST(ReactorCipher, AnOwnerThatRingsIsHeard) {
    OutboundRig rig(OutboundRig::config(1));
    std::mt19937 rng(3);
    const Key key = key_of(rng);
    const net::Conn& c = rig.play(1, key.data());
    const auto passes = [&](bool rung) {
        EXPECT_TRUE(rig.r.post(1, {c.slot, c.gen, OutKind::Send, 0, buffer(net::kCipherPass, 1)}));
        u32 n = 0;
        while (rig.out.empty() && n < 100) {
            if (rung) rig.r.wake();
            rig.pass();
            rig.unring();
            ++n;
        }
        take_all(rig);
        return n;
    };
    EXPECT_EQ(passes(false), 1u);
    EXPECT_EQ(passes(true), net::kCipherPass / net::kCipherLook);
    free_returned(rig, 1);
}

// One that closes while it stands in the line leaves its place there, and by the time its turn comes its slot is another's - who
// stands in the line too. That one is enciphered once, in its own turn.
TEST(ReactorCipher, APlaceInTheLineIsNobodyElses) {
    constexpr u32 kBig = crypto::Cfb8Lanes::kLanes;
    OutboundRig rig(OutboundRig::config(kBig + 1));
    std::mt19937 rng(5);
    std::vector<u8> came;
    const auto say = [&](const net::Conn& c, u32 n, u8 of) {
        ASSERT_TRUE(rig.r.post(1, {c.slot, c.gen, OutKind::Send, 0, buffer(n, 1, of)}));
    };
    for (u32 i = 0; i < kBig; ++i) say(rig.play(1, key_of(rng).data()), net::kCipherPiece, 'b');
    rig.pass();  // (all lanes are taken, for some passes yet)
    const net::Conn& gone = rig.play(1, key_of(rng).data());
    const u32 slot = gone.slot, gen = gone.gen;
    say(gone, 100, 'g');
    rig.pass();
    ASSERT_EQ(gone.in_cipher, net::Conn::InCipher::kLittle);
    rig.break_off(slot);
    ASSERT_TRUE(rig.r.post(1, {slot, gen, OutKind::Release, 0, nullptr}));
    rig.pass();
    ASSERT_EQ(rig.free_slots(), 1u);

    const Key key = key_of(rng);
    const net::Conn& here = rig.play(1, key.data());
    ASSERT_EQ(here.slot, slot);
    ASSERT_NE(here.gen, gen);
    say(here, 100, 'h');
    say(here, 3000, 'i');
    rig.pass();
    ASSERT_TRUE(rig.out.empty());  // (both of them are in the line now, and no lane has come free)
    for (u32 passes = 0; !rig.idle() || !rig.out.empty(); ++passes) {
        ASSERT_LT(passes, 1000u);
        rig.pass();
        while (!rig.out.empty()) {
            const OutboundRig::Begun s = rig.out[0];
            if (s.slot == slot) came.insert(came.end(), s.at, s.at + s.bytes);
            rig.taken(0, static_cast<i32>(s.bytes));
        }
    }
    std::vector<u8> said(100, 'h');
    said.insert(said.end(), 3000, 'i');
    Cfb8Ref ref(key.data(), false);
    ref.run(came.data(), came.size());
    EXPECT_TRUE(came == said) << came.size() << " bytes came";
    EXPECT_EQ(free_returned(rig, 1), kBig + 3);
}

// The word to go without a last word, behind what waits in the line, in a lane, with a send out, and behind nothing: the FIN
// comes behind the last byte, and what is posted after it is sent to nobody.
TEST(ReactorCipher, ToGoWithNothingToSay) {
    enum { kInLine, kInLane, kSending, kNothing };
    for (const u32 state : {kInLine, kInLane, kSending, kNothing}) {
        OutboundRig rig(OutboundRig::config(crypto::Cfb8Lanes::kLanes + 1));
        std::mt19937 rng(6);
        const Key key = key_of(rng);
        const net::Conn& c = rig.play(1, key.data());
        const auto post = [&](const net::Conn& to, OutKind kind, base::ByteBuf* b) {
            ASSERT_TRUE(rig.r.post(1, {to.slot, to.gen, kind, 0, b}));
        };
        if (state == kInLine) {
            for (u32 i = 0; i < crypto::Cfb8Lanes::kLanes; ++i)
                post(rig.play(1, key_of(rng).data()), OutKind::Send, buffer(net::kCipherPiece, 1));
            rig.pass();
        }
        if (state != kNothing) {
            post(c, OutKind::Send, buffer(90000, 1));
            post(c, OutKind::Send, buffer(7, 1));
            rig.pass();
            while (state == kSending && rig.out.empty()) rig.pass();
            ASSERT_EQ(rig.out.empty(), state != kSending);
            ASSERT_EQ(c.in_cipher != net::Conn::InCipher::kNo, state != kSending);
        }
        post(c, OutKind::SendClose, nullptr);
        post(c, OutKind::Send, buffer(500, 1));
        rig.pass();
        EXPECT_TRUE(c.close_after_send);
        EXPECT_EQ(c.lingering, state == kNothing) << state;
        usize came = 0;
        while (!rig.idle() || !rig.out.empty()) {
            rig.pass();
            while (!rig.out.empty()) {
                const OutboundRig::Begun s = rig.out[0];
                if (s.slot == c.slot) {
                    EXPECT_FALSE(c.lingering);
                    came += s.bytes;
                }
                rig.taken(0, static_cast<i32>(s.bytes));
            }
        }
        EXPECT_TRUE(c.lingering) << state;
        EXPECT_EQ(came, state == kNothing ? 0u : 90007u) << state;
        free_returned(rig, 1);
    }
}

// Who takes less than a mebibyte in ten seconds of what has long been too much is closed, though something of it goes with every
// second - in the pieces of the cipher, as in larger ones -, and who takes that much is not.
TEST(ReactorCipher, HowFastItGoesIsTheSameInAnyPieces) {
    net::ReactorConfig rc = OutboundRig::config(1);
    rc.most_unsent = 1u << 20;
    static_assert(net::kSendPiece == 16 * net::kCipherPiece);
    for (const u32 pieces : {15u, 16u}) {
        OutboundRig rig(rc);
        std::mt19937 rng(7);
        net::Conn& c = rig.play(1, key_of(rng).data());
        const auto say = [&](u32 n) { ASSERT_TRUE(rig.r.post(1, {c.slot, c.gen, OutKind::Send, 0, buffer(n, 1)})); };
        // (The time that passes is taken off the last that is known of it.)
        const auto wait = [&](u64 ns) { c.took_ns -= ns; };
        say(4u << 20);
        for (u32 i = 0; i < pieces; ++i) {
            wait(rc.no_progress_ns / 16);
            while (rig.out.empty()) rig.pass();
            ASSERT_EQ(rig.out[0].bytes, net::kCipherPiece);
            rig.taken(0, static_cast<i32>(net::kCipherPiece));
        }
        EXPECT_FALSE(c.closing);
        wait(rc.no_progress_ns / 8);
        say(1);  // (looked at whenever more is posted)
        rig.pass();
        EXPECT_EQ(c.closing || c.zombie, pieces == 15) << pieces;
        while (!rig.out.empty()) rig.taken(0, -1);
        free_returned(rig, 1);
    }
}

// The answer to a login's key may come before the system has said that it took what asked for it. What was queued while there was
// no cipher goes as it is, and the first byte behind it is the first of the cipher's stream.
TEST(ReactorCipher, WhatWasQueuedBeforeTheKeyGoesPlain) {
    OutboundRig rig(OutboundRig::config(1));
    std::mt19937 rng(4);
    const Key key = key_of(rng);
    net::Conn& c = rig.connect();
    const auto stage = [&](std::string_view s) { rig.r.send_raw_frames(c, {reinterpret_cast<const u8*>(s.data()), s.size()}); };
    std::vector<u8> came;
    const auto take = [&](u32 most) {
        ASSERT_EQ(rig.out.size(), 1u);
        const OutboundRig::Begun s = rig.out[0];
        const u32 n = std::min(s.bytes, most);
        came.insert(came.end(), s.at, s.at + n);
        rig.taken(0, static_cast<i32>(n));
    };
    stage("who are you, ");
    rig.pass();
    take(4);  // (the rest of it is still out as the key comes)
    stage("and what is the key? ");
    rig.r.enable_encryption(c, key.data());
    stage("welcome");
    rig.pass();
    for (u32 i = 0; i < 4 && !rig.out.empty(); ++i) {
        take(~0u);
        rig.pass();
    }
    ASSERT_EQ(came.size(), 41u);
    Cfb8Ref ref(key.data(), false);
    ref.run(came.data() + 34, 7);
    EXPECT_EQ(std::string(came.begin(), came.end()), "who are you, and what is the key? welcome");
}

// How many reactors there are where nobody says.
TEST(ReactorCipher, AsManyReactorsAsAreWorthIt) {
    server::Settings s;
    const auto reactors = [&](u32 seats, u32 processors) {
        s.max_players = seats;
        return server::net_threads_for(s, processors);
    };
    EXPECT_EQ(reactors(24, 64), 1u);  // a small server has one, whatever machine it shares
    EXPECT_EQ(reactors(250, 64), 1u);
    EXPECT_EQ(reactors(251, 64), 2u);
    EXPECT_EQ(reactors(500, 64), 2u);
    EXPECT_EQ(reactors(2000, 64), 8u);
    EXPECT_EQ(reactors(2000, 16), 4u);  // no more than a quarter of the processors
    EXPECT_EQ(reactors(500, 8), 2u);
    EXPECT_EQ(reactors(500, 7), 1u);
    EXPECT_EQ(reactors(500, 1), 1u);
    EXPECT_EQ(reactors(100000, 1024), server::kMostNetThreads);
    s.spare_seats = 1;  // (an operator's seat beside them)
    EXPECT_EQ(reactors(250, 64), 2u);
    s.online_mode = false;  // nothing is enciphered
    EXPECT_EQ(reactors(2000, 64), 1u);
}

#endif
