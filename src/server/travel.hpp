// SPDX-License-Identifier: GPL-3.0-or-later
// What crosses from one owner to another - docs/conventions/dimensions.md, "A connection has one
// owner at a time" and "What crosses: a traveller".
//
// Two things cross: a player that joins, from the hub - which every connection that reaches play is
// handed to first - to its game; and a player that goes from one dimension to another, from its game
// to that dimension's (server/travel.cpp). The second goes through the hub's hands too: the hub
// writes the roster, and whatever is said about a player reaches every game in the order the hub
// heard it. (An entity comes with step 6 of that file.)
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
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "net/reactor.hpp"
#include "proto/wire.hpp"
#include "server/boss_bars.hpp"
#include "server/mail.hpp"
#include "server/records/scoreboard.hpp"
#include "server/spawn_search.hpp"

namespace server {

// The records of a connection that were read while nobody held its player: its packets in the
// order they came, and whether it closed behind them.
struct Strays {
    // A connection that sends more than is kept is closed: there is nowhere its packets could wait, once they
    // have been read out of a ring. None comes to that, for it is the reactor that hands them on
    // (Reactor::Port), and the rest waits there:
    //   kMaxBytes: by an owner that has no player of it yet. It is given 64 KiB and 256 packets, until it has
    // the player and has said something to it.
    //   kMaxCrossing: by the game its player leaves, of what came behind the packet that sent it on. That is at
    // the most the six megabytes one connection can have in a ring, in that loop's drain, and the four of each
    // of the two drains until the reactor has read that the connection is another's. (Of an honest client some
    // forty bytes a loop - and, in a creative player's hand, a saved hotbar: nine stacks, each as large as a
    // frame holds it.)
    static constexpr usize kMaxBytes = 256u << 10, kMaxCrossing = 16u << 20;

    std::vector<u8> bytes;  // a packet after the other: u32 length, the body (id + payload)
    bool left = false;      // InKind::Leave came
    bool full = false;      // it sent more than is kept: whoever owns the connection closes it

