// SPDX-License-Identifier: GPL-3.0-or-later
// Teams: which team each entity is of (Entity.getTeam, without what a class says beside), by its slot.
//
// Vanilla asks the scoreboard: a hash of a player's name, or of a UUID written out as text, for every glance and every push. Here
// the answer is a number by slot, which stands there before anybody asks: 0, of none, for nearly everybody. The numbers are those
// of the snapshot of the teams that the game looks at (server/records/scoreboard.hpp, TeamView), and are worked out anew when
// that is replaced (Game::follow_teams).
//
// Who is made in between is entered here: a player by its name, by the game; anybody else by its UUID, which a team names or does
// not - asked only while some team names one, so that where teams are of players alone an entity that is made costs a branch.
// Who is destroyed is of no team any more (Scoreboard.entityRemoved), and that is the scoreboard's to be told: `gone`.
#pragma once

#include <utility>
#include <vector>

#include "base/types.hpp"
#include "entity/identity.hpp"

namespace entity {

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

    // The teams are others from here on: whether there are any, and who that is no player is of which (`named`: a UUID each,
    // once). Everybody is of none until `put` says otherwise; `had`: the numbers there were, by slot.
    void begin(bool none, std::vector<std::pair<Uuid, u16>>&& named, std::vector<u16>& had) {
        none_ = none;
        named_ = std::move(named);
        had.swap(of_);
        of_.assign(had.size(), 0);
        if (named_.empty()) return by_uuid_.give_up();
        std::vector<Uuid> ids(named_.size());
        std::vector<u32> places(named_.size());
        for (u32 i = 0; i < named_.size(); ++i) ids[i] = named_[i].first, places[i] = i;
        by_uuid_.make(ids.data(), places.data(), static_cast<u32>(ids.size()));
    }
    const std::vector<std::pair<Uuid, u16>>& named() const { return named_; }

    // ---- the entity table's (Store::create, set_uuid, destroy), of what is no player
    void enter(u32 slot, const Uuid& id) {
        if (LIKELY(named_.empty())) return;
        const u32 at = by_uuid_.find(id, [&](u32 i) { return named_[i].first == id; });
        put(slot, at == UuidIndex::kNoSlot ? u16{0} : named_[at].second);
    }
    void leave(u32 slot, const Uuid& id) {
        if (LIKELY(of(slot) == 0)) return;
        of_[slot] = 0;
        gone.push_back(id);
    }

    // Who was of a team and is no more, by its UUID: whoever keeps the teams strikes them off, and empties this. (One that leaves
    // with its chunk, or for another dimension, stays what it is: its number is taken off it first - Game::remove_entity.)
    std::vector<Uuid> gone;

  private:
    bool none_ = true;
    std::vector<u16> of_;                      // by slot; as long as the highest that was ever of one
    std::vector<std::pair<Uuid, u16>> named_;  // whom a team names by a UUID
    UuidIndex by_uuid_;                        // ...and where in that list it is; kept while it is not empty
};

}  // namespace entity
