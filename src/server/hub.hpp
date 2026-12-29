// SPDX-License-Identifier: GPL-3.0-or-later
// The hub: what a server has one of - vanilla's MinecraftServer and PlayerList without the levels
// (docs/conventions/dimensions.md, "The shape").
//
//   * who is online and where (the roster), and the seat of each - its slot in every entity table,
//     the id its client is told; every game has a copy of the rows of the players it does not hold;
//   * a join: every connection that reaches play is the hub's first, and is handed to the game of
//     the dimension its file says - a newcomer: of the world's spawn - with what is kept of the
//     player (the first handover: server/travel.hpp);
//   * a player that goes from one dimension to another: its game hands the hub the traveller, the
//     roster says where it is from then on, and the game it goes to is handed it (on_travel) - so a
//     word about a player and the player itself reach a game in one order;
//   * what everyone hears (server/everyone.hpp): what a game tells the whole server is passed on to
//     every other game, in the order the hub heard it;
//   * the data packs (server/packs/keeper.hpp): a worker reads them, and every game is given what they hold;
//   * who may come in: ops.json, the whitelist, the bans (server/access.hpp), and the names it knows (server/names.hpp);
//   * the players' files, world.json and those - one owner of a file, so that a leave and a join
//     that pass each other cannot read what is not written yet;
//   * what the server is set to (server/setting.hpp): it passes every change on to every game, in
//     one order;
//   * the console and the remote one (server/remote_console.hpp), whose lines it hands to the overworld's game;
//   * world.json, of what each game hands it and what is the server's own (server/shared.hpp);
//   * a game that is frozen or sprinting, which it conducts: every loop of every game begins when all
//     have ended the one before and the slowest of them is due;
//   * a server that nobody is on, whose games it lets stand (pause-when-empty-seconds: watch_empty);
//   * stopping.
//
// It does nothing per entity, per block or per tick: it has no tick. It sleeps on its bell until
// somebody rings - a reactor with a join, a game with mail, a console, a worker that has read or
// written a file for it - and answers at once, so that what goes through it is held up by no dimension.
#pragma once

#include <atomic>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "entity/store.hpp"
#include "net/reactor.hpp"
#include "server/access.hpp"
#include "server/console.hpp"
#include "server/dimensions.hpp"
#include "server/everyone.hpp"
#include "server/login/prelogin.hpp"
#include "server/mail.hpp"
#include "server/packs/keeper.hpp"
#include "server/remote_console.hpp"
#include "server/save/files.hpp"
#include "server/save/world_info.hpp"
#include "server/setting.hpp"
#include "server/settings.hpp"
#include "server/shared.hpp"
#include "server/travel.hpp"