    // False: over the bound - this one, or one before it - and not taken. (Nor is anything kept any more: it is not run.)
    bool add(const u8* body, u32 n, usize most = kMaxBytes) {
        if (full || bytes.size() + sizeof n + n > most) {
            refuse();
            return false;
        }
        const usize at = bytes.size();
        bytes.resize(at + sizeof n + n);
        std::memcpy(bytes.data() + at, &n, sizeof n);
        if (n) std::memcpy(bytes.data() + at + sizeof n, body, n);
        return true;
    }
    void refuse() {
        full = true;
        std::vector<u8>().swap(bytes);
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

// Where on something that is moved at once somebody is who sits on it (Entity.calculatePassengerTransition): how far from it, and
// turned against it by how much - and how that one was turned and moved itself, which what a move takes against its own is
// taken against.
struct Seat {
    double at[3] = {0, 0, 0};
    float turned[2] = {0, 0};  // yaw, pitch
    float yaw = 0, pitch = 0;
    double v[3] = {0, 0, 0};
};

// How a traveller comes ("Arriving"): a kind and some numbers - never a place that needs a look at
// the world it goes to, which only the game there can take.
struct Arrival {
    enum Kind : u8 {
        kSaved,  // a join: where its file says, or where a newcomer stands
        kExact,  // a place and a facing: `execute in <dimension> run tp`
        // It died and asks to come back: at its respawn place, which is in the dimension it goes to - or, where
        // that is none, at the world's spawn there.
        kRespawn,
        // ...sent on from the dimension its respawn place was in and is no more: at the world's spawn, and it is
        // told that its bed was missing.
        kSpawn,
        // ---- by a portal (server/portals.cpp). None of these knows where it will stand: the game it arrives in
        // looks (the other side of a portal is in its chunks), and what cannot be placed goes back (kBounce).
        // A nether portal: `x`, `y`, `z` are where it stood, scaled to the dimension it goes to - whose game holds
        // that within its border (NetherPortalBlock.getPortalDestination: approximateExitPos, a block), `axis` the entry
        // portal's, `offset` where in that portal's frame it was (Entity.getRelativePortalPosition).
        kNetherPortal,
        kEndPortal,  // into the end: the platform, and END_SPAWN_POINT (EndPortalBlock.getPortalDestination)
        // Out of the end. A player: to its respawn place, with nothing used up - a teleport, not a coming back
        // (ServerPlayer.findRespawnPositionAndUseSpawnBlock(false, ...)); kHomeMissing: sent on from the dimension
        // that place was in and is no more. Anything else: to the world's spawn (kWorldSpawn).
        kHome,
        kHomeMissing,
        kWorldSpawn,
        // It could not be placed where it was sent, and is back: where it left, as it left (`x` ... `vz`).
        kBounce,
        // An end gateway, which leads to a place in its own dimension: `x`, `y`, `z` are the block it keeps
        // (TheEndGatewayBlockEntity.exitPortal), `axis` whether that is the place itself (exactTeleport) or the
        // highest ground about it is looked for (findExitPosition).
        kGateway,
        // ...one in the end that knows no exit: `x`, `y`, `z` are its own block, and where it leads is found or made
        // (Game::find_gateway_exit) before it is a kGateway like any other.
        kGatewayWithoutExit,
    };
    // It died and comes back: it leaves as the dead leave, with no body where it arrives until it asks again.
    bool comes_back() const { return kind == kRespawn || kind == kSpawn; }
    // By a portal: where it will stand is the arriving game's to find (Game::find_place), before it is anybody there.
    bool by_portal() const { return kind >= kNetherPortal; }
    u8 kind = kSaved;
    u8 axis = 0;  // kNetherPortal: 0 - the portal lay along x, 1 - along z (Direction.Axis of its blocks)
    u8 from = 0;  // the dimension it comes from: where a bounce goes
    // ...and the one it left, if it only passed through that one: its place turned out to be in a third (Game::arrive). What a
    // trigger is told (changed_dimension).
    static constexpr u8 kNoOther = 0xFF;
    u8 left = kNoOther;
    double offset[3] = {0.5, 0, 0};
    // What comes by a portal: how large it is (Entity.getDimensions(getPose())) - and `yaw`, `pitch`, `vx`, `vy`,
    // `vz` below are then how it was turned and moved where it left (PositionMoveRotation.of(entity)): what the
    // transition makes of them is worked out where its place is found.
    float width = 0, height = 0;
    // kNetherPortal, once the game it came to has looked at it: which of the chunks a new portal is looked for in
    // were held in the world then (Game::create_portal: the sixteen about (x - 18, z - 18), a bit each) - in vanilla
    // the search runs in the tick it arrives in, and a chunk nothing holds says nothing of its heights.
    bool looked = false;
    u16 had = 0;
    // kHome, and a join of somebody who has never been here: how far the look for a place about the world's spawn has got
    // (Game::find_spawn_place).
    SpawnSearch search;
    // ---- kExact. Where it is, how it is turned and how it moves when it is there - the server's side of
    // ServerGamePacketListenerImpl.teleport (PositionMoveRotation.calculateAbsolute) and of what
    // TeleportCommand.performTeleport does behind it, worked out where it left: nothing of it needs the world ...
    bool on_ground = false;
    double x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0;
    double vx = 0, vy = 0, vz = 0;
    // ...and what its client is told of that (player_position): the rotation as the transition has it, and
    // which parts are offsets from the client's own (Relative: the rotation's and the velocity's - a place in
    // another dimension is never one).
    float told_yaw = 0, told_pitch = 0;
    u32 relatives = 0;
    // ---- what is done to a player once it stands, behind its teleport - as bits and numbers, never a function.
    // A pearl of its landed there (ThrownEnderpearl.onHit): no fall behind it, five points the worse for it, and
    // the sound of it where it stands; `mite`: an endermite where it stood - the numbers of the place it left,
    // in the level it comes to, as vanilla has it ("endermite.snapTo(owner.getX(), ...)").
    bool pearl = false, mite = false;
    double mite_at[3] = {0, 0, 0};
    float mite_yaw = 0, mite_pitch = 0;
    // A spectator sent to what it is to look through (ServerPlayer.setCamera, of an entity in another level): by
    // UUID - it is looked for when the spectator is there.
    bool has_camera = false;
    Uuid camera{};
    // A spectator that followed what it looked through (Entity.teleportSpectators): "serverPlayer.teleport(
    // transition); serverPlayer.setCamera(null)" - its own eyes again, said where it arrives.
    bool own_eyes = false;
    // ---- a player that goes with what it rides (Entity.teleportCrossDimension: each passenger is teleported, "asPassenger",
    // then the vehicle, and "newPassenger.startRiding(newEntity, true, false)"). All of the above is then what is ridden, how
    // that was and where it goes; the player is `seat` behind it, sits on `mount` again - which is `root`, or sits on it - and
    // waits until that is there. One of those who ride it has it with it (`carries`): in its file (PlayerData::vehicle).
    bool rides = false, carries = false;
    // ...and one that looked through somebody who rode there, a mob or a player: it goes where that one does, `seat` behind what
    // all of this is said of, and sits on nothing (Entity.teleportSpectators, of the passenger's own transition).
    bool beside = false;
    Uuid root{}, mount{};
    u32 place = 0;  // ...and how many of those who went with it sat there before it: they get on again in that order
    Seat seat;
    u8 clock = 0;   // the dimension by whose clock the game times in that record are,
    u64 wrote = 0;  // and what it said then (Game::rebase)
};

// Where an arrival stands and how it moves there, once that is known (PositionMoveRotation.calculateAbsolute's
// answer). `keep_ground`: whether it stands on something is what its record says - Entity.teleportCrossDimension
// loads the new entity from the old one's tag and says nothing of the ground.
struct Placed {
    double x = 0, y = 0, z = 0;
    double vx = 0, vy = 0, vz = 0;
    float yaw = 0, pitch = 0;
    bool on_ground = false, keep_ground = false;
    bool as_saved = false;  // none of the above: where and how its record - a player's file - says (a bounce)
    // What a player's client is told of it (player_position): the rotation as the transition has it, and which
    // parts its client takes against its own (Relative).
    float told_yaw = 0, told_pitch = 0;
    u32 relatives = 0;
    // TeleportTransition.postTeleportTransition and missingRespawnBlock.
    bool sound = false, ticket = false, ticket_here = false, missing_respawn = false;
    proto::BlockPos ticket_at{};
    // Found::kGoesOn: the dimension its place is in after all, and how it comes there.
    u8 on = 0, on_kind = 0;
};

// A player on its way from one owner to the next (MailKind::kTravel to the hub, kArrival from it).
struct Traveller final : Parcel {
    // It came by a portal and the chunks its place is looked for in are not in the world yet: it is no player
    // of the game it came to until they are (Game::admit_arrivals) - and what that game was told to say to it or
    // do with it meanwhile is kept here (MailKind::kFor, kKick).
    // Or it rides what has not come yet: `found` - where it will stand is known, and it waits for that alone, for a while
    // (`waited`).
    // Or it joins, has never been here, and waits for the chunks it may appear in (Game::newcomer_waits).
    bool waits = false, found = false;
    u32 waited = 0;
    Placed vehicle_at;        // ...where what it rides will be,
    std::vector<u8> vehicle;  // and that itself, if this one has it: PlayerData::vehicle, out of its file
    Placed placed;            // where it will stand, once that is known (the arrival is a kExact from then on)
    bool goes_on = false;     // ...or: its place is in yet another dimension (placed.on, placed.on_kind)
    std::vector<std::vector<u8>> words;
    std::vector<std::string> kicks;
    // ---- its connection: which, the seat the hub gave it (its slot in every entity table, and the id
    // its client is told), and how what is written to it is framed.
    ConnId conn{};
    u32 seat = 0;
    net::JoinTransport transport{};
    // ---- who it is: what its login said (encode_join's bytes), and what is kept of it
    // (write_player's bytes) - passed on unread by whoever does not own it.
    std::vector<u8> join;
    std::string known_as;  // of a join: the name it was last seen under (Names::joined), its own where it was not
    bool has_file = false;
    std::vector<u8> file;
    // ---- what its connection sent on the way. `closed`: it closed before it was handed over - it
    // never was a player here, and whoever takes it lets go of its slot.
    Strays strays;
    Strays kept;  // ...and what its connection sent the game it arrives in meanwhile
    bool closed = false;
    // ---- of one that was a player in another game (`session`; a join has none): how it comes, the player as
    // it was there - the game's own to read (Game::Crossing): nobody else looks into it - and what its client is
    // to have behind what its arrival sends: framed packets (a look-at, the answer of the command that sent it:
    // every connection has one compression threshold, so a frame is the same bytes wherever it was made).
    // Its file is then what it was when it left - its body, as a file keeps one - and what is written if it
    // cannot arrive (the server stops): it never left.
    Arrival arrival;
    std::unique_ptr<Parcel> session;
    // (...and what its menus told it as they were taken away where it left: vanilla sends that behind `respawn`
    // and before the position, which is where the game it arrives in puts it.)
    std::vector<u8> before_position;
    std::vector<u8> after;
    // The tab list as its client has it - who the game it left had told it is on the server, each by its seat
    // and with its game mode and its chat session. The game it arrives in tells it what differs from its own: who came or went,
    // in a dimension the other had not heard of yet.
    struct Listed {
        u32 seat;
        Uuid uuid;
        u8 mode;
        Uuid chat_session{};  // the id of the one it knows of that player; nought: none
    };
    std::vector<Listed> tab;
    // The bars of /bossbar on its screen, as they were when it left: a client keeps them, and is told what is otherwise by
    // now where it arrives (Game::follow_bars).
    std::vector<BarSeen> bars;
    // How far into the scoreboard's log it had been told when it left, and what it has of the scoreboard: where it arrives it is
    // told the rest (Game::Scores::catch_up).
    u64 scores_told = 0;
    ScoreboardSeen scores_seen;
    // The hub, as it hands a player on: how many records of what everyone hears it had read of the game the
    // player goes to. What that game said behind them, it said to its own players before this one was one -
    // and says to this one as it arrives (Game::arrive).
    u32 hub_read = 0;
    // The game it arrives in: how many it had said itself when it read of this one. What it says from then on is owed to it, as
    // what the hub says is: one list, in the order of it all (Game::owed_) - as far as it stood when this one was made a player
    // (`owed_until`), and was told the rest as everybody.
    u32 said_at = 0, owed_until = 0;
    // (The game it arrives in: how much of what it owes those who arrive in this loop - what everyone hears,
    // read behind their arrival and before they were made players - had been read when this one came.)
    u32 owed_from = 0;
};

// Who waits for the other side of a portal brought what it had sent behind the step into it (Strays::kMaxCrossing): some
// forty bytes, or a saved hotbar of the heaviest stacks. Of noughts that is a few kilobytes on the line, and a hundred who
// wait together would keep a gigabyte. There is room for this much of it; whose is over that is closed when it arrives. (Who
// brought little is not asked.)
void bound_strays(std::span<const std::unique_ptr<Traveller>> arrivals, usize most = 64u << 20);

// An entity that is no player, and carries none, on its way from one dimension to another (MailKind::kCross to the hub, kCrossed
// from it): the record a chunk keeps of it and of who rides it (server/save/persist.cpp: Game::write_group, of the version it
// names) - as Entity.teleportCrossDimension makes the new entity of the old one's saved tag - and how it comes. Several that
// leave one game for another in one loop go in one parcel, in the order they left.
struct Crossers final : Parcel {
    // (What no chunk keeps and vanilla's new entity is given beside its tag - Entity.restoreFrom: "portalCooldown
    // = oldEntity.portalCooldown; portalProcess = oldEntity.portalProcess" - the cooldown is in the tag here; the
    // process, which is of a portal it stands in no more, runs out by itself and is not carried.)
    struct One {
        Arrival arrival;
        std::vector<u8> record;  // (empty: nobody comes, and its place is found for the portal's sake: Game::open_other_side)
        // The game time it left at, by the clock of the game that wrote the record: what the record holds of game times
        // is that clock's, and is moved to the clock of the game that reads it (Game::rebase).
        u64 time = 0;
    };
    u8 version = 0;  // of the records
    u32 to = 0;      // the owner they go to
    std::vector<One> list;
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
    // It has closed, or is being closed: there is nobody to make a player of any more.
    bool gone(ConnId conn) const {
        for (const Waiting& w : waiting_)
            if (w.conn == conn) return w.strays.left || w.strays.full;
        return false;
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
