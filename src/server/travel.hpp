// SPDX-License-Identifier: GPL-3.0-or-later
// What crosses from one owner to another - docs/conventions/dimensions.md, "A connection has one
// owner at a time" and "What crosses: a traveller".
//
// Today one thing crosses: a player that joins, from the hub - which every connection that reaches
// play is handed to first - to its game. (An entity, and a player between two dimensions, come with
// step 5 of that file.)
//
// The order of a handover:
//   the old owner   posts OutKind::Route after the last byte it will ever send the connection, and
//                   goes on reading its port: what comes of the connection before its
//                   InKind::Routed are strays - records it does not act on, for the player has
//                   been given up - and go along with it. When Routed has come it mails the Traveller.
//   the new owner   may read its own Routed, and the connection's packets behind it, before the
//                   Traveller's mail or after. What it reads before it holds the player it keeps
//                   (Routed); when the Traveller is here the player is made, and its records are
//                   run in the order the connection sent them: the strays, then what was kept.
// So nothing a connection sent is acted on twice or out of its order, and the new owner writes
// nothing to the stream before the old one has read that it is no longer its.
#pragma once

#include <cstring>
#include <vector>

#include "base/types.hpp"
#include "net/reactor.hpp"
#include "server/mail.hpp"

namespace server {

// The records of a connection that were read while nobody held its player: its packets in the
// order they came, and whether it closed behind them.
struct Strays {
    // A connection that sends more than this before somebody holds its player is closed, as one
    // that fills a ring is.
    static constexpr usize kMaxBytes = 256u << 10;

    std::vector<u8> bytes;  // a packet after the other: u32 length, the body (id + payload)
    bool left = false;      // InKind::Leave came
    bool full = false;      // it sent more than is kept: whoever owns the connection closes it

    // False: over the bound - this one, or one before it - and not taken.
    bool add(const u8* body, u32 n) {
        if (full || bytes.size() + sizeof n + n > kMaxBytes) {
            full = true;
            return false;
        }
        const usize at = bytes.size();
        bytes.resize(at + sizeof n + n);
        std::memcpy(bytes.data() + at, &n, sizeof n);
        if (n) std::memcpy(bytes.data() + at + sizeof n, body, n);
        return true;
    }
    // fn(const u8* body, u32 n) -> bool: false ends the walk (whoever it was for is gone).
    template <class F>
    void each(F&& fn) const {
        for (usize at = 0; at + sizeof(u32) <= bytes.size();) {
            u32 n;
            std::memcpy(&n, bytes.data() + at, sizeof n);
            at += sizeof n;
            if (!fn(bytes.data() + at, n)) return;
            at += n;
        }
    }
};

// A player on its way from one owner to the next (MailKind::kArrival).
struct Traveller final : Parcel {
    // ---- its connection: which, the seat the hub gave it (its slot in every entity table, and the id
    // its client is told), and the cipher of its outbound stream as the last owner left it.
    ConnId conn{};
    u32 seat = 0;
    net::JoinTransport transport{};
    // ---- who it is: what its login said (encode_join's bytes), and what is kept of it
    // (write_player's bytes) - passed on unread by whoever does not own it.
    std::vector<u8> join;
    bool has_file = false;
    std::vector<u8> file;
    // ---- what its connection sent on the way. `closed`: it closed before it was handed over - it
    // never was a player here, and whoever takes it lets go of its slot.
    Strays strays;
    bool closed = false;
};

// The new owner's side: the connections it was routed and holds no player of yet.
class Routed {
  public:
    // Nothing is kept for anybody: a record of a connection without a player is nobody's.
    bool none() const { return waiting_.empty(); }
    // InKind::Routed: the connection is this owner's. What follows is kept until its player is
    // here - unless that came first (the mail was faster than the ring): then nothing is.
    void begin(ConnId conn) {
        for (usize i = 0; i < early_.size(); ++i) {
            if (!(early_[i] == conn)) continue;
            early_.erase(early_.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
        if (!find(conn)) waiting_.push_back({conn, {}});
    }
    enum class Kept : u8 {
        kNo,    // never routed here: the record is nobody's (a player that was put out), as ever
        kYes,   // kept for the player that is on its way
        kFull,  // more than is kept for one: the connection is to be closed
    };
    Kept packet(ConnId conn, const u8* body, u32 n) {
        Waiting* w = find(conn);
        if (!w) return Kept::kNo;
        if (w->strays.full) return Kept::kYes;  // (being closed already: what else it sent is dropped with it)
        return w->strays.add(body, n) ? Kept::kYes : Kept::kFull;
    }
    Kept left(ConnId conn) {
        Waiting* w = find(conn);
        if (!w) return Kept::kNo;
        w->strays.left = true;
        return Kept::kYes;
    }
    // The player is here - made one, or turned away: what its connection sent meanwhile. False:
    // its Routed has not been read yet, and will keep nothing when it is.
    bool take(ConnId conn, Strays& out) {
        for (usize i = 0; i < waiting_.size(); ++i) {
            if (!(waiting_[i].conn == conn)) continue;
            out = std::move(waiting_[i].strays);
            waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
        early_.push_back(conn);
        return false;
    }
    usize waiting() const { return waiting_.size(); }
    usize early() const { return early_.size(); }

  private:
    struct Waiting {
        ConnId conn;
        Strays strays;
    };
    Waiting* find(ConnId conn) {
        for (Waiting& w : waiting_)
            if (w.conn == conn) return &w;
        return nullptr;
    }
    std::vector<Waiting> waiting_;  // few: a handover takes a loop
    std::vector<ConnId> early_;     // whose players came before their Routed
};

}  // namespace server
