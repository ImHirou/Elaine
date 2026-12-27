// SPDX-License-Identifier: GPL-3.0-or-later
// The floor: how one game has the others stand still for what it does - docs/conventions/command-execution.md, "The floor".
//
// Every dimension ticks on a thread of its own, and a command reaches into all of them. Vanilla has one thread: when a command is
// done, all of it is done, in every level. So a game whose command needs another dimension *takes the floor* - one game at a time
// has it -, asks the games it needs to listen, and each does so at its next safe place: there it stands, and does on its own
// thread what it is told, until it is let go. Nobody reads another game's memory. What is asked is a function and what it is
// about, a thing of the asker's that lies still while it stands and waits; both go through the ring between the two
// (server/mail.hpp: kCall), and come back when it is done (kAnswered).
//
// Floor is what the threads share: a word of who has the floor, and two of each game - whether it waits for the floor, and where
// it is:
//
//   kBusy      in its loop, or asleep between two. It looks at this word at its safe places.
//   kAsked     it is needed, and waited for (by whom stands beside it)
//   kListens   it stands still and does what it is told
//   kGone      it has left its loop for good
//
//   kBusy   -> kAsked     by the game that needs it: the one that has the floor, or one that listens and acts for it
//   kAsked  -> kListens   by itself, at a safe place
//   kAsked  -> kBusy      by who asked, which waits no longer
//   kListens -> kBusy     by the one that has the floor, when it is through
//   any     -> kGone      by itself, when it leaves its loop and before anything else
//
// ---- All of them at once. What every game reads and nobody locks - the data packs, and the program's tables that these change -
// is changed while every game stands in the middle of nothing: no line is under way in any dimension, not even one that waits for
// the floor. For that a game has all others *stand by* (have_all_stand_by): one word says who it is and how many-th time this is,
// and nought when it is over. A game that reads it ends its line, if one is under way, and does what its loop still has to do; at
// its next safe place that is no line's it stands, writes that word into one of its own, and stays for as long as the first says
// the same. It answers whoever asks for it there: the line of one that has not come yet.
//
// Whoever has all stand by has not the floor meanwhile, and answers like the others: so every line there is comes to its end, and
// with it whoever began it to such a place. That it is one word that lets all go is what keeps them apart from those who stand
// still: who has read that it is over, and asks another by a new line, is answered by one that reads it as well then, and does
// what it is to do first. One game has all stand by at a time, and one alone ever does (server/packs/standstill.hpp).
//
// Where two threads may want to change one word at once - a game that comes to listen as it is given up, one that leaves as it is
// asked - it is a compare-and-swap: one of them is first, and the other reads what that one made of it.
//
// ---- No wake-up is lost. Whoever waits reads the count of its bell, looks at what it waits for, and sleeps on that count;
// whoever changes what is looked at changes it first and rings then (base/bell.hpp). What is looked at is a word of these or a
// record in a ring, and every change of either has its ring: ask, answer, release, leave, pass_on; have_all, stand_by, all_go_on;
// call and its answer. (pass_on: a game says that it waits, then looks who has the floor; the one that gives it up says so, then
// looks who waits. All four are sequentially consistent, so at least one of the two sees the other.)
//
// ---- Nobody waits for ever.
//   1. At any moment one thread at most acts under the floor: the game that has it, or the one that was called last. A call is a
//      call: the caller stands until the answer is there, and carries out what is called of it meanwhile. So calls lie on one
//      another as those of one thread do, and each ends as they would.
//   2. The one that acts waits for one thing beside an answer: that a game it asks comes to a safe place. Every game does. A loop
//      of a game waits for nothing of another game's but the floor, and while it waits for that it listens; for its workers, the
//      reactors and the hub it waits as ever, and none of those waits for a game - but a worker, which stands where a game has
//      not taken what is finished: so a game takes that wherever it stands (`meanwhile`). And nobody asks for the floor or for
//      another game with a mutex held that a tick may want (server/shared.hpp, records/scoreboard.hpp).
//   3. One that has left its loop has said so in the word it would have listened with; one that was never made has that word from
//      the start. One that hangs is given up after a while (kPatienceNs), and until it loops again nobody waits for it a second
//      time.
//   4. Who waits for the floor gets it: a run ends (its two limits), and the floor goes round (pass_on).
//   5. One that stands by waits for one thing: that it is let go. Who has it stand by names a moment, and lets all go then,
//      whoever has not come (have_all_stand_by).
//
// What a run costs that needs nobody is nothing: no word of these is written, and a safe place is two loads: of a line that this
// thread alone reads as a rule, and of one that nobody writes.
#pragma once