namespace server {

class Hub {
  public:
    // `online`: how many players there are, for whoever asks the server's status. `console`: where
    // the server's own command lines come from, null for none. `io`: the hub's port of the workers,
    // which read and write its files and ring its bell. `shared`: what world.json keeps and no game
    // hands over (server/shared.hpp). `ops`: the operators as ops.json has them - what every game
    // was given too. `remote`: where lines come from by RCON, and who is told who is online; null for none.
    Hub(const Settings& s, std::vector<std::unique_ptr<net::Reactor>>& reactors, Mail& mail, std::atomic<u32>& online,
        Console* console, const WorldInfo& world, base::Workers& io, Shared& shared, std::vector<Op> ops,
        RemoteConsole* remote = nullptr);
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
    // The game the console's lines run in, and the one that is there whatever a file or a spawn names.
    static constexpr u32 kOverworldGame = owner_of_dimension(kOverworldDimension);
    // A game that has not looped for this long stands: the log says so, once.
    static constexpr u64 kStandsNs = 10 * 1'000'000'000ull;
    // How long the hub of a server that is paused looks about itself as ever, before it sleeps until it is rung: what it does
    // once a second is done by then (keep_access).
    static constexpr u64 kWindsDownNs = 2 * 1'000'000'000ull;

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
        Address address{};     // whence it is connected
        std::string known_as;  // the name it was last seen under (Names::joined)
        std::vector<u8> blob;  // what its login said, as it came
        State state;
        u32 seat = kNone;
        bool has_file = false;
        std::vector<u8> file;
        bool not_read = false;  // there is a file, and the disk did not give it
        Strays strays;          // what its connection has sent: nobody holds its player yet
        bool closed = false;    // ...and whether it closed while it was on its way
        // It is to go - somebody else logged in under its profile meanwhile, it was banned: its game puts it out when it
        // has it, and tells it this key. Empty: it stays. (Of a text that is there for good.)
        std::string_view kick{};
    };
    // A row of the roster, by seat.
    struct Online {
        bool here = false;
        Uuid uuid;
        std::string name;
        ConnId conn{};
        u32 game = 0;  // the owner that holds it
        Address address{};
        // What its game has reported of it (RosterWord): it is a player there (`arrived` - from
        // then on the other games know its row), and what the tab list says of it.
        bool arrived = false;
        u8 mode = 0;
        u32 latency_ms = 0;
        u64 listed_ns = 0;  // RosterWord::listed_ns
    };
    // Of what everyone hears (kTell, kChat, kSet), by game: how many such records the hub has read from it, and
    // how many it has sent it. A game counts the same two (Game::said_, heard_), and says both of a player it
    // sends on as they were when the player left it.
    struct Counts {
        u32 read = 0;
        u32 sent = 0;
    };
    // One such record as the hub passed it on: who said it, as the how-manieth of its own, and to which games (a bit an owner)
    // it went as the how-manieth of theirs.
    struct Said {
        u32 origin = 0;
        MailKind kind{};
        u32 from_index = 0;
        u32 sent = 0;
        std::vector<u8> bytes;  // the record; and behind it, by owner, that number
        usize length = 0;       // ...of the record alone
        std::span<const u8> record() const { return std::span(bytes).first(length); }
        u32 index_for(u32 game) const {
            u32 n;
            std::memcpy(&n, bytes.data() + length + game * sizeof n, sizeof n);
            return n;
        }
    };
    // What the hub knows of a game's loop.
    struct Loop {
        bool waiting = false;  // it has ended a loop and waits to be told to begin the next
        u64 due_ns = 0;        // ...which is due then by its own pace (0: at once)
        bool busy = false;     // ...and which it needs, whoever is on (LoopEnded::busy)
        bool stopped = false;  // it mails nothing more
        bool quiet = false;    // it has left its loop for good: it sends nobody on any more
        bool ready = false;    // it has opened its world and waits to begin its first loop
        // Mail::Box::loops_of as it was last seen to move, and when: a game that stands.
        u32 loops = 0;
        u64 moved_ns = 0;
        bool stands = false;
    };

    bool is_game(u32 owner) const { return owner != kHub && box_.has(owner); }
    void drain(u32 ri);
    void read_mail(u32 game);
    void post(u32 ri, const net::OutMsg& m);

    // ---- joins
    void on_join(u32 ri, const net::InHeader& h, const u8* payload, u32 n);
    void on_leave(ConnId conn);
    void on_routed(ConnId conn);
    void refuse(ConnId conn, const net::JoinTransport& t, std::string_view key);
    void refuse(ConnId conn, const net::JoinTransport& t, const text::Text& why);
    void kick(ConnId conn, u32 game, std::string_view why);
    Joining* joining(ConnId conn);
    void begin_read(Joining& j);
    static void file_read(void* hub, u64 id, std::span<const u8> bytes, bool found);
    void advance_joins();
    bool route(Joining& j);
    std::string player_path(Uuid uuid) const;
    bool keeps_players() const { return !info_.player_dir.empty(); }
    void on_left(const Left& left, std::unique_ptr<Parcel>& bytes);
    u32 game_of(const Joining& j) const;
    void on_travel(u32 from, const Travel& travel, std::unique_ptr<Parcel>& parcel);
    void on_kick_returned(std::span<const u8> record);
    void on_for_returned(u32 from, std::span<const u8> record);

    // ---- what everyone hears
    void say(u32 from, MailKind kind, std::span<const u8> bytes, bool to_all);
    void say_to(u32 seat, MailKind kind, std::span<const u8> bytes);
    void pass_on(u32 from, MailKind kind, std::span<const u8> bytes);
    void on_roster(u32 from, std::span<const u8> record);

    // ---- what the server is set to, and what is kept of the world
    void on_set(u32 from, std::span<const u8> record);
    void on_bar(u32 from, std::span<const u8> record);
    void on_world(const WorldState& state);
    void write_world();
    void write_scoreboard();
    void write_storages();

    void on_save(u32 from, MailKind kind, std::span<const u8> bytes);
    void tend_savings();

    // ---- who may come in (server/access.hpp)
    void on_access(const SetHeader& h, std::span<const u8> value);
    void reload_whitelist();
    static void whitelist_read(void* hub, u64 tag, std::span<const u8> bytes, bool found);
    void keep_access(u64 now);
    void write_lists();
    void write_list(const std::string& path, const std::string& json);

