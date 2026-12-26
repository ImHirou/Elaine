// SPDX-License-Identifier: GPL-3.0-or-later
// What the scoreboard keeps, for the files that are the scoreboard (server/records/scoreboard*.cpp): under its mutex, all of it.
#pragma once

#include "server/records/name_table.hpp"
#include "server/records/scoreboard.hpp"

namespace server {

struct Scoreboard::Kept {
    std::string name;  // (o.name: a NameTable's)
    Objective o;
    bool tracked = false;  // ServerScoreboard.trackedObjectives: it is shown somewhere, and clients know of it
    u32 scores = 0;        // how many have one of it: who looks for them all looks no further than the last
};
struct Scoreboard::One {
    u32 number;  // of the objective
    Score score;
    u64 logged = 0;  // where the last set_score of it stands in the log, and one; 0: none was said
};
struct Scoreboard::Holder {
    std::string name;
    std::vector<One> scores;  // by the objective's number: a holder has a handful, and is looked up by one
    One* find(u32 number);
    One& make(u32 number);
    bool drop(u32 number);
};

struct Scoreboard::State {
    struct Group;
    struct Member {
        std::string name;
        Group* of;
        u32 at;     // which of its team's `members`
        u64 since;  // the how-manieth of all who ever joined one
    };
    struct Group {
        std::string name;  // (team.name)
        Team team;
        std::vector<Member*> members;  // in no order: members_of
        u16 number = 0;                // which it is in `roll` (0: there is none, or it is none of the first 65535)
        u32 most = 0;                  // how many it ever had at once: a HashSet's table grows and does not shrink
    };

    explicit State(Scoreboard& board) : b(board) {}

    template <class P>
    u64 log(const P& packet);
    void name_known(std::string_view name, bool comes);  // Scoreboard::uuids_, of a holder or a member that comes or goes
    void criterion_changed(criterion::Id id);
    void team_changed();                                   // one of them is another than it was
    void teams_moved();                                    // there is one more, or one less: they are counted anew
    void member_moved(std::string_view member, u16 team);  // somebody has joined one, or left one (0)
    void count_teams();                                    // makes the roll
    void track(Kept& o);
    void untrack(Kept& o);
    void show(u32 slot, Kept* o);
    void log_score(const Holder& who, const Kept& of, One& one);
    void score_changed(const Holder& who, const Kept& of, One& one);
    void holder_removed(std::string_view name);
    Holder& holder(std::string_view name);
    void leave(std::string_view member);
    std::vector<const Member*> members_of(const Group& g) const;
    template <class F>
    void each_score(const Kept& of, F&& fn) const;  // fn(Holder&, One&)
    template <class Put>
    void put_objective(const Kept& o, Put&& put) const;
    template <class Put>
    void put_team(const Group& g, bool made, Put&& put) const;

    Scoreboard& b;
    NameTable<Kept> objectives{true};
    NameTable<Holder> holders{true};
    NameTable<Group> teams{false};
    NameTable<Member> members{false};
    std::unordered_map<criterion::Id, std::vector<Kept*>> by_criterion;  // each in the order they were added
    std::unordered_map<u32, Kept*> by_number;                            // One::number
    std::array<Kept*, display_slot::kCount> shown{};
    ScoreLog told;
    // What stands in the log from here on nobody has been handed, and only scores are written there. So a score that is written a
    // thousand times before anybody reads the log - in one line, or in the lines a pack runs in a tick - is one record, which
    // says the last. (A line of `operation` writes one for each pair: past ScoreLog::kKept everybody would be told everything
    // anew, each time it is run.) Whatever else is written there stands behind the scores that came before it: State::log.
    u64 unheard = 0;
    u32 numbers = 0;  // how many objectives there ever were
    u32 tracked = 0;  // how many are shown
    u64 joined = 0;
    bool dirty = false;  // ServerScoreboard.dirty
    // What the games are handed (Scoreboard::teams): none: it is to be made anew. Behind a roll what has changed since.
    std::shared_ptr<const TeamView> view;
    std::shared_ptr<const TeamRoll> roll;
    std::vector<TeamChange> since;
};

}  // namespace server
