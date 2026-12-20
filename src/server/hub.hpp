// SPDX-License-Identifier: GPL-3.0-or-later
// The hub: what a server has one of - vanilla's MinecraftServer and PlayerList without the levels
// (docs/conventions/dimensions.md, "The shape").
//
//   * who is online and where (the roster), and the seat of each - its slot in every entity table,
//     the id its client is told;
//   * a join: every connection that reaches play is the hub's first, and is handed to its game with
//     what is kept of the player (the first handover: server/travel.hpp);
//   * the players' files, world.json and ops.json - one owner of a file, so that a leave and a join
//     that pass each other cannot read what is not written yet;
//   * what the server is set to (server/setting.hpp): it passes every change on to every game, in
//     one order;
//   * the console, whose lines it hands to the overworld's game;
//   * a game that is frozen or sprinting, which it conducts: every loop of every game begins when all
//     have ended the one before and the slowest of them is due;
//   * stopping.
//
// It does nothing per entity, per block or per tick: it has no tick. It sleeps on its bell until
// somebody rings - a reactor with a join, a game with mail, the console, its own worker - and
// answers at once, so that what goes through it is held up by no dimension.
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "entity/store.hpp"
#include "net/reactor.hpp"
#include "server/console.hpp"
#include "server/files.hpp"
#include "server/mail.hpp"
#include "server/prelogin.hpp"
#include "server/setting.hpp"
#include "server/settings.hpp"
#include "server/travel.hpp"
#include "server/world_info.hpp"

namespace server {

class Hub {
  public:
    // `online`: how many players there are, for whoever asks the server's status. `console`: where
    // the server's own command lines come from, null for none. `ops`: the operators as ops.json has
    // them - what every game was given too.
    Hub(const Settings& s, std::vector<std::unique_ptr<net::Reactor>>& reactors, Mail& mail, std::atomic<u32>& online,
        Console* console, const WorldInfo& world, std::vector<Op> ops);
    ~Hub();
    Hub(const Hub&) = delete;
    Hub& operator=(const Hub&) = delete;

    // On the hub's thread: until every game has stopped and what they handed over is on the disk.
    // `stop`: the server was asked to stop (whoever sets it rings the hub's bell).
    void run(const std::atomic<bool>& stop);
    // Everything that is there for the hub, once: run() is this, and sleeping until there is more.
    // `now`: base::now_ns(). (By itself for the tests, which play the games.)
    void pass(u64 now);
    bool done() const;                              // every game has stopped
    u64 next_begin() const { return next_begin_; }  // when a loop is due that could not begin yet; 0: none

  private:
    static constexpr u32 kNone = ~0u;
    // The game a player that joins is handed to, and the one the console's lines run in: the
    // overworld's. (Every other game comes with step 4.)
    static constexpr u32 kOverworldGame = 1;

    // Somebody whose connection is the hub's: from its Join until a game has it.
    struct Joining {
        enum State : u8 {
            kWaits,    // whoever is here under its profile is being put out: its file is that one's, once it has left
            kReads,    // its file is being read
            kRead,     // ...and is here
            kRouting,  // its connection is on its way to its game: handed over when the reactor says so
        };
        u64 id;
        ConnId conn;
        net::JoinTransport t;
        Uuid uuid;
        std::string name;
        std::vector<u8> blob;  // what its login said, as it came
        State state;
        u32 seat = kNone;
        bool has_file = false;
        std::vector<u8> file;
        Strays strays;        // what its connection has sent: nobody holds its player yet
        bool closed = false;  // ...and whether it closed while it was on its way
        bool kick = false;    // somebody else logged in under its profile meanwhile: its game puts it out when it has it
    };
    // A row of the roster, by seat.
    struct Online {
        bool here = false;
        Uuid uuid;
        std::string name;
        ConnId conn{};
        u32 game = 0;  // the owner that holds it
    };
    // What the hub knows of a game's loop.
    struct Loop {
        bool waiting = false;  // it has ended a loop and waits to be told to begin the next
        u64 due_ns = 0;        // ...which is due then by its own pace (0: at once)
        bool stopped = false;  // it mails nothing more
    };

    u32 games() const { return box_.owners() - 1; }
    void drain(u32 ri);
    void read_mail(u32 game);
    void post(u32 ri, const net::OutMsg& m);

    // ---- joins
    void on_join(u32 ri, const net::InHeader& h, const u8* payload, u32 n);
    void on_leave(ConnId conn);
    void on_routed(ConnId conn);
    void refuse(ConnId conn, const net::JoinTransport& t, std::string_view reason);
    void kick(ConnId conn, u32 game);
    Joining* joining(ConnId conn);
    void begin_read(Joining& j);
    static void file_read(void* hub, u64 id, std::span<const u8> bytes, bool found);
    void advance_joins();
    bool route(Joining& j);
    std::string player_path(Uuid uuid) const;
    bool keeps_players() const { return !info_.player_dir.empty(); }
    void on_left(const Left& left, std::unique_ptr<Parcel>& bytes);

    // ---- what the server is set to, and what is kept of the world
    void on_set(u32 from, std::span<const u8> record);
    void write_world();

    // ---- conducting, the console, stopping
    void conduct(u64 now);
    void read_console();
    void begin_stop();

    const Settings& s_;
    std::vector<std::unique_ptr<net::Reactor>>& reactors_;
    Mail::Box& box_;
    std::atomic<u32>& online_;
    Console* console_;
    const WorldInfo& info_;

    // The files are written and read by a worker of the hub's own until the workers have a port for
    // each owner (step 4 of dimensions.md): it sleeps but for a join, a leave and an autosave.
    base::Workers io_;
    Files files_;  // (after everything its answers touch)

    base::BufPool pool_;       // what it tells a connection it turns away
    std::vector<u8> touched_;  // per reactor: needs a wake when the pass is done

    std::vector<Online> roster_;  // by seat
    u32 online_count_ = 0;
    entity::Seats seats_;
    std::vector<Joining> joining_;
    u64 join_seq_ = 0;

    WorldSpawn spawn_;
    std::vector<Op> ops_;
    std::unique_ptr<WorldState> kept_;  // what the game last handed over of world.json
    // The game is frozen or sprinting, by the last word of it (Setting::kPace - the game that
    // sprints says when its sprint is over too): every game's loops begin together.
    bool conducting_ = false;
    std::vector<Loop> loops_;  // by owner
    u32 loop_ = 0;             // the loops it has begun: what its mail is stamped with
    u64 next_begin_ = 0;       // when the next loop is due that it could not begin yet; 0: none

    bool stopping_ = false;   // the server stops: nobody joins any more
    bool stop_sent_ = false;  // ...and every game has been told
};

}  // namespace server