#include <atomic>
#include <memory>
#include <utility>
#include <vector>

#include "base/bell.hpp"
#include "base/types.hpp"

namespace server {

class Mail;

class Floor {
  public:
    enum State : u8 { kBusy, kAsked, kListens, kGone };

    // `bells`: by owner, as in the mail (0 is the hub, which has no part in this). `there`: which of the owners there are, a bit
    // each - one that is not is as one that has left before it began.
    Floor(u32 owners, base::Bell* bells, u32 there = ~0u);

    u32 owners() const { return owners_; }
    bool has(u32 game) const { return game != 0 && game < owners_ && (there_ >> game & 1) != 0; }
    State state(u32 game) const { return static_cast<State>(words_[game].is.load(std::memory_order_seq_cst) & 0xFF); }

    // ---- who has it
    u32 holder() const { return holder_.load(std::memory_order_seq_cst); }  // 0: nobody
    // `game` waits for the floor from here on, until is_mine() says that it has it.
    void want(u32 game) { words_[game].wants.store(1, std::memory_order_seq_cst); }
    bool is_mine(u32 game);
    // `game` has it no more: the next in turn that waits does.
    void pass_on(u32 game);

    // ---- who stands still for it
    bool ask(u32 asker, u32 game);        // false: it is gone
    bool answer(u32 game);                // `game` is at a safe place. False: nobody asks it (any more)
    bool take_back(u32 asker, u32 game);  // false: it has answered or left meanwhile
    void release(u32 game);
    void leave(u32 game);

    // ---- all of them at once
    u32 all() const { return all_.load(std::memory_order_seq_cst); }  // who has all others stand by, and which time; 0: nobody
    void have_all(u32 asker);
    void all_go_on();
    void stand_by(u32 game, u32 all);  // `game`'s own: it stands for that one
    bool stands_by(u32 game) const { return all() != 0 && words_[game].by.load(std::memory_order_seq_cst) == all(); }

    // Is there a processor for whoever waits a moment without sleeping?
    bool spins() const { return spins_; }

  private:
    struct CACHE_ALIGNED Word {
        std::atomic<u32> is{kBusy};  // the State, and above it who asked
        std::atomic<u32> wants{0};
        std::atomic<u32> by{0};  // all(), of the last time that it stood by
    };
    void ring(u32 game) { bells_[game].ring(); }

    const u32 owners_, there_;
    base::Bell* const bells_;
    const bool spins_;
    std::unique_ptr<Word[]> words_;
    CACHE_ALIGNED std::atomic<u32> holder_{0};
    CACHE_ALIGNED std::atomic<u32> all_{0};
    u32 times_ = 0;  // have_all's
};

// One game's end of it, its thread's alone.
class FloorEnd {
  public:
    // What is called in another game: `there` is what that one's end was made with (the Game), `what` the caller's - bytes, a
    // struct of plain things. Nothing in it is a row, a handle to be looked up over there, an item::PatchId or a buffer of a
    // pool: what is a thread's own stays there. It lies still for as long as the call takes, and is the callee's meanwhile.
    using Work = void (*)(void* there, void* what);
    // What there is to do wherever this thread stands: it takes what its workers have finished, for as long as `until_ns`
    // (0: all of it). False: there was nothing.
    using Meanwhile = bool (*)(void* here, u64 until_ns);

    // One that has not come to a safe place for so long is not waited for: the log says that a game stands after as long
    // (Hub::kStandsNs).
    static constexpr u64 kPatienceNs = 10'000'000'000ull;

    // What it does first when it goes on, having stood by: before it ticks, sleeps on or answers anybody.
    using Behind = void (*)(void* here);

    FloorEnd(Mail& mail, u32 owner, void* here, Meanwhile meanwhile, Behind behind = nullptr);
    FloorEnd(const FloorEnd&) = delete;
    FloorEnd& operator=(const FloorEnd&) = delete;

