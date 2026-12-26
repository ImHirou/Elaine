// SPDX-License-Identifier: GPL-3.0-or-later
// What everyone hears - docs/conventions/dimensions.md, "What everyone hears, and what the server is
// set to". Whatever vanilla addresses to the whole server (PlayerList.broadcastAll,
// broadcastSystemMessage, broadcastChatMessage, the tab list) is told by the game where it happens
// to its own players, as ever, and handed to the hub - which passes it on to every other game in
// the order it heard it: one road, so one order for all who were not there. They hear it a loop
// later, which is the price of the decision.
//
//   MailKind::kTell    a packet, framed: the same bytes for every player of the server (serialize
//                      once: every connection has one compression threshold), with who of them is
//                      to have it;
//   MailKind::kChat    a player's chat message: player_chat begins with a count the server keeps
//                      for each recipient, and says in numbers of each recipient's own what its sender had seen, so what
//                      crosses is its parts (chat::Relay::record), and each game counts for its own players;
//   MailKind::kRoster  the roster: who is online, in which dimension, what the tab list says of it.
//                      The hub writes it (server/hub.hpp); a game reports what it knows of its own
//                      players - one arrived, its mode, its latency - and has a copy of everyone
//                      else's row (Roster), which is what somebody who joins it is told of them.
#pragma once

#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "base/types.hpp"

namespace server {

// A record of what everyone hears is at most this long - far more than a chat message or an advancement is. The mail
// would take a longer one; but the last of these are kept, by the hub and by every game, for whoever is between two games
// when they are said (SaidLog).
inline constexpr u32 kMaxSaid = (64u << 10) - 64;

// MailKind::kTell begins with this; the framed packet follows.
struct Tell {
    enum Audience : u8 {
        kEveryone,   // PlayerList.broadcastAll
        kChatShown,  // ...who has not hidden the chat: a system message (ServerPlayer.sendSystemMessage)
        kChatFull,   // ...who shows the chat in full: a chat message that is nobody's (sendChatMessage)
        kOperators,  // ...the operators among those who have not hidden it (CommandSourceStack.broadcastToAdmins)
        // No packet follows but a level event's type and data (two i32): ServerLevel.globalLevelEvent for the
        // players of the other levels, each of whom hears it where it stands - a packet each.
        kLevelEvent,
        // By a team: a TeamTell follows, the team's name, and then what is said. A system message (a frame) to those who are of
        // the team, or to those who are not (PlayerList.broadcastSystemToTeam, broadcastSystemToAllExceptTeam); a player's words
        // to the team (chat::Relay::record), and those of nobody (a frame): TeamMsgCommand.
        kTeamShown,
        kOthersShown,
        kTeamChat,
        kTeamChatFull,
    };
    u8 audience;
};
// Whom a Tell that goes by a team is not for, whatever it is of (the player a death message is about; all zero: nobody), and how
// long the team's name is. (Who is of the team is asked by the game that hears it, as it hears it.)
struct TeamTell {
    u64 but_hi = 0, but_lo = 0;
    u32 name_len = 0;
};

// MailKind::kRoster begins with this.
struct RosterWord {
    enum What : u8 {
        kArrived,  // a game: this player of mine is one now; the hub, to the others: the row whole
        kGone,     // the hub to the others: it left the server
        kMode,     // its game mode changed (ClientboundPlayerInfoUpdatePacket.Action.UPDATE_GAME_MODE)
        kLatency,  // its latency was measured anew (told to nobody by itself: Game::tell_latencies has it with everybody's)
        // The hub, to the games that neither sent it nor take it: it is in another dimension now. No client is told:
        // the tab list is the server's.
        kMoved,
        // It was put at the end of the list of who is online anew: it died and came back (PlayerList.respawn takes
        // it out of `players` and adds the new one). No client is told: it is `/list` that reads the list.
        kListed,
        // It has a chat session, or another one (ClientboundPlayerInfoUpdatePacket.Action.INITIALIZE_CHAT): chat::Session::told
        // follows.
        kChatSession,
    };
    u8 what;
    u8 mode = 0;          // GameType's id
    u8 dimension = 0;     // which game has it: written by the hub as it passes the word on
    u8 seen_credits = 0;  // kArrived: ServerPlayer.seenCredits, as its file has it
    u32 seat = 0;
    u32 latency_ms = 0;
    // kArrived: the name's length - the name follows, and behind it the profile as a tab-list entry
    // has it (proto::put_profile_wire's bytes).
    u32 name_len = 0;
    u64 uuid_hi = 0, uuid_lo = 0;
    // When it was put at the end of PlayerList.players - it joined, it came back from death: the order of that
    // list is the order of these, whichever dimension each is in (one clock for every thread: base::now_ns).
    u64 listed_ns = 0;
    // kArrived: whence it is connected (server/access.hpp: Address), which `/ban-ip` asks of everyone who is online.
    u64 address_hi = 0, address_lo = 0;
};

// A game's copy of the roster's rows of the players that are in other games: by seat.
class Roster {
  public:
    struct Row {
        bool here = false;
        u8 dimension = 0;
        u8 mode = 0;
        u32 latency_ms = 0;
        u64 listed_ns = 0;  // RosterWord::listed_ns
        // ServerPlayer.seenCredits, as it was when it came onto the server or left this dimension: the end alone shows
        // them, and the end alone asks for them (Game::can_teleport) - so what the end has here is what is.
        bool seen_credits = false;
        Uuid uuid{};
        Uuid address{};  // RosterWord::address_hi, address_lo
        std::string name;
        std::vector<u8> profile;       // put_profile_wire's bytes
        std::vector<u8> chat_session;  // chat::Session::told; empty: none
    };

