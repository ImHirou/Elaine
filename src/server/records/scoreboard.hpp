// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard: objectives, scores, what is shown of them, and teams - ServerScoreboard (docs/conventions/records.md, "The
// scoreboard").
//
// The server has one, every dimension's game reads and writes it, and what a line of a command reads must be what the line before
// it wrote, whichever dimension either ran in: it cannot be mail, nor a copy a game (two dimensions that add one to a score in
// the same tick have added two). So it is behind a mutex, as server::Shared is, and rule 1's "nothing that a tick could want
// twice" is kept by what is asked without it. What there is, who writes it and who reads it:
//
//   what                         written                       read
//   objectives, holders, teams   any game, under mutex_        the same (Held); the hub, for the file
//   the log's bytes              under mutex_, at its end      without it: what stood there when the reader asked
//                                                              for it (Reading) is never written again (what stands
//                                                              behind the last who asked may be: State::unheard)...
//   ...a record's `dead`         under mutex_, relaxed         without it, relaxed: a record that is passed over,
//                                                              or is not, is right either way
//   logged_, teams_changed_      under mutex_, released        any thread, at any time, acquired
//   wanted_, named_, uuids_      under mutex_, relaxed         any thread, at any time, relaxed: who reads one a
//                                                              moment late has asked a moment early
//   a TeamView, a TeamRoll       once, by who asks first       by whoever was handed it: it never changes
//
// What a game counts it notes down for itself and writes once a loop (Game::counted_), and how far its players were told is its
// own too (Game::scores_told_, scores_seen_): no other thread sees those.
//
// The mutex is a leaf: who holds it takes no other, sends no packet, looks up no row. A thread that holds Shared's may take it.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "entity/teams.hpp"
#include "nbt/nbt.hpp"
#include "proto/wire.hpp"
#include "server/records/stats.hpp"

