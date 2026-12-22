// SPDX-License-Identifier: GPL-3.0-or-later
// BySlot: a record that few entities have - what a boat is beside its row, who sits on whom -, found by the entity's slot.
//
// One word for each slot up to the highest that ever had one, and the records in a pool: who has none pays that word, and a
// walk over those who have one (each) touches nobody else. A record keeps its place in the pool, but the pool may grow:
// `make` moves all of them, so no reference to one is held across it.
#pragma once

#include <utility>
#include <vector>

#include "base/types.hpp"

namespace entity {

template <class T>
class BySlot {
  public:
    bool none() const { return used_ == 0; }
    u32 count() const { return used_; }
    T* find(u32 slot) { return slot < of_slot_.size() && of_slot_[slot] ? &pool_[of_slot_[slot] - 1].it : nullptr; }
    const T* find(u32 slot) const { return const_cast<BySlot*>(this)->find(slot); }
    // The one it has, or a new one.
    T& make(u32 slot) {
        if (slot >= of_slot_.size()) of_slot_.resize(slot + 1, 0);
        if (!of_slot_[slot]) {
            if (free_.empty()) {
                pool_.emplace_back();
                of_slot_[slot] = static_cast<u32>(pool_.size());
            } else {
                of_slot_[slot] = free_.back();
                free_.pop_back();
            }
            pool_[of_slot_[slot] - 1].slot = slot;
            ++used_;
        }
        return pool_[of_slot_[slot] - 1].it;
    }
    void drop(u32 slot) {
        if (slot >= of_slot_.size() || !of_slot_[slot]) return;
        pool_[of_slot_[slot] - 1] = {};
        free_.push_back(of_slot_[slot]);
        of_slot_[slot] = 0;
        --used_;
    }
    // fn(u32 slot, T&), in no order. What is made or dropped meanwhile may be passed over.
    template <class F>
    void each(F&& fn) {
        for (usize i = 0; i < pool_.size(); ++i)
            if (pool_[i].slot != kFree) fn(pool_[i].slot, pool_[i].it);
    }

  private:
    static constexpr u32 kFree = ~0u;
    struct Entry {
        u32 slot = kFree;
        T it{};
    };
    std::vector<u32> of_slot_, free_;  // slot -> its place in pool_ + 1, 0 for none; the places nobody has
    std::vector<Entry> pool_;
    u32 used_ = 0;
};

}  // namespace entity
