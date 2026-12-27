// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/floor.hpp"

#include <algorithm>
#include <bit>
#include <utility>

#include "base/clock.hpp"
#include "base/platform.hpp"
#include "server/mail.hpp"

namespace server {

namespace {

// How long whoever waits for the next word of a run looks for it before it sleeps. An answer comes in a microsecond or two, as a
// rule, and the system takes several to put a thread to sleep and wake it - of a function that does a hundred things in another
// dimension that would be most of it.
constexpr u64 kSpinNs = 20'000;
// ...and how long it sleeps at the most before it looks again. (Nothing depends on it: every change is rung for.)
constexpr u64 kLookNs = 250 * base::kNsPerMs;

// MailKind::kCall. (kAnswered is empty: calls lie on one another, so the answer is to the last that is out.)
struct Call {
    FloorEnd::Work work = nullptr;
    void* what = nullptr;
};

constexpr u32 word_of(Floor::State state, u32 asker) { return static_cast<u32>(state) | asker << 8; }
constexpr u32 asker_of(u32 word) { return word >> 8; }

}  // namespace

// ---------------------------------------------------------------------------- what the threads share

Floor::Floor(u32 owners, base::Bell* bells, u32 there)
    : owners_(owners), there_(there), bells_(bells), spins_(base::usable_processors() > 3), words_(new Word[owners]) {
    DCHECK(owners <= 32);
    for (u32 game = 1; game < owners; ++game)
        if (!has(game)) words_[game].is.store(word_of(kGone, 0), std::memory_order_relaxed);
}

bool Floor::is_mine(u32 game) {
    u32 has = holder();
    if (has == 0 && holder_.compare_exchange_strong(has, game, std::memory_order_seq_cst)) has = game;
    if (has != game) return false;
    words_[game].wants.store(0, std::memory_order_seq_cst);
    return true;
}

void Floor::pass_on(u32 game) {
    DCHECK(holder() == game);
    // In turn, from the one behind this: of two that always want it each has it every other time.
    for (u32 i = 1; i < owners_; ++i) {
        const u32 next = (game + i) % owners_;
        if (next == 0 || next == game || words_[next].wants.load(std::memory_order_seq_cst) == 0) continue;
        holder_.store(next, std::memory_order_seq_cst);
        return ring(next);
    }
    holder_.store(0, std::memory_order_seq_cst);
    // (One that said that it waits behind that look, and found the floor taken still, is seen here.)
    for (u32 next = 1; next < owners_; ++next)
        if (next != game && words_[next].wants.load(std::memory_order_seq_cst) != 0) ring(next);
}

bool Floor::ask(u32 asker, u32 game) {
    u32 busy = word_of(kBusy, 0);
    if (!words_[game].is.compare_exchange_strong(busy, word_of(kAsked, asker), std::memory_order_seq_cst)) {
        DCHECK((busy & 0xFF) == kGone);  // (one thread at a time acts under the floor, and it does not ask twice)
        return false;
    }
    ring(game);
    return true;
}

bool Floor::answer(u32 game) {
    u32 word = words_[game].is.load(std::memory_order_seq_cst);
    if ((word & 0xFF) != kAsked) return false;
    const u32 asker = asker_of(word);
    if (!words_[game].is.compare_exchange_strong(word, word_of(kListens, 0), std::memory_order_seq_cst)) return false;
    ring(asker);
    return true;
}

bool Floor::take_back(u32 asker, u32 game) {
    u32 asked = word_of(kAsked, asker);
    return words_[game].is.compare_exchange_strong(asked, word_of(kBusy, 0), std::memory_order_seq_cst);
}

void Floor::release(u32 game) {
    words_[game].is.store(word_of(kBusy, 0), std::memory_order_seq_cst);
    ring(game);
}

void Floor::leave(u32 game) {
    const u32 word = words_[game].is.exchange(word_of(kGone, 0), std::memory_order_seq_cst);
    if ((word & 0xFF) == kAsked) ring(asker_of(word));
    if (const u32 who = all(); who != 0) ring(who & 0xFF);
}

void Floor::have_all(u32 asker) {
    all_.store(asker | ++times_ << 8, std::memory_order_seq_cst);
    for (u32 game = 1; game < owners_; ++game)
        if (game != asker && has(game)) ring(game);
}

void Floor::all_go_on() {
    all_.store(0, std::memory_order_seq_cst);
    for (u32 game = 1; game < owners_; ++game)
        if (has(game)) ring(game);
}

void Floor::stand_by(u32 game, u32 all) {
    words_[game].by.store(all, std::memory_order_seq_cst);
    ring(all & 0xFF);
}

// ---------------------------------------------------------------------------- one game's end

FloorEnd::FloorEnd(Mail& mail, u32 owner, void* here, Meanwhile meanwhile, Behind behind)
    : mail_(mail),
      floor_(mail.floor()),
      owner_(owner),
      here_(here),
      meanwhile_(meanwhile),
      behind_(behind),
      gave_up_(mail.owners(), 0) {
    DCHECK(owner != 0 && owner < mail.owners());
}

// What the other games have sent since: calls are carried out and answered, and the answer to this game's own is `answered`.
// True: there was something.
bool FloorEnd::carry_out(u32 answers_from, bool* answered) {
    Mail::Box& box = mail_.box(owner_);
    bool any = false;
    for (u32 from = 1; from < mail_.owners(); ++from) {
        if (from == owner_) continue;  // (one that is not there, or has never called this one, has no ring to it)
        // (Taken out of the ring before it is done: what is called may call back, and that is read from the same ring. There is
        // never more than one in it.)
        Call call;
        bool said = false;
        box.read(from, Mail::kEverything, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>&) {
            if (kind == MailKind::kAnswered) {
                said = true;
            } else if (kind == MailKind::kCall && bytes.size() == sizeof call) {
                DCHECK(!call.work);
                std::memcpy(&call, bytes.data(), sizeof call);
            }
        });
        if (said) {
            DCHECK(answered && from == answers_from && !call.work);
            if (answered) *answered = true;
            return true;
        }
        if (!call.work) continue;
        any = true;
        ++listens_;
        call.work(here_, call.what);
        --listens_;
        box.send(from, MailKind::kAnswered);
        box.flush(from);
    }
    return any;
}