    explicit Roster(u32 seats) : rows_(seats) {}

    // The hub's word. The row it is about, as it is now - for kGone as it was - or null: a word
    // that is about nobody (a seat there is none of, a player this copy never had).
    const Row* hear(const RosterWord& w, std::span<const u8> tail) {
        if (w.seat >= rows_.size()) return nullptr;
        changes_ += w.what == RosterWord::kArrived || w.what == RosterWord::kGone;
        Row& row = rows_[w.seat];
        switch (w.what) {
            case RosterWord::kArrived:
                if (w.name_len > tail.size()) return nullptr;
                count_ += !row.here;
                row.here = true;
                row.dimension = w.dimension;
                row.mode = w.mode;
                row.latency_ms = w.latency_ms;
                row.listed_ns = w.listed_ns;
                row.seen_credits = w.seen_credits != 0;
                row.uuid = {w.uuid_hi, w.uuid_lo};
                row.address = {w.address_hi, w.address_lo};
                row.name.assign(reinterpret_cast<const char*>(tail.data()), w.name_len);
                row.profile.assign(tail.begin() + w.name_len, tail.end());
                row.chat_session.clear();  // (it has just joined)
                return &row;
            case RosterWord::kGone:
                if (!row.here || !same(row, w)) return nullptr;
                gone_ = std::move(row);
                row = {};
                --count_;
                return &gone_;
            case RosterWord::kMode:
                if (!row.here || !same(row, w)) return nullptr;
                row.mode = w.mode;
                return &row;
            case RosterWord::kLatency:
                if (!row.here || !same(row, w)) return nullptr;
                row.latency_ms = w.latency_ms;
                return &row;
            case RosterWord::kMoved:
                if (!row.here || !same(row, w)) return nullptr;
                row.dimension = w.dimension;
                return &row;
            case RosterWord::kListed:
                if (!row.here || !same(row, w)) return nullptr;
                row.listed_ns = w.listed_ns;
                return &row;
            case RosterWord::kChatSession:
                if (!row.here || !same(row, w)) return nullptr;
                row.chat_session.assign(tail.begin(), tail.end());
                return &row;
            default: return nullptr;
        }
    }
    // A player of this game has gone to another: the row it has there from now on, which no word of the hub
    // brings to the game that sent it.
    void put(u32 seat, Row row) {
        if (seat >= rows_.size()) return;
        ++changes_;
        count_ += !rows_[seat].here;
        row.here = true;
        rows_[seat] = std::move(row);
    }
    // ...and one came from another game: it is a player here, and no row.
    void drop(u32 seat) {
        if (seat >= rows_.size() || !rows_[seat].here) return;
        ++changes_;
        rows_[seat] = {};
        --count_;
    }
    const Row* row(u32 seat) const { return seat < rows_.size() && rows_[seat].here ? &rows_[seat] : nullptr; }
    // ...and the row of who has this UUID: a walk over the seats, for what asks seldom.
    const Row* who(const Uuid& id) const {
        if (count_ == 0) return nullptr;
        for (const Row& row : rows_)
            if (row.here && row.uuid == id) return &row;
        return nullptr;
    }

