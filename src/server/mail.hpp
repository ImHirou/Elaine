// SPDX-License-Identifier: GPL-3.0-or-later
// Mail: how the hub and the games talk - docs/conventions/dimensions.md, "Rings". A ring of bytes
// each way between any two of them (base/spsc.hpp), a bell for each to sleep on (base/bell.hpp),
// and a count for each game of the loops it was told to begin.
//
// An owner is the hub (0) or a game (its dimension's index + 1). It has a Box: what it sends with
// and what it reads with, on its own thread and no other.
//
//   * A record is a kind, the loop it was sent in, and bytes - or those and one Parcel: a thing on
//     the heap that nobody else holds, whose owner changes with the push. What is mailed is a whole
//     thing, as a worker is handed one. Never a pointer into a world, a buffer of a pool, a stack
//     (item::Patches is a thread's), or anything the sender goes on using.
//   * A sender never waits for a reader. A record that does not fit its ring is kept on a list of
//     the sender's and goes out with a later flush(), in its place: the order of one owner's
//     records to another is the order they were sent in, always.
//   * Whatever is sent is taken, however large it is: of more bytes than a record may have (kMaxBytes)
//     the ring carries the address, and neither end knows of it. A record the ring could never hold
//     would be waited for by everything behind it, for ever; and so, longer with every loop, would
//     long ones that are too many together: a game reads its rings once a loop.
//   * Nothing is seen before flush(): what one loop sends becomes visible together, and the readers
//     are rung then.
//   * A game that is conducted - frozen, stepping or sprinting: the hub starts its loops - reads only
//     what was sent in an earlier loop than its own (read()'s `before`). So what one loop sends the
//     next reads, whichever thread was faster: a frozen server is one sequence of loops, on every run.
//     The count of loops is the hub's and is never reset; a game that paces itself keeps the number
//     it was last told and reads everything.
//   * The rings between the hub and a game are there from the start. One from a game to a game is made
//     when it is first sent on: that is a call of the floor or its answer (server/floor.hpp) and nothing
//     else, and of thirty games most never call one another.
//
// Nothing outside this file knows that a ring joins two owners directly: a sender names the owner.
#pragma once

#include <algorithm>
#include <atomic>
#include <list>
#include <memory>
#include <span>
#include <vector>

#include "base/bell.hpp"
#include "base/spsc.hpp"
#include "base/types.hpp"
#include "server/asked_ticks.hpp"
#include "server/floor.hpp"