    // ---- conducting, the console, stopping
    void conduct(u64 now);
    void watch_empty(u64 now);
    void pause(bool on, u64 now);
    bool sleeps() const;
    void read_console();
    void tell_names();
    void begin_stop();
    void watch_loops(u64 now);
    void start_games();
    void tend_packs();

    const Settings& s_;
    std::vector<std::unique_ptr<net::Reactor>>& reactors_;
    Mail::Box& box_;
    std::atomic<u32>& online_;
    Console* console_;
    RemoteConsole* remote_;
    const WorldInfo& info_;

    base::Workers& io_;  // the hub's port of the workers: a join, a leave and an autosave are what it asks of them
    Shared& shared_;
    Files files_;  // (after everything its answers touch)

    base::BufPool pool_;       // what it tells a connection it turns away
    std::vector<u8> touched_;  // per reactor: needs a wake when the pass is done

    std::vector<Online> roster_;  // by seat
    std::vector<Counts> counts_;  // by owner
    SaidLog<Said> said_;          // the last of them
    u32 said_count_ = 0;          // how many there ever were
    u32 online_count_ = 0;
    bool names_changed_ = false;  // somebody came or went, or stands elsewhere in the list of who is online
    entity::Seats seats_;
    std::vector<Joining> joining_;
    u64 join_seq_ = 0;

    WorldSpawn spawn_;
    std::vector<Op> ops_;
    Access access_;
    const AccessFiles access_files_;
    // What this pass has changed: the files to write, that the door is to be told, that who is not on the list is to go.
    enum : u32 { kOpsFile = 1, kBansFile = 2, kIpBansFile = 4, kWhitelistFile = 8, kDoorFile = 16 };
    u32 write_ = 0;
    bool publish_ = false, put_out_unlisted_ = false;
    // `/whitelist reload`: the file is being read; it was asked for again; what was changed since it was asked for.
    bool reloading_ = false, reload_again_ = false;
    std::vector<std::pair<Uuid, std::vector<u8>>> since_reload_;
    u64 names_written_ns_ = 0;  // usercache.json, last
    packs::Keeper packs_;       // the data packs: which there are, which are on, what they hold (docs/conventions/data-packs.md)
    WorldKept kept_;            // what world.json keeps: as the world was opened with it, then as each game last handed it over
    // The game is frozen or sprinting, by the last word of it (Setting::kPace - the game that
    // sprints says when its sprint is over too): every game's loops begin together.
    bool conducting_ = false;
    bool sprinting_ = false;  // ...sprinting, by the same word
    // Nobody is on (watch_empty): since when, 0: somebody is, or the game sprints; and that nothing ticks for that. What the hub
    // had mailed when it last began a loop: more by now is something for a game. And when it last did anything of the kind.
    u64 empty_since_ns_ = 0;
    bool paused_ = false;
    u32 sent_at_loop_ = 0;
    u64 stirred_ns_ = 0;
    std::vector<Loop> loops_;  // by owner
    std::vector<u32> games_;   // the owners that are games: one for each dimension the server runs (DimensionSet)
    u32 loop_ = 0;             // the loops it has begun: what its mail is stamped with
    u64 next_begin_ = 0;       // when the next loop is due that it could not begin yet; 0: none
    // ---- Settings::tick_on_ping: every loop is conducted, and one that is asked for begins at once
    u64 when_asked(u64 due_ns, u64 now);
    AskedTicks::Count asked_;  // the askings that had come when the last loop began
    u64 pinged_ns_ = 0;        // when the first ping since then was seen; 0: none
    u64 asked_ns_ = 0;         // when anything was asked for last
    bool asks_ = false;        // what is mailed now is an asking too: a line of the console, somebody who arrives
    enum Why : u8 { kAWord, kTime, kNoWord, kAtWork, kNobody, kWhys };
    Why why_ = kNobody;  // what the loop that may begin now begins for
    u32 begun_for_[kWhys] = {};

    // `/save-all`, as it was asked for (server/commands/saving.cpp), and which games are not done with it: a bit an owner.
    struct Saving {
        SaveWord word;
        u32 waits_for;
        u32 failures;  // how many of the hub's own writes had gone wrong before it
        bool handed;   // every game has: what is left is in `files_`
        u64 files;     // ...up to that write
    };
    u32 playing() const;  // the games that are there and read their mail, a bit each
    std::vector<Saving> savings_;

    bool started_ = false;    // every game has been told to begin its first loop
    bool stopping_ = false;   // the server stops: nobody joins any more
    bool stop_sent_ = false;  // ...and every game has been told to leave its loop
    bool last_sent_ = false;  // ...and has, and has been told that nothing more comes
};

}  // namespace server
