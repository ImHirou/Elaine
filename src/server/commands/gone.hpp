// SPDX-License-Identifier: GPL-3.0-or-later
// Who was taken out of a game's world while a run is under way (docs/conventions/command-execution.md, "A run").
//
// Vanilla's source has the entity in its hand: one that a function has killed - `kill @s`, of a marker that has done its work -
// is what it was to the rest of that function. It has its place, its name and its tags, `@s` is still it, and a line that is run
// `at @s` goes on from where it stood. Here an entity is a row, and a row that is given back is another's. So what a run can ask
// of one is kept beside the world for as long as the run lasts, and is found by the handle its sources have.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "entity/store.hpp"

namespace server {

struct Gone {
    entity::Handle who = 0;
    Uuid uuid{};
    double x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0, eyes = 0;
    float width = 0, height = 0;       // of its box
    u32 type = 0, kind = 0, team = 0;  // (`kind`: Game::kind_of)
    std::string player;                // its name, of one
    std::vector<u8> name;              // CustomName
    std::vector<std::string> tags;     // Entity.entityTags
};

// They are as many as one line kills, and each of ten thousand sources may ask for one: found by the handle, at once.
class GoneList {
  public:
    void add(Gone&& gone) {
        if (all_.size() * 2 >= at_.size()) grow();
        enter(gone.who, static_cast<u32>(all_.size()));
        all_.push_back(std::move(gone));
    }
    const Gone* find(entity::Handle who) const {
        if (LIKELY(all_.empty()) || who == 0) return nullptr;
        for (usize i = spot(who); at_[i] != 0; i = (i + 1) & (at_.size() - 1))
            if (all_[at_[i] - 1].who == who) return &all_[at_[i] - 1];
        return nullptr;
    }
    void clear() {
        if (LIKELY(all_.empty())) return;
        if (all_.size() > kKept) {
            std::vector<Gone>().swap(all_);
            std::vector<u32>().swap(at_);
            return;
        }
        all_.clear();
        std::fill(at_.begin(), at_.end(), 0);
    }

  private:
    static constexpr usize kKept = 256;
    usize spot(entity::Handle who) const { return static_cast<usize>(who * 0x9E3779B97F4A7C15ull >> 32) & (at_.size() - 1); }
    void enter(entity::Handle who, u32 n) {
        usize i = spot(who);
        while (at_[i] != 0) i = (i + 1) & (at_.size() - 1);
        at_[i] = n + 1;
    }
    void grow() {
        at_.assign(std::max<usize>(16, at_.size() * 2), 0);
        for (u32 n = 0; n < all_.size(); ++n) enter(all_[n].who, n);
    }

    std::vector<Gone> all_;
    std::vector<u32> at_;  // a place in it and one, by a hash of the handle; 0: free
};

}  // namespace server