bool FloorEnd::finish(u64 until_ns) {
    if (!meanwhile_ || aside_) return false;
    aside_ = true;
    const bool any = meanwhile_(here_, until_ns);
    aside_ = false;
    return any;
}

void FloorEnd::doze(u32 seen) {
    base::Bell& bell = mail_.bell(owner_);
    if (floor_.spins()) {
        const u64 until = base::now_ns() + kSpinNs;
        do {
            for (u32 i = 0; i < 64; ++i) {
                if (bell.seen() != seen) return;
                __builtin_ia32_pause();
            }
        } while (base::now_ns() < until);
    }
    bell.sleep(seen, kLookNs);
}

void FloorEnd::listen() {
    DCHECK(!has_ && listens_ == 0);
    if (since_ns_ != 0) return answer();  // (what it stands is counted from where it began to wait: let_go)
    const bool by = is_to_stand_by();
    const u64 began = base::now_ns();
    if (by)
        stand_by();
    else
        answer();
    stood_ns_ += base::now_ns() - began;
    if (by && behind_) behind_(here_);
}

// For whoever has the floor: until that lets this one go.
void FloorEnd::answer() {
    if (!floor_.answer(owner_)) return;
    base::Bell& bell = mail_.bell(owner_);
    for (;;) {
        const u32 seen = bell.seen();
        // (The word before the rings: whatever was called of this game was called before it was let go.)
        const bool stays = floor_.state(owner_) == Floor::kListens;
        if (carry_out(0, nullptr)) continue;
        if (!stays) break;
        if (finish(0)) continue;
        doze(seen);
    }
}

void FloorEnd::stand_by() {
    const u32 all = floor_.all();
    if (all == 0) return;  // (it is over by now)
    floor_.stand_by(owner_, all);
    base::Bell& bell = mail_.bell(owner_);
    for (;;) {
        const u32 seen = bell.seen();
        if (floor_.all() != all) break;
        if (floor_.state(owner_) == Floor::kAsked) {
            // (By whose line is under way still - or by one that has read that it is over, and has begun another: then this one
            // reads it as well now, and answers when it has done what it is to do first.)
            if (floor_.all() != all) break;
            answer();
            continue;
        }
        if (finish(0)) continue;
        doze(seen);
    }
}

void FloorEnd::wait(u32 seen, u64 until_ns, bool meanwhile) {
    if (asked()) return listen();
    if (meanwhile && finish(until_ns)) return;
    mail_.bell(owner_).sleep_until(seen, until_ns);
}

void FloorEnd::take() {
    base::Bell& bell = mail_.bell(owner_);
    since_ns_ = base::now_ns();
    floor_.want(owner_);
    for (;;) {
        const u32 seen = bell.seen();
        if (floor_.is_mine(owner_)) break;
        wait(seen, base::now_ns() + kLookNs, true);
    }
    has_ = had_ = true;
}

bool FloorEnd::is_there(u32 game) const {
    if (floor_.state(game) == Floor::kGone) return false;
    return LIKELY(gave_up_[game] == 0) || gave_up_[game] != u64{mail_.box(owner_).loops_of(game)} + 1 ||  // (it has moved since)
           floor_.stands_by(game);
}