namespace server {

// ObjectiveCriteria, by one number: a statistic is one by its own (stat::Id), the rest are these.
namespace criterion {
using Id = u32;
inline constexpr Id kOwn = 0x00FF'0000;  // (no kind of statistic is this)
enum : Id {
    kDummy = kOwn,
    kTrigger,
    kDeathCount,
    kPlayerKillCount,
    kTotalKillCount,
    kHealth,
    kFood,
    kAir,
    kArmor,
    kXp,
    kLevel,
    kTeamKill,                       // teamkill.<color>: sixteen, in the order of TeamColor
    kKilledByTeam = kTeamKill + 16,  // killedByTeam.<color>
    kEnd = kKilledByTeam + 16,
};
// ObjectiveCriteria.isReadOnly: what the player's own tick keeps, and no command writes.
constexpr bool read_only(Id id) { return id >= kHealth && id <= kLevel; }
constexpr bool hearts(Id id) { return id == kHealth; }  // getDefaultRenderType: HEARTS, else INTEGER

// All there are, one behind the other: these, then the statistics by their kinds.
constexpr u32 kIndices = [] {
    u32 n = kEnd - kOwn;
    for (const u32 values : stat::gen::kTypeValues) n += values;
    return n;
}();
inline constexpr std::array<u32, stat::gen::kTypeCount> kFirstOf = [] {
    std::array<u32, stat::gen::kTypeCount> first{};
    u32 n = kEnd - kOwn;
    for (u32 type = 0; type < stat::gen::kTypeCount; ++type) first[type] = n, n += stat::gen::kTypeValues[type];
    return first;
}();
constexpr bool valid(Id id) { return id >= kOwn ? id < kEnd : stat::valid(id); }
constexpr u32 index_of(Id id) { return id >= kOwn ? id - kOwn : kFirstOf[stat::type_of(id)] + stat::value_of(id); }

std::string name(Id id);  // getName: "dummy", "teamkill.red", "minecraft.mined:minecraft.stone"
// byName. False: there is none of that name - or it is none that could be one, and `why` is what Identifier says of that (which
// vanilla throws there and then).
bool by_name(std::string_view name, Id& out, std::string* why = nullptr);
void each_name(const std::function<void(const std::string&)>& fn);  // what ObjectiveCriteriaArgument suggests
}  // namespace criterion

// DisplaySlot, by id: the list, the sidebar, below the name, the sidebars of the sixteen team colours.
namespace display_slot {
enum : u32 { kList, kSidebar, kBelowName, kTeam, kCount = kTeam + 16 };
inline constexpr std::string_view kNames[kCount] = {"list",
                                                    "sidebar",
                                                    "below_name",
                                                    "sidebar.team.black",
                                                    "sidebar.team.dark_blue",
                                                    "sidebar.team.dark_green",
                                                    "sidebar.team.dark_aqua",
                                                    "sidebar.team.dark_red",
                                                    "sidebar.team.dark_purple",
                                                    "sidebar.team.gold",
                                                    "sidebar.team.gray",
                                                    "sidebar.team.dark_gray",
                                                    "sidebar.team.blue",
                                                    "sidebar.team.green",
                                                    "sidebar.team.aqua",
                                                    "sidebar.team.red",
                                                    "sidebar.team.light_purple",
                                                    "sidebar.team.yellow",
                                                    "sidebar.team.white"};
}  // namespace display_slot

// TeamColor, by id.
inline constexpr std::string_view kTeamColors[16] = {
    "black",     "dark_blue", "dark_green", "dark_aqua", "dark_red", "dark_purple",  "gold",   "gray",
    "dark_gray", "blue",      "green",      "aqua",      "red",      "light_purple", "yellow", "white"};

// NumberFormat: how a number is shown - not at all (blank), in a style (its tag), as something else (a component's).
struct NumberFormat {
    enum Kind : u8 { kBlank, kStyled, kFixed, kNone };  // (minecraft:number_format_type, by id; kNone: there is none)
    Kind kind = kNone;
    std::vector<u8> tag;
    bool operator==(const NumberFormat&) const = default;
};

struct Objective {
    std::string name;
    criterion::Id criterion = criterion::kDummy;
    std::vector<u8> title;     // getDisplayName: a component's tag, as text::transcode leaves it
    bool hearts = false;       // getRenderType
    bool auto_update = false;  // displayAutoUpdate: a score that is written is shown under what its holder is called then
    NumberFormat format;
    u32 number = 0;  // which of all there ever were: Scoreboard's own
};

struct Score {
    i32 value = 0;
    bool locked = true;  // of a trigger: `/trigger` may not write it
    // What few scores have: a name of its own that it is shown under (a component's tag), and a format of its own.
    struct Face {
        std::vector<u8> display;
        NumberFormat format;
    };
    std::unique_ptr<Face> face;
    std::span<const u8> display() const { return face ? std::span<const u8>(face->display) : std::span<const u8>(); }
    const NumberFormat& format() const {
        static const NumberFormat kNone;
        return face ? face->format : kNone;
    }
};

// PlayerTeam, as a game reads it.
struct Team {
    enum Visibility : u8 { kAlways, kNever, kHideForOtherTeams, kHideForOwnTeam };   // Team.Visibility, by id
    enum Collision : u8 { kPushAlways, kPushNever, kPushOtherTeams, kPushOwnTeam };  // Team.CollisionRule, by id
    static constexpr u8 kNoColor = 0xFF;

    std::string name;
    std::vector<u8> display_name, prefix, suffix;  // text components, as text::transcode leaves them
    u8 color = kNoColor;                           // TeamColor
    bool friendly_fire = true, see_friendly_invisibles = true;
    u8 name_tags = kAlways, death_messages = kAlways, collision = kPushAlways;
};

// Entity.getStringUUID the other way: the UUID that `name` is, written as an entity's name on the scoreboard is - small letters,
// all thirty-six. False: it is a player's name, or anything else.
bool uuid_of_holder(std::string_view name, Uuid& id);

// Who was of which team at one moment: a player by its name, anybody else by its UUID (Entity.getScoreboardName).
struct TeamRoll {
    std::vector<std::pair<std::string, u16>> members;  // sorted by the name; the team: which of TeamView::teams
    std::shared_ptr<entity::UuidTeams> uuids;          // ...of those whose name is a UUID, once more by that
    u16 of(std::string_view scoreboard_name) const;    // 0: of none
};
// The teams as they were at one moment, and the roll they are counted by.
struct TeamView {
    std::vector<Team> teams;  // [0] is no team
    std::shared_ptr<const TeamRoll> roll;
    static std::shared_ptr<const TeamView> nothing();  // there is no team
};
// Who has joined a team since a roll was made, or left one (0).
struct TeamChange {
    std::string member;
    u16 team = 0;
};
// A game's look at the teams: a snapshot, and how far it has read what changed of the roll since. Most changes are somebody who
// joins - a part of a cube, a vex, what a command summons with a team -, and for one of those nobody copies a roll of thousands.
struct TeamsSeen {
    std::shared_ptr<const TeamView> view = TeamView::nothing();
    std::vector<TeamChange> news;  // those that were new to it when it asked last, in their order
    usize read = 0;                // how many of the changes behind view->roll it has been handed
    u64 changed = ~u64{0};         // Scoreboard::teams_changed() as it was then
};

// What clients are to be told of the scoreboard, in the order it happened: packets without their frames, one behind the other, in
// pieces of memory that are never moved - and, once anybody has been handed them, never written again but for `dead`. The last
// few MiB are kept, whoever has read them: who comes back for something older is told everything anew
// (Scoreboard::Reading::lost).
class ScoreLog {
  public:
    struct Record {
        u32 len;  // of the body that follows: the packet's id and what it says
        u8 dead;  // a set_score behind which there is another of the same score: who has read neither is told that one alone
        u8 pad[3];
    };
    static constexpr usize kPiece = 64u << 10;
    static constexpr usize kKept = 4u << 20;
    static constexpr usize room_for(usize body) { return (sizeof(Record) + body + 7) & ~usize{7}; }

