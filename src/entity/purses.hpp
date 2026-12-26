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
//   owed      is the rest: all that is heavy, and what is small while the purse is empty (owe). Each part of a thing is owed
//             once, however often it changes meanwhile, and told as it is when its turn comes (settle): the debts of a purse
//             in the order they came, the purses in turn, each debt to as many at a time as there is time for.
//   a tick    has room for so much of all purses together: kAtOnce, and kOwed. Of what is so large that telling it to one is
//             a tick's worth and more, one is told in a tick that has told nothing else of what is owed, and the next when
//             the ticks have made up for it (kBig). Such things wait for each other, and stand in no small thing's way:
//             a purse has a list of them by itself.
//
// What is counted is the time it takes, as the bytes that are enciphered in as much of it: 1 MiB is 3 ms of AES-CFB8. (Not on
// this thread, which only copies them: on the reactors', net::Reactor::encipher, who have everything else to send as well.)
// That is with eight buffers side by side. One that is longer than all others goes through the cipher alone, at a
// quarter of the speed (docs/architecture.md, "AES-CFB8"), and four such as fast as one: so to tell one player costs what it
// costs to tell four (copies). To deflate it, once, is taken to cost as much as three copies (framing). That is a guess, and
// so is every number here: chosen, not measured.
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
    static constexpr i64 kMost = 32 << 20;       // a box of thirty kilobytes held up before five hundred, twice
    static constexpr i64 kAtOnce = 2 << 20;      // of all purses together, in a tick: what goes at once,
    static constexpr i64 kOwed = 2 << 20;        // and what was owed.
    static constexpr i64 kBig = 1 << 20;         // Of that what is big: a telling may cost more, and the next waits until the
    static constexpr u32 kBigBytes = 64u << 10;  // ticks have made up for it. (Big: a copy of more than this.)
    static constexpr i64 kTurn = 256 << 10;      // what a purse spends before the next one has its turn
    static constexpr i64 kVisit = 512;           // what a debt costs at the least: to find that nobody looks at it any more
    static constexpr u32 kGrounds = 64;
    static constexpr u32 kNobody = ~0u;

    // The parts of a thing, each owed by itself: a body may have a megabyte in every hand and on every limb. Of an entity: a bit
    // for each EquipmentSlot, what it holds or wears there; its name; the stack it is, lying on the ground or in flight. Of a
    // block entity there is but its tag.
    static constexpr u32 kSlots = 0xFF, kName = 1u << 8, kStack = 1u << 9, kTag = 1u << 31;
    static constexpr u32 kParts = 10;  // of an entity

    struct Debt {
        u64 what = 0;                        // an entity's handle; the place of a block entity, packed
        u32 part = 0;                        // 0: this one is free
        u32 bytes = 0;                       // of a copy, about
        u32 purse = 0;                       // who pays for it...
        u32 ground = 0;                      // ...and who does when that player has left (a `heavy` one)
        u32 prev = kNobody, next = kNobody;  // the purse's debts, in the order they came: the big ones, or the others
        bool big = false;                    // which of the two lists it is in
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

    // What it costs to frame so many bytes, and to give a copy of them to each of so many players.
    static constexpr u64 framing(u64 bytes) { return 3 * bytes; }
    static constexpr u64 copies(u64 bytes, u64 players) { return players ? bytes * std::max<u64>(players, 4) : 0; }

    // So much on this purse, now. False: it is empty, or the tick has no room for that. (What goes may be more than the purse
    // holds: it is in debt then, and stays empty for as long as that takes.)
    bool pay(u32 purse, u64 cost) {
        Purse& p = filled(purse);
        if (p.left <= 0 || static_cast<i64>(cost) > at_once_) return false;
        p.left -= static_cast<i64>(cost);
        at_once_ -= static_cast<i64>(cost);
        return true;
    }

    // The debt `id`, if that is still this part of the thing `what`.
    const Debt* find(u32 id, u64 what, u32 part) const {
        if (id >= debts_.size()) return nullptr;
        const Debt& d = debts_[id];
        return d.part == part && d.what == what ? &d : nullptr;
    }
    // A part of a thing is owed: to everyone who sees it, for it has changed, or (`seat`) to one who has just come to see it.
    // `known`: the debt the caller remembers of that part, if any; what comes back is what it is to remember. One there is
    // already keeps its place, unless another has to pay for it now.
    struct Owed {
        u64 what;
        u32 part, bytes;
        u32 purse, ground;
    };
    u32 owe(u32 known, const Owed& owed, u32 seat = kNobody);
    // A debt there is: it is owed no more, for everyone has been told or it is gone...
    void forgive(u32 id);
    // ...or what was this part of the thing is that one now, and is owed to the same.
    void becomes(u32 id, u32 part);

    bool waiting() const { return !waiting_[0].empty() || !waiting_[1].empty(); }
    // What is owed is told, as far as the purses and this tick go. `tell(debt, most)` writes one out, to as many as `most`
    // lasts for (hand_out), and returns what that came to. It owes nothing new.
    template <class Tell>
    void settle(Tell&& tell) {
        const auto visit = [&](Purse& p, u32 id, i64 most) {
            Debt& d = debts_[id];
            const i64 spent = std::max(tell(d, most), kVisit);
            p.left -= spent, owed_ -= spent;
            if (d.done) forgive(id);
            return spent;
        };
        // What is big first: it fits into a tick that has told nothing yet of what is owed, whatever it costs - or, if it is not
        // that big, into what is left. (It is told to four at a time: hand_out.) Whose purse is empty keeps its place.
        std::vector<u32>& big = waiting_[1];
        for (usize i = 0; big_ > 0 && i < big.size();) {
            Purse& p = filled(big[i]);
            const u32 id = p.first[1], bytes = debts_[id].bytes;
            if (p.left <= 0 || owed_ < std::min(kOwed, static_cast<i64>(framing(bytes) + copies(bytes, 1)))) {
                ++i;
                continue;
            }
            big_ -= visit(p, id, std::min(kTurn, p.left));
            if (p.first[1] != kNobody) behind(big, i);  // (else it waits no more, and the next has come into its place)
        }
        // Then the rest, a turn each. (One that the tick's end cuts short goes on with the next: else some would always have
        // less.)
        std::vector<u32>& small = waiting_[0];
        for (usize i = 0; owed_ > 0 && i < small.size();) {
            Purse& p = filled(small[i]);
            if (p.left <= 0) {
                ++i;
                continue;
            }
            while (turn_ > 0 && p.left > 0 && owed_ > 0 && p.first[0] != kNobody)
                turn_ -= visit(p, p.first[0], std::min({turn_, p.left, owed_}));
            if (p.first[0] != kNobody) {
                if (turn_ > 0 && p.left > 0) break;
                behind(small, i);
            }
            turn_ = kTurn;
        }
    }
    // `packets`, the debt's, to those of `rows` - players who see the thing and are owed it - whom `most` lasts for: four at the
    // least, which cost what one does. What that came to. (`seat_of`: the seat of a row.)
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
        u32 first[2] = {kNobody, kNobody}, last[2] = {kNobody, kNobody};  // what it has to pay for: [1] what is big
    };
    Purse& filled(u32 purse) {
        Purse& p = purse_[purse];
        p.left = std::min(kMost, p.left + static_cast<i64>(tick_ - p.tick) * kPerTick);
        p.tick = tick_;
        return p;
    }
    void link(u32 id, u32 purse);
    void unlink(u32 id);
    // Who has had its turn goes behind all the others.
    static void behind(std::vector<u32>& waiting, usize i) {
        const auto at = waiting.begin() + static_cast<std::ptrdiff_t>(i);
        std::rotate(at, at + 1, waiting.end());
    }

    u32 seats_;
    u64 tick_ = 0;
    i64 at_once_ = kAtOnce, owed_ = kOwed, big_ = kBig;  // what this tick has room for
    i64 turn_ = kTurn;                                   // what is left of the turn of whose turn it is
    std::vector<Purse> purse_;                           // the seats', then the grounds', then those for what is heavy there
    std::vector<u32> waiting_[2];                        // the purses that owe something, the next to have its turn first
    std::vector<Debt> debts_;
    std::vector<u32> free_;
};

}  // namespace entity
