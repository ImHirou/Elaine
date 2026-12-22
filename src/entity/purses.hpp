// SPDX-License-Identifier: GPL-3.0-or-later
// Purses: who waits when there is more to be copied to everyone who looks than a tick can carry.
//
// A name, the components of a stack, what a block entity shows: a player decides how large they are, one click changes
// them, and each of those who look is sent a copy. Vanilla copies whatever that comes to, there and then. Here the copies are
// paid for, by whoever they are sent because of:
//
//   a purse   is a player's - for what it wears, what it makes and what it changes, while it is here - or the ground's, for what
//             nobody who is here has done: a clock under a head, a hopper, what a file held. The ground has two for each area
//             of 8 x 8 chunks (by a hash: kGrounds of them), and what is heavy, or was still owed by a player who has left, is
//             paid for out of the second: the short name of somebody's cat waits for none of that. A purse is given
//             kPerTick a tick and saves up to kMost. One that is empty makes its own things wait, and nobody else's.
//   at once   goes what is small, while its purse is not empty (pay).
//   owed      is the rest: all that is heavy, and what is small while the purse is empty (owe). A thing is owed once, however
//             often it changes meanwhile, and told as it is when its turn comes (settle): the things of a purse in the order
//             they came, the purses in turn, each thing to as many at a time as there are bytes for.
//   a tick    has room for so much of all purses together: kAtOnce, kOwed, and kBig for what is so large that telling it
//             to one is a tick's worth and more - such things wait for each other, and hold nothing else up.
//
// What is counted is bytes copied and enciphered, once for each who gets them: 1 MiB of that is 3 ms of AES-CFB8
// (docs/architecture.md, "Networking"). To deflate them, once, is taken to cost three times as much; that is a guess, and so
// is every number here: chosen, not measured.
//
// Tick thread only.
#pragma once

#include <algorithm>
#include <span>
#include <vector>

#include "base/buf.hpp"

namespace entity {

class Purses {
  public:
    static constexpr i64 kPerTick = 256 << 10;   // 5 MiB a second
    static constexpr i64 kMost = 16 << 20;       // a box of thirty kilobytes held up before five hundred
    static constexpr i64 kAtOnce = 2 << 20;      // of all purses together, in a tick: what goes at once,
    static constexpr i64 kOwed = 4 << 20;        // what was owed,
    static constexpr i64 kBig = 1 << 20;         // and of that what is big: a telling may cost more, and the next waits until
    static constexpr u32 kBigBytes = 64u << 10;  // the ticks have made up for it. (Big: a copy of more than this.)
    static constexpr i64 kTurn = 256 << 10;      // what a purse spends before the next one has its turn
    static constexpr i64 kVisit = 128;           // what a thing costs at the least: to find that nobody looks at it any more
    static constexpr u32 kGrounds = 64;
    static constexpr u32 kNobody = ~0u;

    // What may be owed of a thing (Debt::parts). Of an entity: a bit for each EquipmentSlot, what it holds or wears there; its
    // name; the stack it is, lying on the ground or in flight. Of a block entity there is but its tag.
    static constexpr u32 kSlots = 0xFF, kName = 1u << 8, kStack = 1u << 9, kTag = 1u << 31;

    struct Debt {
        u64 what = 0;                        // an entity's handle; the place of a block entity, packed
        u32 parts = 0;                       // 0: this one is free
        u32 bytes = 0;                       // of a copy, about
        u32 purse = 0;                       // who pays for it...
        u32 ground = 0;                      // ...and who does when that player has left (a `heavy` one)
        u32 prev = kNobody, next = kNobody;  // the purse's things, in the order they came
        bool all = false;                    // owed to everyone who sees it when it is told; else to the seats in `to`
        bool done = false;                   // everyone has been told
        std::vector<u64> to;                 // a bit a seat
        std::vector<u8> framed;              // its packets, of one that was told to some and is to be told to others
        bool owes(u32 seat) const { return all || (to.size() > seat >> 6 && (to[seat >> 6] >> (seat & 63) & 1)); }
    };

    explicit Purses(u32 seats) : seats_(seats), purse_(seats + 2 * kGrounds) {}

    // The purse of a player is that of its seat. These are those of the ground a chunk is part of: the one for what is `heavy`,
    // and for whatever a player who has left still owed; and the one for the rest.
    u32 ground(i32 cx, i32 cz, bool heavy) const {
        static_assert(kGrounds == 64);
        const u32 area = ((static_cast<u32>(cx >> 3) * 0x9E3779B1u) ^ (static_cast<u32>(cz >> 3) * 0x85EBCA77u)) >> 26;
        return seats_ + (heavy ? kGrounds : 0) + area;
    }
    void open(u32 seat);   // a player comes: its purse is full
    void close(u32 seat);  // it leaves: what it still owed is the ground's to pay (Owed::ground)