    struct Piece {
        explicit Piece(usize n) : bytes(std::make_unique<u8[]>(n)), size(n) {}
        std::unique_ptr<u8[]> bytes;
        usize size, used = 0;  // (`used`: read and written under the mutex alone)
        u64 begin = 0;         // where in the log it begins
    };
    // A stretch of one that is written: read without the mutex.
    struct Stretch {
        std::shared_ptr<Piece> piece;
        u8* from;
        u8* to;
    };

    // The record of a packet written at `at`, where there are room_for(5 + bound()) bytes. How long it is.
    template <class P>
    static usize write(u8* at, const P& packet) {
        u8* const body = at + sizeof(Record);
        const u8* const stop = packet.encode(proto::put_varint(body, P::kId));
        const Record r{static_cast<u32>(stop - body), 0, {}};
        std::memcpy(at, &r, sizeof r);
        return room_for(r.len);
    }
    // fn(body) for each record of [at, to) that is not dead.
    template <class F>
    static void each(u8* at, const u8* to, F&& fn) {
        while (at < to) {
            u32 len;
            std::memcpy(&len, at + offsetof(Record, len), sizeof len);
            const bool dead = std::atomic_ref<u8>(at[offsetof(Record, dead)]).load(std::memory_order_relaxed) != 0;
            if (!dead) fn(std::span<const u8>(at + sizeof(Record), len));
            at += room_for(len);
        }
    }

    u64 begin() const { return pieces_.empty() ? end_ : pieces_.front()->begin; }
    u64 end() const { return end_; }
    // A packet behind the last. Where it stands.
    template <class P>
    u64 add(const P& packet) {
        const usize room = room_for(5 + packet.bound());
        if (pieces_.empty() || pieces_.back()->size - pieces_.back()->used < room) begin_piece(room);
        Piece& in = *pieces_.back();
        const u64 stands = end_;
        const usize took = write(in.bytes.get() + in.used, packet);
        in.used += took, end_ += took;
        return stands;
    }
    void kill(u64 stands);  // the record that stands there is dead, if it is kept still
    // The record that stands there says this now, if it is kept still and takes as much room. Of one that nobody has been handed.
    template <class P>
    bool write_over(u64 stands, const P& packet) {
        Piece* const in = holding(stands);
        if (!in) return false;
        // (Written beside it first: put_varint stores eight bytes at once, which would reach into the record behind.)
        const usize room = room_for(5 + packet.bound());
        if (beside_.size() < room) beside_.resize(room);
        const usize took = write(beside_.data(), packet);
        u8* const at = in->bytes.get() + (stands - in->begin);
        u32 len;
        std::memcpy(&len, at + offsetof(Record, len), sizeof len);
        if (room_for(len) != took) return false;
        std::memcpy(at, beside_.data(), took);
        return true;
    }
    void since(u64 from, std::vector<Stretch>& out) const;

  private:
    void begin_piece(usize room);
    Piece* holding(u64 stands) const;  // null: it is kept no more