namespace server {

inline constexpr u32 kHub = 0;  // the hub as an owner; a game is its dimension's index + 1

// What is mailed whole and is no bytes. Whoever reads the record owns it; one that nobody read is
// freed with the rings.
struct Parcel {
    Parcel() = default;
    Parcel(const Parcel&) = delete;
    Parcel& operator=(const Parcel&) = delete;
    virtual ~Parcel() = default;
};
// Bytes that are too many for a ring (a player's file).
struct Bytes final : Parcel {
    std::vector<u8> data;
};

enum class MailKind : u16 {
    // ---- a game to the hub
    kReady,      // this game has opened its world and waits to be told to begin its first loop, with the others
    kLoopEnded,  // LoopEnded: a conducted game has ended a loop and waits to be told to begin the next
    kSet,        // SetHeader + the value: a setting was changed here; from the hub: its word, to every game
    kLeft,       // Left (+ Bytes): a player is gone; what is kept of it, where that is not what its file holds
    kSave,       // Save + Bytes: what is kept of a player that stays (its autosave)
    // Save: this game could read nothing of that player's file; + Bytes, the file's: it could not read all of it. The hub sets it
    // aside before anything is written over it.
    kNotRead,
    kWorld,      // a WorldState (server/save/world_info.hpp): what this game keeps in world.json, as it is now
    kStopAsked,  // `/stop` was typed here: the server is to stop
    // SaveWord: `/save-all` was typed here (server/commands/saving.cpp); from the hub, to every game: all that is its own is to
    // go
    // to the disk. kSavedAll: it has; from the hub, to the game that asked: everybody has, the hub too.
    kSaveAll,
    kSavedAll,
    // This game has left its loop for good: it sends nobody on any more. (What it sent on is in the ring before this.)
    kQuiet,
    kStopped,  // this game has put its players out and saved its world: it mails nothing more
    // Travel + a Traveller (server/travel.hpp): a player of this game is on its way to another - its connection
    // is that game's already (OutKind::Route), and the hub, which writes the roster, hands the rest on
    kTravel,
    // Crossers (server/travel.hpp): entities of this game that go to another. The hub hands them on (kCrossed):
    // nothing is between two games that the hub does not know of when the server stops.
    kCross,
    // ---- a game to the hub, and the hub to every other game in the order it heard them: what
    // everyone hears (server/everyone.hpp)
    kTell,       // Tell, then a framed packet: what this game told its players, for everyone else's
    kChat,       // a player's chat message in its parts (chat::Relay::record): each game counts for its own players
    kRoster,     // RosterWord (+ a name and a profile): a game's report of a player of its; the hub's word of a row
    kBar,        // SetHeader + what follows it, of one of the settings that are a bar's (server/custom_bars.hpp): to every game
    kClockSync,  // ClockSync (server/setting.hpp): a clock as the game that owns it has it
    // ---- the hub to a game
    kArrival,  // a Traveller (server/travel.hpp): somebody who is this game's from here on
    kCrossed,  // Crossers: entities that are this game's from here on
    kConsole,  // a line typed on the console; with a cmd::Listening (commands/listener.hpp): one that came by RCON
    // Kick + the reason: this connection's player is to go. From a game, the same record back: its player is not
    // here - it was sent on - and the hub says it again to the game that has it (the roster's).
    kKick,
    // For + a record of what everyone hears (kTell, kChat, kSet) as that record was: passed on while this player
    // was between two games, and heard in neither - the game that has it says it to it alone. From a game, the
    // same record back, as a kick comes back: its player is not here.
    kFor,
    kNote,  // a Note (server/note.hpp) and what follows it: a word between two games that is no command's
    // A byte: whether nothing ticks from here on. Nobody is on, and has not been for long (Hub::watch_empty): each game saves its
    // world, and is led - which it is where there is something for it to do.
    kPause,
    kStop,  // the server stops: every game leaves its loop, and says when it has (kQuiet)
    kLast,  // ...and when all have, and whoever they had sent on is handed over: the hub mails nothing more
    // ---- a game to a game that stands still for it (server/floor.hpp), and nothing else goes from game to game directly: what
    // it is to do, and that it is done
    kCall,
    kAnswered,
    // The data packs (server/packs/keeper.hpp). A game to the hub: a PackRequest, or a PackTaken; the hub to a game: a PackWord.
    kPacks,
};

class Mail {
    // What is behind a record's header: its bytes; the address of its parcel, then its bytes; or the address of both.
    enum class Form : u16 { kBytes, kParcel, kWhole };
    // A record of more bytes than one in a ring may have, with the parcel it was sent with.
    struct Whole final : Parcel {
        std::vector<u8> bytes;
        std::unique_ptr<Parcel> parcel;
    };

  public:
    static constexpr u32 kEverything = ~0u;  // read(): no loop is too late
    // The bytes of one record in a ring at most: more than these are on the heap (Whole), and cost the ring 24. A ring
    // of a megabyte holds 250 of the longest there are, and forty thousand of any length.
    static constexpr u32 kMaxBytes = 4u << 10;
    // A ring from a game to a game: of calls there is one at a time in it, some forty bytes.
    static constexpr u32 kCallRing = 64u << 10;

    // `there`: which of the owners there are, a bit each (DimensionSet::owners) - the hub always is. One that is not has no
    // rings: nobody may mail it, and it says nothing.
    explicit Mail(u32 owners, u32 ring_bytes = 1u << 20, u32 there = ~0u);
    ~Mail();
    Mail(const Mail&) = delete;
    Mail& operator=(const Mail&) = delete;

    u32 owners() const { return owners_; }
    // Whether there is such an owner: the one question about it, for everybody (Box::has is this), and all there are, a bit each.
    bool has(u32 owner) const { return owner < 32 && (there_ >> owner & 1) != 0; }
    u32 there() const { return there_; }
    // What `owner` sleeps on: rung by whoever mails it, and by whatever else is its (its workers, its
    // reactors' ports).
    base::Bell& bell(u32 owner) { return bells_[owner]; }
    // Which game may have the others stand still (server/floor.hpp).
    Floor& floor() { return floor_; }

    class Box {
      public:
        u32 owner() const { return owner_; }
        u32 owners() const { return mail_->owners_; }
        bool has(u32 owner) const { return mail_->has(owner); }
        u32 there() const { return mail_->there_; }
        base::Bell& bell() { return mail_->bell(owner_); }

