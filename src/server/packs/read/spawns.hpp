// SPDX-License-Identifier: GPL-3.0-or-later
// Lists of what spawns, as rows (proto::gen::spawning): a biome's by category, and a structure's of its own. One table of entries
// for all of them, behind the jar's: Once has it while packs are read, and puts it in place when every reader is through.
#pragma once

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "base/live.hpp"
#include "server/mobs/spawn_counts.hpp"
#include "server/packs/attributes.hpp"
#include "server/packs/once.hpp"

namespace server::packs {

class SpawnLists {
  public:
    using List = proto::gen::spawning::List;
    using Entry = proto::gen::spawning::Entry;

    // Its place among the entries; one that says what another says lies where that lies. (`may`: what is kept of it is counted.)
    List of(const std::vector<MobSpawns::Spawner>& spawners, Allowance& may) {
        std::vector<Entry> its;
        List out{0, static_cast<u32>(spawners.size()), 0};
        for (const MobSpawns::Spawner& s : spawners) {
            its.push_back(row_of(s, may));
            out.total += static_cast<u32>(s.weight);
        }
        std::vector<std::array<i32, 5>> key;
        for (const Entry& e : its) key.push_back({e.type, e.count, e.weight, e.min, e.max});
        const auto [at, is_new] = known_.try_emplace(std::move(key), static_cast<u32>(entries_.size()));
        if (is_new) {
            entries_.insert(entries_.end(), its.begin(), its.end());
            may.keep(its.size() * (sizeof(Entry) + 5 * sizeof(i32)));
        }
        out.first = at->second;
        return out;
    }
    void put(base::LiveRows& rows) {
        rows.take(proto::gen::spawning::kEntries, std::move(entries_));
        if (!counts_.empty()) rows.point(spawn_counts, std::make_shared<const SpawnCounts>(std::move(counts_)));
    }
    std::span<const Entry> entries() const { return entries_; }  // (a test's question)

  private:
    static bool weighs(const IntProvider& n) {
        return n.kind == IntProvider::kWeightedList || (n.kind == IntProvider::kClamped && weighs(n.terms.front()));
    }
    Entry row_of(const MobSpawns::Spawner& s, Allowance& may) {
        Entry out{static_cast<u16>(s.type), 0, s.weight, 0, 0};
        const IntProvider& n = s.count;
        // (One that is drawn between a number and itself is drawn all the same: "nextInt(1)". A row says of such that it is not.)
        const bool in_a_row = n.kind == IntProvider::kConstant || (n.kind == IntProvider::kUniform && n.min != n.max);
        if (in_a_row && n.min >= INT16_MIN && n.max <= INT16_MAX) {
            out.min = static_cast<i16>(n.min), out.max = static_cast<i16>(n.max);
            return out;
        }
        // (WeightedListInt is no record and has no equals: two that are written alike are two, and who walks from one biome into
        // the other is not in that one's list - canSpawnMobAt.)
        if (!may.step(counts_.size())) return out;
        auto at = weighs(n) ? counts_.end() : std::ranges::find(counts_, n);
        if (at == counts_.end()) {
            if (counts_.size() == UINT16_MAX) return out;  // (none at a time)
            counts_.push_back(n), at = counts_.end() - 1;
        }
        out.count = static_cast<u16>(at - counts_.begin() + 1);
        return out;
    }

    std::vector<Entry> entries_{std::begin(proto::gen::spawning::jar::kEntries), std::end(proto::gen::spawning::jar::kEntries)};
    SpawnCounts counts_;
    std::map<std::vector<std::array<i32, 5>>, u32> known_;
};

inline SpawnLists& spawn_lists_of(Once& out) {
    if (!out.spawns) out.spawns = std::make_shared<SpawnLists>();
    return *out.spawns;
}

}  // namespace server::packs