    // ---- a safe place: is this game asked to listen, or to stand by? Then listen() - until it is let go.
    bool asked() const { return UNLIKELY(floor_.state(owner_) == Floor::kAsked) || UNLIKELY(is_to_stand_by()); }
    void listen();
    // Once, of a loop that waits for something else: `seen` was read of this game's bell, and what is waited for looked at behind
    // that. Listens if it is asked, takes what the workers have finished (`meanwhile`: if it is to), or sleeps until the bell is
    // rung or `until_ns` has come.
    void wait(u32 seen, u64 until_ns, bool meanwhile);

    // ---- a run that needs another game
    // That game stands and does what it is told, now and until the run is over. False: it has left, or hangs, and nothing is done
    // there. May take the floor first, and while another game has it this one listens: whatever its caller has found out about
    // its own world may be otherwise behind it. (Nor is anybody reached out of `meanwhile`: this thread may stand for another
    // game then, which waits for it.)
    bool reach(u32 game, u64 patience_ns = kPatienceNs);
    // ...each of these, a bit each: all of them are asked, and then waited for - as long as the slowest takes, and none of them
    // stands while another is not asked yet. Which of them do stand. `hangs`: those that are known not to tick, which are asked
    // for a moment alone (one may be asleep, and answers at once).
    static constexpr u64 kMomentNs = 250'000'000ull;
    u32 reach_all(u32 games, u32 hangs = 0);
    // It has not left, nor been given up and stood still since.
    bool is_there(u32 game) const;
    bool has_left(u32 game) const { return floor_.state(game) == Floor::kGone; }  // its loop, for good
    // `work`, there, on what was reached: it is done when this returns.
    void call(u32 game, Work work, void* what);
    // The run is over: every game that stood for it goes on, and the floor is the next one's.
    void let_go();

    // ---- all of them, in the middle of nothing
    // Every other game stands by until let_all_go_on(). Asked where this one is in the middle of nothing itself, and has not the
    // floor; it answers whose line still wants it meanwhile. Who of `games` (a bit each: all there are) has not come at
    // `until_ns`, or has left its loop: then all have been let go again. 0: they stand, and no line is under way anywhere.
    u32 have_all_stand_by(u32 games, u64 until_ns);
    void let_all_go_on();

    // Once a loop of this game's: whether a run of it had the floor since it was last asked. Others did something for it then,
    // and what comes of that - mail, chunks that are asked for, somebody who is to be told - is theirs to see to in a loop of
    // theirs, which a server that nobody is on does not begin by itself.
    bool had() { return std::exchange(had_, false); }
    // ...and how long this game has stood still since then, for another one's run or its own: nobody it could have seen loop did.
    u64 stood() { return std::exchange(stood_ns_, 0); }

    bool has() const { return has_; }              // this game's run has the floor
    bool listens() const { return listens_ > 0; }  // it does what another one tells it
    // This game has left its loop: nobody waits for it from here on.
    void leave() { floor_.leave(owner_); }

  private:
    static constexpr u32 bit(u32 game) { return 1u << game; }
    u32 gather(u32 games, u32 hangs, u64 patience_ns);
    void take();
    // (A line of its own that waits here comes first.)
    bool is_to_stand_by() const {
        const u32 all = floor_.all();
        return UNLIKELY(all != 0) && since_ns_ == 0 && (all & 0xFF) != owner_;
    }
    void answer();
    void stand_by();
    void doze(u32 seen);
    bool finish(u64 until_ns);
    bool carry_out(u32 answers_from, bool* answered);

    Mail& mail_;
    Floor& floor_;
    const u32 owner_;
    void* const here_;
    const Meanwhile meanwhile_;
    const Behind behind_;
    bool has_ = false, had_ = false;
    u32 listens_ = 0;
    bool aside_ = false;        // it takes what its workers have finished
    u64 since_ns_ = 0;          // when it began to want the floor that it has, or waits for; 0: neither
    u64 all_since_ns_ = 0;      // since when all others stand by for it, or are to; 0: they do not
    u64 stood_ns_ = 0;          // stood()
    std::vector<u64> gave_up_;  // by owner: its count of loops when it was given up, and one; 0: it was not
};

}  // namespace server