        // Never waits: see the top.
        void send(u32 to, MailKind kind, std::span<const u8> bytes = {}, std::unique_ptr<Parcel> parcel = nullptr) {
            send(to, kind, bytes, {}, std::move(parcel));
        }
        // ...a record whose bytes are two runs, one behind the other (a head and what it is about).
        void send(u32 to, MailKind kind, std::span<const u8> bytes, std::span<const u8> more, std::unique_ptr<Parcel> parcel);
        // ...a record that is one plain struct, and some bytes behind it (a name, a reason, a framed packet).
        template <class T>
        void send_as(u32 to, MailKind kind, const T& value, std::span<const u8> tail = {},
                     std::unique_ptr<Parcel> parcel = nullptr) {
            static_assert(std::is_trivially_copyable_v<T>);
            send(to, kind, std::span<const u8>(reinterpret_cast<const u8*>(&value), sizeof value), tail, std::move(parcel));
        }
        // What was sent becomes visible, and who was sent something is rung.
        void flush();
        // ...of what was sent to one of them: a call to a game that waits for it (server/floor.hpp) is no word of this loop's.
        void flush(u32 to);
        // How many records it has sent, ever: another number than a moment ago is something new for somebody.
        u32 sent() const { return sent_; }
        // For an owner that is about to sleep, for `most_ns` at the longest, until it is rung: what still waits for room in a
        // ring is tried again here, for nobody does that while it sleeps - and whom it waits for may be waiting for just that.
        // How long it may sleep, then: as long as it said, or, while anything waits, a moment (a reader that makes room rings
        // nobody).
        u64 before_sleep(u64 most_ns) {
            constexpr u64 kMomentNs = 2'000'000;
            if (LIKELY(settled())) return most_ns;
            flush();
            return settled() ? most_ns : std::min(most_ns, kMomentNs);
        }
        // Nothing waits for room in a ring: everything sent is in one (for a sender that is about to end).
        bool settled() const { return waiting() == 0; }
        // ...and how many records do.
        usize waiting() const {
            usize n = 0;
            for (const Out& out : out_) n += out.kept.size();
            return n;
        }

        // The records `from` sent, in order: fn(MailKind, std::span<const u8> bytes,
        // std::unique_ptr<Parcel>&) - the bytes are the ring's until fn returns; a parcel fn leaves
        // in place is freed. `before`: only records of an earlier loop than this (kEverything: all). One that is not there has
        // sent nothing.
        template <class F>
        u32 read(u32 from, u32 before, F&& fn) {
            base::SpscBytes* const its = mail_->ring(from, owner_);
            if (UNLIKELY(!its)) return 0;
            base::SpscBytes& ring = *its;
            const u8* rec;
            u32 n, count = 0;
            while (ring.front(rec, n)) {
                Header h;
                std::memcpy(&h, rec, sizeof h);
                if (h.loop >= before) break;
                const u8* p = rec + sizeof h;
                std::unique_ptr<Parcel> parcel;
                if (h.form != Form::kBytes) {
                    Parcel* raw;
                    std::memcpy(&raw, p, sizeof raw);
                    parcel.reset(raw);
                    p += sizeof raw;
                }
                if (UNLIKELY(h.form == Form::kWhole)) {
                    Whole& whole = static_cast<Whole&>(*parcel);
                    fn(static_cast<MailKind>(h.kind), std::span<const u8>(whole.bytes), whole.parcel);
                } else {
                    fn(static_cast<MailKind>(h.kind), std::span<const u8>(p, static_cast<usize>(rec + n - p)), parcel);
                }
                ring.pop(n);
                ++count;
            }
            if (count) ring.release();
            return count;
        }

        // The loop this owner's records are stamped with. The hub: its count of the loops it has
        // begun. A game: the loop it was last told to begin (begun()).
        u32 loop() const { return loop_; }
        void set_loop(u32 loop) { loop_ = loop; }

        // ---- conducting: a count for each game, written by the hub and read by that game - as
        // Reactor::sockets() is read by whoever asks.
        // The hub: `game` begins the loop `loop`. What was mailed to it is flushed first, so that
        // everything stamped with an earlier loop is in its ring when it looks.
        void begin(u32 game, u32 loop);
        // A game: the last loop it was told to begin.
        u32 begun() const { return mail_->begun_[owner_].value.load(std::memory_order_acquire); }

        // ---- a count for each owner of the loops it has made, which anybody may read: a game that
        // stands does not count on (docs/conventions/dimensions.md, "Stopping, and a game that stands").
        void looped() { mail_->looped_[owner_].value.fetch_add(1, std::memory_order_relaxed); }
        u32 loops_of(u32 owner) const { return mail_->looped_[owner].value.load(std::memory_order_relaxed); }
        bool stands_for_another(u32 owner) const {
            return mail_->floor_.state(owner) == Floor::kListens || mail_->floor_.stands_by(owner);
        }
        // ...and how many entities it has, its players among them, said once a loop: a command whose selector
        // could name something of another game asks that game only if it has anything (server/commands/errands.cpp).
        void holds(u32 entities) { mail_->held_[owner_].value.store(entities, std::memory_order_relaxed); }
        u32 held_by(u32 owner) const { return mail_->held_[owner].value.load(std::memory_order_relaxed); }

