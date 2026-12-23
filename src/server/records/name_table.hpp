// SPDX-License-Identifier: GPL-3.0-or-later
// A table by name whose order is vanilla's.
//
// The scoreboard keeps its objectives, its score holders and its teams in fastutil's Object2ObjectOpenHashMap, and the order in
// which that hands them out is seen: it is the order of `/scoreboard objectives list`, of `*`, of the teams a newcomer is told.
// It is where each name lies in an array - which depends on the names, on what came before what, and on what was taken out since
// -, so the table here is that one (it.unimi.dsi.fastutil 8.5.18, read from the jar's library): open addressing, one step at a
// time, the array halved when little is left in it. It is also a good table for what is looked up under a mutex.
//
//   down()   from the last place to the first: iterator(), forEach() - how a list is made of it
//   up()     from the first to the last: stream(), which is what it is saved by, and `*`
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/types.hpp"

namespace server {

// String.hashCode: "31 * h + c" over the UTF-16 units of the text (`s`: UTF-8; what is none counts as the bytes it is).
constexpr u32 java_string_hash(std::string_view s) {
    u32 h = 0;
    for (usize i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        const u32 more = c < 0xC0 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : c < 0xF8 ? 3 : 0;
        if (more == 0 || i + more >= s.size()) {
            h = 31 * h + c, ++i;
            continue;
        }
        u32 point = c & (0x3Fu >> more);
        for (u32 k = 1; k <= more; ++k) point = point << 6 | (static_cast<u8>(s[i + k]) & 0x3F);
        i += 1 + more;
        if (point < 0x10000) {
            h = 31 * h + point;
        } else {
            h = 31 * h + (0xD800 + ((point - 0x10000) >> 10));
            h = 31 * h + (0xDC00 + ((point - 0x10000) & 0x3FF));
        }
    }
    return h;
}

// `Node` has a `std::string name`, which does not change while it is in here. A node stays where it is in memory.
template <class Node>
class NameTable {
  public:
    // Object2ObjectOpenHashMap(16, f): of `half`, 0.5F; else that of Object2ObjectOpenHashMap(), 0.75F.
    explicit NameTable(bool half) : half_(half) { resize_to(kLeast); }

    u32 size() const { return size_; }
    Node* find(std::string_view name) const {
        const u32 hash = mix(java_string_hash(name));
        for (u32 at = hash & mask_; slots_[at].node; at = (at + 1) & mask_)
            if (slots_[at].hash == hash && slots_[at].node->name == name) return slots_[at].node.get();
        return nullptr;
    }
    // Of a name there is none of yet. (insert: "if (size++ >= maxFill) rehash(arraySize(size + 1, f))")
    Node& put(std::unique_ptr<Node> node) {
        const u32 hash = mix(java_string_hash(node->name));
        u32 at = hash & mask_;
        while (slots_[at].node) at = (at + 1) & mask_;
        Node& in = *node;
        slots_[at] = {hash, std::move(node)};
        if (size_++ >= most_) rehash(array_size(size_ + 1));
        return in;
    }
    // removeEntry; null: there is none of that name.
    std::unique_ptr<Node> take(std::string_view name) {
        const u32 hash = mix(java_string_hash(name));
        for (u32 at = hash & mask_; slots_[at].node; at = (at + 1) & mask_) {
            if (slots_[at].hash != hash || slots_[at].node->name != name) continue;
            std::unique_ptr<Node> out = std::move(slots_[at].node);
            --size_;
            shift(at);
            const u32 n = mask_ + 1;
            if (n > kLeast && size_ < most_ / 4 && n > 16) rehash(n / 2);
            return out;
        }
        return nullptr;
    }
    // fn(Node&): nothing is put in or taken out meanwhile.
    template <class F>
    void down(F&& fn) const {
        for (usize at = slots_.size(); at-- > 0;)
            if (slots_[at].node) fn(*slots_[at].node);
    }
    // ...until fn says that this was the last.
    template <class F>
    void down_until(F&& fn) const {
        for (usize at = slots_.size(); at-- > 0;)
            if (slots_[at].node && fn(*slots_[at].node)) return;
    }
    template <class F>
    void up(F&& fn) const {
        for (const Slot& s : slots_)
            if (s.node) fn(*s.node);
    }

  private:
    struct Slot {
        u32 hash = 0;
        std::unique_ptr<Node> node;
    };
    // arraySize(16, 0.5F) and arraySize(16, 0.75F) are both this: minN.
    static constexpr u32 kLeast = 32;

    // HashCommon.mix
    static constexpr u32 mix(u32 h) {
        h *= 0x9E3779B9u;
        return h ^ (h >> 16);
    }
    // HashCommon.arraySize: "Math.max(2, nextPowerOfTwo((long)Math.ceil(expected / f)))"
    u32 array_size(u32 expected) const {
        const u64 want = half_ ? u64{expected} * 2 : (u64{expected} * 4 + 2) / 3;
        u64 n = 2;
        while (n < want) n *= 2;
        return static_cast<u32>(n);
    }
    void resize_to(u32 n) {
        slots_ = std::vector<Slot>(n);
        mask_ = n - 1;
        most_ = std::min(half_ ? n / 2 : n / 4 * 3, n - 1);  // maxFill: "Math.min((int)Math.ceil(n * f), n - 1)"
    }
    void rehash(u32 n) {
        std::vector<Slot> old = std::move(slots_);
        resize_to(n);
        for (usize i = old.size(); i-- > 0;) {
            if (!old[i].node) continue;
            u32 at = old[i].hash & mask_;
            while (slots_[at].node) at = (at + 1) & mask_;
            slots_[at] = std::move(old[i]);
        }
    }
    // shiftKeys: what lies behind the gap and could lie in it moves up.
    void shift(u32 at) {
        for (;;) {
            const u32 last = at;
            for (at = (last + 1) & mask_;; at = (at + 1) & mask_) {
                if (!slots_[at].node) return;
                const u32 home = slots_[at].hash & mask_;
                if (last <= at ? last >= home || home > at : last >= home && home > at) break;
            }
            slots_[last] = std::move(slots_[at]);
        }
    }

    std::vector<Slot> slots_;
    u32 size_ = 0, mask_ = 0, most_ = 0;
    bool half_;
};

}  // namespace server