    std::deque<std::shared_ptr<Piece>> pieces_;
    std::vector<u8> beside_;
    u64 end_ = 0;
};

// What the clients of a game have of the scoreboard - or the one that is between two games -: which objectives and which teams.
// Asked only where the log has gone past what they were told last: then all of those are taken away, and everything told anew.
struct ScoreboardSeen {
    std::unordered_set<std::string> objectives, teams;
    void hear(std::span<const u8> body);  // a packet they are sent
};

// The server's one scoreboard. Whoever wants any of it holds it (Held) for as long as it reads and writes, and does nothing else
// meanwhile. What a change is to be told of is written into the log as it is made; the games tell it (Game::tell_scoreboard),
// which whoever wrote calls when it has let go.
class Scoreboard {
    struct State;
    struct Kept;    // an objective, and what the store keeps of it
    struct Holder;  // PlayerScores, and whose they are
    struct One;     // a score

  public:
    Scoreboard();
    ~Scoreboard();
    Scoreboard(const Scoreboard&) = delete;
    Scoreboard& operator=(const Scoreboard&) = delete;

    // ---- asked without the mutex, by any thread, at any time
    // How far the log has come: a game that has told as much has nothing to tell.
    u64 logged() const { return logged_.load(std::memory_order_acquire); }
    // How often a team, or who is of one, has changed: when this moves, there is something new of them (teams()).
    u64 teams_changed() const { return teams_changed_.load(std::memory_order_acquire); }
    // Whether an objective has this criterion: whoever counts one asks this first, and as a rule nothing else.
    bool wants(criterion::Id id) const {
        const u32 i = criterion::index_of(id);
        return (wanted_[i / 64].load(std::memory_order_relaxed) >> (i % 64) & 1) != 0;
    }
    // Whether some objective shows a score under what its holder is called: only then does who writes one say it.
    bool wants_names(criterion::Id id) const {
        const u32 i = criterion::index_of(id);
        return (named_[i / 64].load(std::memory_order_relaxed) >> (i % 64) & 1) != 0;
    }
    // Whether anybody has a score, or is of a team, by a UUID: whoever is no player and goes asks this first.
    bool knows_uuids() const { return uuids_.load(std::memory_order_relaxed) != 0; }

    // What somebody has not been told yet: taken under the mutex (Held::read, Held::all), read without it.
    struct Reading {
        bool lost = false;  // the log does not reach back so far: `all` instead, which is everything there is
        u64 to = 0;         // where somebody is who has been told this
        std::vector<ScoreLog::Stretch> log;
        base::ByteBuf all;
        template <class F>
        void each(F&& fn) {  // fn(body): a packet, without its frame
            for (const ScoreLog::Stretch& s : log) ScoreLog::each(s.from, s.to, fn);
            ScoreLog::each(all.data, all.data + all.len, fn);
        }
    };

    class Held {
      public:
        explicit Held(Scoreboard& board);
        Held(const Held&) = delete;
        Held& operator=(const Held&) = delete;

        // ---- objectives, by their names (objectivesByName). A pointer holds until one is added or taken away.
        const Objective* objective(std::string_view name) const;
        u32 objectives() const;
        void each_objective(const std::function<void(const Objective&)>& fn) const;  // getObjectives, in vanilla's order
        bool add_objective(Objective made);                                          // false: there is one of that name
        void remove_objective(std::string_view name);
        // What `fn` writes of it (title, hearts, auto_update, format), then onObjectiveChanged.
        bool change_objective(std::string_view name, const std::function<void(Objective&)>& fn);
        const Objective* shown(u32 slot) const;           // getDisplayObjective
        void show(u32 slot, std::string_view objective);  // setDisplayObjective; empty: nothing

        // ---- scores, by their holders' names (Entity.getScoreboardName: a player's name, a UUID; or any name)
        const Score* score(std::string_view holder, std::string_view objective) const;  // getPlayerScoreInfo
        const Score* score(std::string_view holder, const Objective& objective) const;
        u32 holders() const;
        std::vector<std::string> tracked() const;  // getTrackedPlayers: whoever has a score, or had one
        void scores_of(std::string_view holder, const std::function<void(const Objective&, const Score&)>& fn) const;
        // Whoever has a score of this objective, in no order that means anything.
        void scores_in(std::string_view objective, const std::function<void(const std::string&, const Score&)>& fn) const;
        void reset(std::string_view holder);                              // resetAllPlayerScores
        void reset(std::string_view holder, std::string_view objective);  // resetSinglePlayerScore