        // For the tests (Settings::tick_on_ping).
        AskedTicks& asked_ticks() { return mail_->asked_ticks_; }
        void ring_hub() { mail_->bell(kHub).ring(); }

      private:
        friend class Mail;
        struct Kept {  // a record that waits for room in its ring
            MailKind kind;
            Form form;
            u32 loop;
            std::vector<u8> bytes;
            std::unique_ptr<Parcel> parcel;
        };
        struct Out {
            std::list<Kept> kept;  // (each is let go of as it goes out, however many stand behind it)
            bool unseen = false;   // committed to the ring since the last publish
        };
        bool push(u32 to, MailKind kind, Form form, u32 loop, std::span<const u8> bytes, std::span<const u8> more,
                  std::unique_ptr<Parcel>& parcel);

        Mail* mail_ = nullptr;
        u32 owner_ = 0;
        u32 loop_ = 0;
        u32 sent_ = 0;
        std::vector<Out> out_;  // by whom it is to
    };
    Box& box(u32 owner) { return boxes_[owner]; }

    // For the tests (Settings::tick_on_ping), a net thread: a client asks for a tick, which the hub begins (Hub::when_asked).
    void ask_tick(u32 number) {
        asked_ticks_.say(number);
        bells_[kHub].ring();
    }

  private:
    struct Header {
        u16 kind;
        Form form;
        u32 loop;
    };
    struct Count {
        CACHE_ALIGNED std::atomic<u32> value{0};
    };
    // Null: one of the two is not there, or - of two games - nothing has been sent on it yet. (Acquire, against make_ring: who
    // sees it sees it whole.)
    base::SpscBytes* ring(u32 from, u32 to) const { return rings_[from * owners_ + to].load(std::memory_order_acquire); }
    // By the thread that sends as `from`, and no other: so nobody makes one twice. (What is written into it is seen by its reader
    // as ever: it is published, and the bell is rung behind that - and who has read the count of the bell before does not sleep
    // on it.)
    base::SpscBytes& make_ring(u32 from, u32 to, u32 bytes);

    u32 owners_, there_;
    std::unique_ptr<base::Bell[]> bells_;
    Floor floor_;
    std::unique_ptr<Count[]> begun_;
    std::unique_ptr<Count[]> looped_;
    std::unique_ptr<Count[]> held_;
    std::unique_ptr<std::atomic<base::SpscBytes*>[]>
        rings_;  // [from * owners + to]; none to itself, nor of one that is not there
    std::vector<Box> boxes_;
    AskedTicks asked_ticks_;
};

// ---- what the records hold (plain data, read with memcpy)

// MailKind::kLoopEnded.
struct LoopEnded {
    u64 due_ns;    // when this game's next loop is due by its own pace; 0: at once (a tick of a sprint)
    u64 busy = 0;  // 1: something here goes on that needs a loop, whether anybody asks for one or not (Game::unsettled)
};

// A connection, as the reactors know it: what names a player to whoever does not hold it.
struct ConnId {
    u32 reactor, slot, gen;
    bool operator==(const ConnId&) const = default;
};

// MailKind::kLeft, with a Bytes when what is kept of the player is not what its file holds.
struct Left {
    u32 seat;
    ConnId conn;
};

// MailKind::kSave, with a Bytes; kNotRead.
struct Save {
    u64 uuid_hi, uuid_lo;
};

// MailKind::kSaveAll, kSavedAll: which of the lines of the game that asked it is, what is to be answered - and whether all went
// well.
struct SaveWord {
    u32 id;
    u8 from;   // the owner whose game asked
    u8 flush;  // it is done when it is on the disk, and not when it is on its way there
    u8 ok;
    u8 pad = 0;
};

// MailKind::kKick, followed by the reason as text.
struct Kick {
    ConnId conn;
};

// MailKind::kTravel, with the Traveller.
struct Travel {
    u32 to;  // the owner it goes to
    // What the game it leaves had heard and said of what everyone hears when the player left it - counts of
    // records (Heard, server/everyone.hpp): the hub says the rest to the player where it arrives.
    u32 heard;
    u32 said;
};

// MailKind::kFor, followed by the record.
struct For {
    u32 seat;
    ConnId conn;
    u32 kind;  // the MailKind the record came as
};

}  // namespace server
