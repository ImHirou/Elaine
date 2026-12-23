// SPDX-License-Identifier: GPL-3.0-or-later
// Teams: which team each entity is of (Entity.getTeam, without what a class says beside), by its slot.
//
// Vanilla asks the scoreboard: a hash of a player's name, or of a UUID written out as text, for every glance and every push. Here
// the answer is a number by slot, which stands there before anybody asks: 0, of none, for nearly everybody. The numbers are those
// of the snapshot of the teams that the game looks at (server/records/scoreboard.hpp, TeamView), and are worked out anew when
// they are others (Game::follow_teams); who joins or leaves in between is one line (`name`).
//
// Who is made in between is entered here: a player by its name, by the game; anybody else by its UUID, which a team names or does
// not - asked only while some team names one, so that where teams are of players alone an entity that is made costs a branch.
#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "entity/identity.hpp"

namespace entity {

// Whom teams name by a UUID, and which team each is of.
class UuidTeams {
  public:
    static constexpr u32 kUnnamed = ~0u;

    bool empty() const { return who_.empty(); }
    const std::vector<std::pair<Uuid, u16>>& all() const { return who_; }
    // Which team - 0: of none any more -; kUnnamed: nothing is known of it here. (Any thread may ask one that nobody writes.)
    u32 of(const Uuid& id) const {
        const u32 at = place(id);
        return at == UuidIndex::kNoSlot ? kUnnamed : who_[at].second;
    }
    void put(const Uuid& id, u16 team) {
        if (const u32 at = place(id); at != UuidIndex::kNoSlot) {
            who_[at].second = team;
            return;
        }
        who_.emplace_back(id, team);
        if (at_.kept() && at_.add(id, static_cast<u32>(who_.size()) - 1)) return;
        std::vector<Uuid> ids(who_.size());
        std::vector<u32> places(who_.size());
        for (u32 i = 0; i < who_.size(); ++i) ids[i] = who_[i].first, places[i] = i;
        at_.make(ids.data(), places.data(), static_cast<u32>(ids.size()));
    }
    void clear() {
        who_.clear();
        at_.give_up();
    }

  private:
    u32 place(const Uuid& id) const {
        return who_.empty() ? UuidIndex::kNoSlot : at_.look(id, [&](u32 i) { return who_[i].first == id; });
    }

    std::vector<std::pair<Uuid, u16>> who_;
    UuidIndex at_;  // where in it each is; kept while anybody is
};

class Teams {
  public:
    bool none() const { return none_; }  // there is no team at all: nobody has to be asked
    u16 of(u32 slot) const { return slot < of_.size() ? of_[slot] : u16{0}; }

    void put(u32 slot, u16 team) {
        if (slot >= of_.size()) {
            if (team == 0) return;
            of_.resize(slot + 1, 0);
        }
        of_[slot] = team;
    }

    // The teams are others from here on, or counted otherwise: whether there are any, and who that is no player is of which
    // (`named`, which is read here for as long as this lasts). Everybody is of none until `put` or `enter` says otherwise;
    // `had`: the numbers there were, by slot.
    void begin(bool none, std::shared_ptr<const UuidTeams> named, std::vector<u16>& had) {
        none_ = none;
        named_ = std::move(named);
        since_.clear();
        asked_ = named_ && !named_->empty();
        had.swap(of_);
        of_.assign(had.size(), 0);
    }
    // One of them is of another team since, or of none (0). (The entity that has the UUID, if it is here, is its caller's to
    // put.)
    void name(const Uuid& id, u16 team) {
        since_.put(id, team);
        asked_ = true;
    }
    // Whom teams name in all; about how many. (Those who joined since come on top of the snapshot's.)
    usize named() const { return (named_ ? named_->all().size() : 0) + since_.all().size(); }
    template <class F>
    void each_named(F&& fn) const {  // fn(uuid): some of them twice
        if (named_)
            for (const auto& who : named_->all()) fn(who.first);
        for (const auto& who : since_.all()) fn(who.first);
    }

    // The entity table's (Store::create, set_uuid), of what is no player.
    void enter(u32 slot, const Uuid& id) {
        if (LIKELY(!asked_)) return;
        u32 team = since_.of(id);
        if (team == UuidTeams::kUnnamed && named_) team = named_->of(id);
        put(slot, team == UuidTeams::kUnnamed ? u16{0} : static_cast<u16>(team));
    }

  private:
    bool none_ = true, asked_ = false;  // (asked: some team names somebody by a UUID)
    std::vector<u16> of_;               // by slot; as long as the highest that was ever of one
    std::shared_ptr<const UuidTeams> named_;
    UuidTeams since_;
};

}  // namespace entity
