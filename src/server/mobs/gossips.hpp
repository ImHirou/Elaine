// SPDX-License-Identifier: GPL-3.0-or-later
// What a villager has heard of whom (26.3: GossipContainer, EntityGossips, GossipType): five kinds of it, each with how much. No
// game: whose it is, is server/mobs/villager.hpp's.
//
// Every value may be any int that is more than nought - a tag says them (`Gossips`: POSITIVE_INT), and nothing holds one to
// GossipType.max before the next of its kind is added. What is summed up of them wraps as Java's ints do.
//
// Vanilla keeps them in hash maps. Which of two comes first there is seen in one place, the order they are saved in; here they
// are in the order they were first heard in.
#pragma once

#include <algorithm>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_MOBS_HPP

namespace server {

class Gossips {
  public:
    static constexpr u32 kKinds = 5;      // GossipType: gen::mobs::villager::kGossip*, by its ordinal
    static constexpr i32 kDiscard = 2;    // DISCARD_THRESHOLD: what is worth less is forgotten
    static constexpr u32 kMostTold = 10;  // Villager.MAX_GOSSIP_TOPICS: so many draws a talk
    struct Entry {
        Uuid of;
        i32 value[kKinds] = {};  // nought: it has heard nothing of that kind
        bool empty() const {
            return std::ranges::all_of(value, [](i32 v) { return v == 0; });
        }
    };

    bool empty() const { return heard_.empty(); }
    std::span<const Entry> entries() const { return heard_; }
    void clear() { heard_.clear(); }

    // getReputation(entity, type -> true): all it has heard of them, by what each kind weighs. Nought of who it knows nothing of.
    i32 reputation(const Uuid& of) const {
        const Entry* const e = find(of);
        i32 all = 0;
        for (u32 k = 0; e && k < kKinds; ++k) all = java_add(all, java_mul(e->value[k], kind(k).weight));
        return all;
    }

    // add: more of a kind, up to the most there is of it - what is over that already stays, and is cut to it behind
    // (mergeValuesForAddition, makeSureValueIsntTooLowOrTooHigh). `n` below nought takes away (remove).
    void add(const Uuid& of, u32 k, i32 n) {
        i32& v = make(of).value[k];
        const i32 sum = v == 0 ? n : java_add(v, n);  // (mergeInt: the first of its kind is put as it is)
        v = std::min(v != 0 && sum > kind(k).max ? std::max(kind(k).max, v) : sum, kind(k).max);
        if (v < kDiscard) v = 0;
        forget_empty(of);
    }

    // decay: a day has gone by.
    void decay() {
        for (Entry& e : heard_)
            for (u32 k = 0; k < kKinds; ++k)
                if (e.value[k] != 0 && (e.value[k] = java_sub(e.value[k], kind(k).decay_per_day)) < kDiscard) e.value[k] = 0;
        std::erase_if(heard_, [](const Entry& e) { return e.empty(); });
    }

    // transferFrom(source, random, maxCount): of what the other has heard so many are drawn, each by its weight - the same one
    // twice is one -, and what is worth something still behind the telling is heard here, if it is more than was. How many were
    // drawn, told or not. `next_int(bound)`.
    template <class NextInt>
    u32 transfer_from(const Gossips& source, u32 most, NextInt&& next_int) {
        struct Topic {
            u32 entry;
            u8 kind;
            i32 end;  // ranges[i] + 1
            bool drawn;
        };
        std::vector<Topic> all;
        i32 end = 0;
        for (u32 i = 0; i < source.heard_.size(); ++i)
            for (u32 k = 0; k < kKinds; ++k) {
                const i32 weighs = java_mul(source.heard_[i].value[k], kind(k).weight);
                if (source.heard_[i].value[k] == 0) continue;
                end = java_add(end, weighs < 0 ? java_sub(0, weighs) : weighs);
                all.push_back({i, static_cast<u8>(k), end, false});
            }
        // ("random.nextInt(rangesEnd)" throws of a bound that is none: values as large as only a tag has them, and a villager
        // that would stop a vanilla server. It tells nothing here.)
        if (all.empty() || end <= 0 || std::ranges::any_of(all, [](const Topic& t) { return t.end <= 0; })) return 0;
        u32 drawn = 0;
        for (u32 n = 0; n < most; ++n) {
            const i32 choice = static_cast<i32>(next_int(static_cast<u32>(end)));
            // (Arrays.binarySearch over the ends: the first that is not below it.)
            Topic& t = *std::ranges::lower_bound(all, choice, {}, [](const Topic& of) { return of.end - 1; });
            drawn += !t.drawn;
            t.drawn = true;
        }
        for (const Topic& t : all) {
            if (!t.drawn) continue;
            const Entry& e = source.heard_[t.entry];
            const i32 worth = java_sub(e.value[t.kind], kind(t.kind).decay_per_transfer);
            if (worth < kDiscard) continue;
            i32& mine = make(e.of).value[t.kind];
            mine = std::max(mine, worth);
        }
        return drawn;
    }

    // One of `Gossips`: what is said twice is what was said last. (Value is a POSITIVE_INT: others are no gossip.)
    void put(const Uuid& of, u32 k, i32 value) {
        if (value > 0 && k < kKinds) make(of).value[k] = value;
    }
    // putAll: over what is there.
    void put_all(const Gossips& other) {
        for (const Entry& e : other.heard_)
            for (u32 k = 0; k < kKinds; ++k)
                if (e.value[k] != 0) make(e.of).value[k] = e.value[k];
    }

    static const proto::gen::mobs::villager::GossipKind& kind(u32 k) { return proto::gen::mobs::villager::kGossipKinds[k]; }

  private:
    const Entry* find(const Uuid& of) const {
        const auto it = std::ranges::find(heard_, of, &Entry::of);
        return it == heard_.end() ? nullptr : &*it;
    }
    Entry& make(const Uuid& of) {
        if (const Entry* const e = find(of)) return const_cast<Entry&>(*e);
        heard_.push_back({of});
        return heard_.back();
    }
    void forget_empty(const Uuid& of) {
        std::erase_if(heard_, [&](const Entry& e) { return e.of == of && e.empty(); });
    }

    std::vector<Entry> heard_;
};

}  // namespace server
