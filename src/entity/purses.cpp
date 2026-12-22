// SPDX-License-Identifier: GPL-3.0-or-later
#include "entity/purses.hpp"

namespace entity {

void Purses::link(u32 id, u32 purse) {
    Debt& d = debts_[id];
    Purse& p = purse_[purse];
    d.purse = purse;
    d.prev = p.last;
    d.next = kNobody;
    if (p.last == kNobody) {
        p.first = id;
        waiting_.push_back(purse);
    } else {
        debts_[p.last].next = id;
    }
    p.last = id;
}

void Purses::unlink(u32 id) {
    const Debt& d = debts_[id];
    Purse& p = purse_[d.purse];
    (d.prev == kNobody ? p.first : debts_[d.prev].next) = d.next;
    (d.next == kNobody ? p.last : debts_[d.next].prev) = d.prev;
    if (p.first == kNobody) waiting_.erase(std::find(waiting_.begin(), waiting_.end(), d.purse));
}

void Purses::forgive(u32 id) {
    unlink(id);
    Debt& d = debts_[id];
    d.part = 0;
    d.to.clear();
    std::vector<u8>().swap(d.framed);  // (a megabyte, perhaps)
    free_.push_back(id);
}

void Purses::open(u32 seat) {
    Purse& p = purse_[seat];
    p.left = kMost;
    p.tick = tick_;
}

void Purses::close(u32 seat) {
    for (u32 id; (id = purse_[seat].first) != kNobody;) {
        unlink(id);
        link(id, debts_[id].ground);
    }
}

u32 Purses::owe(u32 known, const Owed& owed, u32 seat) {
    const bool is = find(known, owed.what, owed.part) != nullptr;
    u32 id = known;
    if (!is) {
        if (free_.empty()) {
            id = static_cast<u32>(debts_.size());
            debts_.emplace_back();
        } else {
            id = free_.back();
            free_.pop_back();
        }
        debts_[id].what = owed.what;
        debts_[id].part = owed.part;
        debts_[id].all = debts_[id].done = false;
    }
    Debt& d = debts_[id];
    if (seat == kNobody) d.framed.clear();  // (it is another now)
    d.bytes = owed.bytes;
    d.ground = owed.ground;
    if (seat == kNobody) {
        d.all = true;
    } else if (!d.all) {
        if (d.to.empty()) d.to.assign((seats_ + 63) / 64, 0);
        d.to[seat >> 6] |= 1ull << (seat & 63);
    }
    if (is && d.purse == owed.purse) return id;
    if (is) unlink(id);
    link(id, owed.purse);
    return id;
}

void Purses::becomes(u32 id, u32 part) {
    debts_[id].part = part;
    debts_[id].framed.clear();
}

i64 Purses::hand_out(Debt& d, std::span<const u32> rows, const u32* seat_of, std::span<const u8> packets, i64 most,
                     base::ByteBuf* const* outs) {
    const usize n = rows.size();
    const auto cost = [&](usize players) { return static_cast<i64>(copies(packets.size(), players)); };
    most = std::max(most, cost(1));
    if (d.all && cost(n) > most) {  // not all of them now: those who see it now, one after the other
        d.all = false;
        d.to.assign((seats_ + 63) / 64, 0);
        for (const u32 w : rows) d.to[seat_of[w] >> 6] |= 1ull << (seat_of[w] & 63);
    }
    usize told = 0;
    d.done = true;
    // (Another of them is the first with every tick: of a thing that changes all the time, everyone is told now and then.)
    for (usize k = 0, at = n ? tick_ % n : 0; k < n; ++k, at = at + 1 < n ? at + 1 : 0) {
        const u32 w = rows[at];
        if (!d.all) {
            if (!d.owes(seat_of[w])) continue;
            if (cost(told + 1) > most) {
                d.done = false;
                break;
            }
            d.to[seat_of[w] >> 6] &= ~(1ull << (seat_of[w] & 63));
        }
        outs[w]->append(packets.data(), packets.size());
        ++told;
    }
    // (Who is left in `to` when it is done does not see the thing any more.)
    if (!d.done && d.framed.empty()) d.framed.assign(packets.begin(), packets.end());
    return cost(told);
}

}  // namespace entity