    u32 seat_of(const Uuid& id) const {  // ...and that one's seat; ~0u: nobody's
        const Row* const row = who(id);
        return row ? static_cast<u32>(row - rows_.data()) : ~0u;
    }

    // fn(seat, const Row&), of everyone who is elsewhere, by seat.
    template <class F>
    void each_seat(F&& fn) const {
        for (u32 seat = 0; seat < rows_.size(); ++seat)
            if (rows_[seat].here) fn(seat, rows_[seat]);
    }

    u32 count() const { return count_; }      // how many players are in other games
    u64 changes() const { return changes_; }  // another number whenever they are others: whoever keeps their names compares it
    // fn(const Row&), of everyone who is elsewhere, by seat.
    template <class F>
    void each(F&& fn) const {
        if (count_ == 0) return;
        for (const Row& row : rows_)
            if (row.here) fn(row);
    }

  private:
    static bool same(const Row& row, const RosterWord& w) { return row.uuid == Uuid{w.uuid_hi, w.uuid_lo}; }

    std::vector<Row> rows_;
    Row gone_;  // the row hear() last took out
    u32 count_ = 0;
    u64 changes_ = 0;
};

// The last of what everyone was told, each by its number - one more than the one before it. Who was between two games when they
// were said is told them where it arrives: a loop's worth or two, which is a few, but that whoever is granted every advancement
// is 121 of them, and that a line of chat that is signed is six kilobytes. So there is room for a thousand, and for a megabyte;
// of what is older nothing is kept, its memory neither.
template <class Word>  // (it has `bytes`)
class SaidLog {
  public:
    static constexpr u32 kMost = 1024;
    static constexpr usize kMostBytes = 1u << 20;

    void put(u32 number, Word word) {
        if (words_.empty()) words_.resize(kMost);
        if (count_ == kMost) drop();
        bytes_ += word.bytes.size();
        words_[number % kMost] = std::move(word);
        last_ = number, ++count_;
        while (bytes_ > kMostBytes && count_ > 1) drop();
    }
    // fn(const Word&, number), of those from `first` to `last` that are still there.
    template <class F>
    void each(u32 first, u32 last, F&& fn) const {
        for (u32 left = count_; left > 0; --left) {
            const u32 number = last_ - left + 1;
            if (static_cast<i32>(number - first) >= 0 && static_cast<i32>(last - number) >= 0) fn(words_[number % kMost], number);
        }
    }
    u32 count() const { return count_; }

  private:
    void drop() {
        Word& oldest = words_[(last_ - count_ + 1) % kMost];
        bytes_ -= oldest.bytes.size();
        oldest = Word{};
        --count_;
    }
    std::vector<Word> words_;
    u32 last_ = 0, count_ = 0;
    usize bytes_ = 0;
};

// A record that is one plain struct and bytes behind it, of any length a record may have.
template <class T>
std::vector<u8> word_with(const T& head, std::span<const u8> a, std::span<const u8> b = {}) {
    std::vector<u8> out(sizeof head + a.size() + b.size());
    std::memcpy(out.data(), &head, sizeof head);
    if (!a.empty()) std::memcpy(out.data() + sizeof head, a.data(), a.size());
    if (!b.empty()) std::memcpy(out.data() + sizeof head + a.size(), b.data(), b.size());
    return out;
}

}  // namespace server