        // ScoreAccess: one score, there from now on, as whoever writes it has it. Good until the objective goes, or the holder.
        class Access {
          public:
            i32 get() const;
            // False: it is read-only, and nothing was written. `called`: getDisplayName of its holder, a component's tag;
            // none: it has no name but its own.
            bool set(i32 value, std::span<const u8> called = {});
            bool add(i32 n, std::span<const u8> called = {}) { return set(java_add(get(), n), called); }
            bool locked() const;
            void lock(bool locked);
            void display(std::span<const u8> name);  // none: its holder's
            void format(const NumberFormat& format);
            // As it is to who asks for it a second time: a score that is there, and not new.
            void asked_again() { fresh_ = false; }

          private:
            friend class Held;
            One& one() const;
            void send();
            State* s_ = nullptr;
            Holder* who_ = nullptr;
            const Kept* of_ = nullptr;
            bool fresh_ = false, writable_ = false;  // requiresSync, canModify
        };
        // getOrCreatePlayerScore. The objective is one there is. `force`: a read-only one is written too.
        Access access(std::string_view holder, const Objective& objective, bool force = false);
        // forAllObjectives(criterion, holder, fn), every one of them written whatever it is.
        void of_criterion(criterion::Id id, std::string_view holder, const std::function<void(Access&)>& fn);

        // Scoreboard.entityRemoved, of whoever is no player: its scores, and whose team it was of.
        void entity_gone(std::string_view uuid);

        // ---- teams, by their names (Scoreboard.teamsByName, teamsByPlayer). A pointer holds until the next change.
        const Team* team(std::string_view name) const;                     // getPlayerTeam; null: there is none
        void each_team(const std::function<void(const Team&)>& fn) const;  // getPlayerTeams, in the order vanilla hands them out
        std::vector<std::string> members(std::string_view team) const;     // PlayerTeam.getPlayers, in that order
        std::string team_of(std::string_view member) const;                // getPlayersTeam: its name; empty: of none
        bool add_team(Team made);                                          // addPlayerTeam; false: there is one of that name
        void remove_team(std::string_view name);                           // removePlayerTeam: its members are of none
        // What `fn` writes of it (all but its name), then onTeamChanged: everybody is told of the whole team.
        bool change_team(std::string_view name, const std::function<void(Team&)>& fn);
        bool join_team(std::string_view member,
                       std::string_view team);     // addPlayerToTeam: out of the one it is of first; false: no such team
        bool leave_team(std::string_view member);  // removePlayerFromTeam(String); false: it is of none

        // ---- telling
        // What was logged since `from`; of a `from` that the log has gone past, everything there is.
        void read(u64 from, Reading& out) const;
        void all(Reading& out) const;  // PlayerList.updateEntireScoreboard: the teams, then every objective that is shown

        // ---- on disk (server/records/scoreboard_file.cpp). A version of its own; everything by its name.
        void write(base::ByteBuf& out) const;
        bool read(std::span<const u8> bytes);  // into an empty one; false: it is none, and nothing of it was taken
        // ScoreboardSaveData.Packed, a vanilla world's: what of it can be read. How much could not.
        u32 import(nbt::Tag packed);

      private:
        void put_kept(std::string_view holder, std::string_view objective, Score score);
        void begun();
        std::lock_guard<std::mutex> lock_;
        State& s_;
    };

    // The teams as they are now: `seen` is brought up to date. (A team that is another makes the snapshot anew, a team that comes
    // or goes the roll as well - and so do as many changes as it has members: whoever asks first makes either, for all games.)
    void teams(TeamsSeen& seen);

    // The file's bytes, if anything changed since they were last asked for (the hub's: Hub::write_scoreboard) - or if what was
    // written then did not come to the disk, which `unsaved` says.
    bool save(base::ByteBuf& out);
    void unsaved();

  private:
    friend class Held::Access;

    mutable std::mutex mutex_;
    std::unique_ptr<State> s_;  // under it: the tables and the log (server/records/scoreboard.cpp)
    // ---- written under it, read without
    std::atomic<u64> logged_{0}, teams_changed_{0};
    std::atomic<u32> uuids_{0};
    // (On lines of their own: every game reads these several times a player a tick, and those above are written all the time.)
    alignas(64) std::array<std::atomic<u64>, (criterion::kIndices + 63) / 64> wanted_{}, named_{};
};

// Where a world keeps it, and the store as it was kept: read by the thread that opens the world, before there is a game.
std::string scoreboard_file(const std::string& world_dir);
void load_scoreboard(const std::string& world_dir, Scoreboard& board, bool writes = true);

}  // namespace server
