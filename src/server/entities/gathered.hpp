// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include "item/stack.hpp"
#include "proto/wire.hpp"

namespace server {

// What the blocks of one blast drop, until it is thrown out: stacks of up to sixteen, each where the first of it lay
// (ServerExplosion.addOrAppendStack, StackCollector.tryMerge). Vanilla asks every stack there is about every drop. A full one has
// nothing to say, so only those are asked that may take something yet, in the same order: a blast of radius 32 in soil gathers
// 1360 stacks, and asking them all took 80 to 185 ms, these 0.3 to 0.6 (2026-12-27).
class Gathered {
  public:
    static constexpr i32 kLimit = 16;
    struct Stack {
        proto::BlockPos pos;
        item::ItemStack stack;
    };

    void add(proto::BlockPos pos, item::ItemStack&& stack) {
        if (stack.empty()) return;
        const i32 most = static_cast<i32>(stack.max_stack());
        for (usize i = 0; i < open_.size();) {
            item::ItemStack& to = all_[open_[i]].stack;
            const i32 have = static_cast<i32>(to.count()), more = static_cast<i32>(stack.count());
            ++asked;
            if (have + more > most || !item::same_item_same_components(to, stack)) {  // ItemEntity.areMergable
                ++i;
                continue;
            }
            // ItemEntity.merge(.., 16): of one that dropped as more than sixteen the rest comes back to what is added.
            const i32 moved = std::min(std::min(most, kLimit) - have, more);
            to.set_count(static_cast<u32>(have + moved));
            stack.set_count(static_cast<u32>(more - moved));
            if (takes_more(to))
                ++i;
            else
                open_.erase(open_.begin() + static_cast<std::ptrdiff_t>(i));
            if (stack.empty()) return;
        }
        if (takes_more(stack)) open_.push_back(static_cast<u32>(all_.size()));
        all_.push_back({pos, std::move(stack)});
    }

    std::vector<Stack>& all() { return all_; }
    void clear() { all_.clear(), open_.clear(), asked = 0; }

    u64 asked = 0;  // how many stacks were asked, for who pays for the blast

  private:
    // Whether another drop would change it: it is not as full as they get, and there is room for one at all.
    static bool takes_more(const item::ItemStack& s) {
        const i32 most = static_cast<i32>(s.max_stack()), have = static_cast<i32>(s.count());
        return have != std::min(most, kLimit) && have < most;
    }

    std::vector<Stack> all_;
    std::vector<u32> open_;  // of `all_`, those that may take something yet
};

}  // namespace server