    // So many bytes, of all copies together, on this purse, now. False: it is empty, or the tick has no room for them. (What
    // goes may be more than the purse holds: it is in debt then, and stays empty for as long as that takes.)
    bool pay(u32 purse, u64 bytes) {
        Purse& p = filled(purse);
        if (p.left <= 0 || static_cast<i64>(bytes) > at_once_) return false;
        p.left -= static_cast<i64>(bytes);
        at_once_ -= static_cast<i64>(bytes);
        return true;
    }
    static constexpr u64 framing(u64 bytes) { return 3 * bytes; }

    // The debt `id`, if that is still one of the thing `what` (the parts of an entity, or - `tag` - a block entity's tag).
    const Debt* find(u32 id, u64 what, bool tag) const {
        if (id >= debts_.size()) return nullptr;
        const Debt& d = debts_[id];
        return d.parts != 0 && d.what == what && ((d.parts & kTag) != 0) == tag ? &d : nullptr;
    }
    // Something of a thing is owed: to everyone who sees it, for it has changed, or (`seat`) to one who has just come to see it.
    // `known`: the debt the caller remembers of that thing, if any; what comes back is what it is to remember. One there is
    // already keeps its place, unless another has to pay for it now.
    struct Owed {
        u64 what;
        u32 parts, bytes;  // all the parts that are owed, those of before too
        u32 purse, ground;
    };
    u32 owe(u32 known, const Owed& owed, u32 seat = kNobody);
    // Of a debt there is: these parts of it have been told to everyone, or are gone...
    void no_more(u32 id, u32 parts);
    // ...or whoever is owed something is owed these as well.
    void more(u32 id, u32 parts);

    bool waiting() const { return !waiting_.empty(); }
    // What is owed is told, as far as the purses and this tick go. `tell(debt, most)` writes one out, to as many as `most`
    // bytes last for (hand_out), and returns what that came to. It owes nothing new.
    template <class Tell>
    void settle(Tell&& tell) {
        for (usize i = 0; i < waiting_.size();) {
            Purse& p = filled(waiting_[i]);
            bool paid = false;
            for (i64 turn = kTurn; turn > 0 && p.left > 0 && p.first != kNobody;) {
                const u32 id = p.first;
                Debt& d = debts_[id];
                i64& room = d.bytes > kBigBytes ? big_ : owed_;
                if (room <= 0) break;
                const i64 spent = std::max(tell(d, std::min({turn, p.left, room})), kVisit);
                turn -= spent, p.left -= spent, room -= spent;
                paid = true;
                if (d.done) strike(id);
            }
            if (p.first == kNobody) continue;  // (it waits no more, and the next has come into its place)
            // Who has had its turn goes behind all the others. Who had to be passed over keeps its place before them.
            if (paid)
                std::rotate(waiting_.begin() + static_cast<std::ptrdiff_t>(i),
                            waiting_.begin() + static_cast<std::ptrdiff_t>(i) + 1, waiting_.end());
            else
                ++i;
        }
    }
    // `packets`, the debt's, to those of `rows` - players who see the thing and are owed it - whom `most` bytes last for, and to
    // one at the least. What that came to. (`seat_of`: the seat of a row.)
    i64 hand_out(Debt& d, std::span<const u32> rows, const u32* seat_of, std::span<const u8> packets, i64 most,
                 base::ByteBuf* const* outs);

    void next_tick() {
        ++tick_;
        at_once_ = kAtOnce, owed_ = kOwed;
        big_ = std::min(big_ + kBig, kBig);
    }

  private:
    struct Purse {
        i64 left = kMost;  // as of `tick`; below nothing: what it is in debt
        u64 tick = 0;
        u32 first = kNobody, last = kNobody;  // what it has to pay for
    };
    Purse& filled(u32 purse) {
        Purse& p = purse_[purse];
        p.left = std::min(kMost, p.left + static_cast<i64>(tick_ - p.tick) * kPerTick);
        p.tick = tick_;
        return p;
    }
    void link(u32 id, u32 purse);
    void unlink(u32 id);
    void strike(u32 id);

    u32 seats_;
    u64 tick_ = 0;
    i64 at_once_ = kAtOnce, owed_ = kOwed, big_ = kBig;  // what this tick has room for
    std::vector<Purse> purse_;                           // the seats', then the grounds', then those for what is heavy there
    std::vector<u32> waiting_;                           // the purses that owe something, the next to have its turn first
    std::vector<Debt> debts_;
    std::vector<u32> free_;
};

}  // namespace entity