bool FloorEnd::reach(u32 game, u64 patience_ns) {
    if (game == owner_) return true;
    return floor_.has(game) && gather(bit(game), 0, patience_ns) != 0;
}
u32 FloorEnd::reach_all(u32 games, u32 hangs) { return gather(games, hangs, kPatienceNs); }

u32 FloorEnd::gather(u32 games, u32 hangs, u64 patience_ns) {
    const auto each = [&](u32 of, auto&& fn) {
        for (; of != 0; of &= of - 1) fn(static_cast<u32>(std::countr_zero(of)));
    };
    u32 stand = 0, wanted = 0;
    each(games, [&](u32 game) {
        if (game == owner_)
            stand |= bit(game);
        else if (floor_.has(game) && !aside_ && is_there(game))
            wanted |= bit(game);
    });
    if (wanted == 0) return stand;
    if (!has_ && listens_ == 0) take();
    // (Of one that listens: the game whose run this is waits for its answer, and carries out what it is asked.)
    u32 asked = 0;
    each(wanted, [&](u32 game) {
        if (floor_.holder() == game || floor_.state(game) == Floor::kListens)
            stand |= bit(game);
        else if (floor_.ask(owner_, game))
            asked |= bit(game);
    });
    base::Bell& bell = mail_.bell(owner_);
    const u64 began = base::now_ns();
    while (asked != 0) {
        const u32 seen = bell.seen();
        each(asked, [&](u32 game) {
            const Floor::State state = floor_.state(game);
            if (state == Floor::kAsked) return;
            asked &= ~bit(game);
            if (state != Floor::kListens) return;  // (it has left)
            stand |= bit(game);
            gave_up_[game] = 0;
        });
        if (asked == 0) break;
        if (finish(0)) continue;
        const u64 waited = base::now_ns() - began;
        u64 most = kLookNs;
        each(asked, [&](u32 game) {
            const u64 patience = hangs & bit(game) ? std::min(kMomentNs, patience_ns) : patience_ns;
            if (waited < patience) {
                most = std::min(most, patience - waited);
            } else if (floor_.take_back(owner_, game)) {
                gave_up_[game] = u64{mail_.box(owner_).loops_of(game)} + 1;
                asked &= ~bit(game);
            } else {
                most = 0;  // (it has come just now)
            }
        });
        if (asked != 0 && most != 0) bell.sleep(seen, most);
    }
    return stand;
}

void FloorEnd::call(u32 game, Work work, void* what) {
    if (game == owner_) return work(here_, what);
    DCHECK(floor_.holder() == game || floor_.state(game) == Floor::kListens);
    Mail::Box& box = mail_.box(owner_);
    base::Bell& bell = mail_.bell(owner_);
    box.send_as(game, MailKind::kCall, Call{work, what});
    box.flush(game);
    for (bool answered = false;;) {
        const u32 seen = bell.seen();
        const bool any = carry_out(game, &answered);
        if (answered) return;
        if (any || finish(0)) continue;
        doze(seen);
    }
}

u32 FloorEnd::have_all_stand_by(u32 games, u64 until_ns) {
    DCHECK(!has_ && listens_ == 0 && since_ns_ == 0 && all_since_ns_ == 0);
    all_since_ns_ = base::now_ns();
    floor_.have_all(owner_);
    base::Bell& bell = mail_.bell(owner_);
    for (;;) {
        const u32 seen = bell.seen();
        u32 missing = 0;
        bool left = false;
        for (u32 of = games; of != 0; of &= of - 1) {
            const u32 game = static_cast<u32>(std::countr_zero(of));
            left |= has_left(game);
            if (has_left(game) || !floor_.stands_by(game)) missing |= bit(game);
        }
        if (missing == 0) return 0;
        if (!left && floor_.state(owner_) == Floor::kAsked) {
            answer();
            continue;
        }
        if (!left && finish(0)) continue;
        const u64 now = base::now_ns();
        if (left || now >= until_ns) {
            let_all_go_on();
            return missing;
        }
        bell.sleep(seen, std::min(kLookNs, until_ns - now));
    }
}

void FloorEnd::let_all_go_on() {
    floor_.all_go_on();
    stood_ns_ += base::now_ns() - std::exchange(all_since_ns_, 0);
}

void FloorEnd::let_go() {
    if (!has_) return;
    for (u32 game = 1; game < floor_.owners(); ++game)
        if (game != owner_ && floor_.state(game) == Floor::kListens) floor_.release(game);
    has_ = false;
    const u64 since = std::exchange(since_ns_, 0);
    if (all_since_ns_ == 0) stood_ns_ += base::now_ns() - since;  // (else it is counted from longer ago: let_all_go_on)
    floor_.pass_on(owner_);
}

}  // namespace server
