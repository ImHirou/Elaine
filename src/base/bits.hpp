// SPDX-License-Identifier: GPL-3.0-or-later
// Sets of numbers, a bit each, of as many words as somebody's numbers need: the biomes a structure starts in, the structures a
// world has. How many biomes and structures there are is known when the server has read its data packs, and not when it is
// compiled.
#pragma once

#include <algorithm>
#include <bit>
#include <vector>

#include "base/rows.hpp"
#include "base/types.hpp"

namespace base {

// One whose words lie somewhere else: a member of a table's row, a table of words, a Bits. A number beyond its words is not in
// it.
struct BitView {
    const u64* words = nullptr;
    u32 count = 0;  // of words

    constexpr BitView() = default;
    constexpr BitView(const u64* first, u32 n) : words(first), count(n) {}
    constexpr BitView(const Rows<u64>& table) : words(table.data()), count(table.size()) {}

    ALWAYS_INLINE bool has(u32 n) const { return n >> 6 < count && (words[n >> 6] >> (n & 63) & 1); }
    bool any() const {
        for (u32 i = 0; i < count; ++i)
            if (words[i]) return true;
        return false;
    }
    // Whether a number is in both.
    bool meets(BitView other) const {
        for (u32 i = 0; i < std::min(count, other.count); ++i)
            if (words[i] & other.words[i]) return true;
        return false;
    }
    // f(n) of each number in it, from the least up.
    template <class F>
    void each(F&& f) const {
        for (u32 i = 0; i < count; ++i)
            for (u64 left = words[i]; left; left &= left - 1) f(i * 64 + static_cast<u32>(std::countr_zero(left)));
    }
    // (The same numbers, however many words either has beyond them.)
    bool operator==(BitView other) const {
        for (u32 i = 0; i < std::max(count, other.count); ++i)
            if ((i < count ? words[i] : 0) != (i < other.count ? other.words[i] : 0)) return false;
        return true;
    }
};

// One that holds its words.
class Bits {
  public:
    Bits() = default;
    Bits(u64 first) : words_{first} {}  // the numbers under 64, as they stand in one word
    explicit Bits(BitView of) : words_(of.words, of.words + of.count) {}

    operator BitView() const { return {words_.data(), static_cast<u32>(words_.size())}; }
    bool has(u32 n) const { return BitView(*this).has(n); }
    bool any() const { return BitView(*this).any(); }
    template <class F>
    void each(F&& f) const {
        BitView(*this).each(f);
    }
    bool operator==(const Bits& other) const { return BitView(*this) == BitView(other); }

    void set(u32 n) {
        if (n >> 6 >= words_.size()) words_.resize((n >> 6) + 1);
        words_[n >> 6] |= u64{1} << (n & 63);
    }
    // None in it; and words() has room for the numbers under `numbers`. (What it had room for once it has again without
    // asking anybody for memory.)
    void clear(u32 numbers = 0) { words_.assign((numbers + 63) / 64, 0); }
    u64* words() { return words_.data(); }

    // What is in `other` as well; and no more than is in both.
    void add(BitView other) {
        if (other.count > words_.size()) words_.resize(other.count);
        for (u32 i = 0; i < other.count; ++i) words_[i] |= other.words[i];
    }
    void keep(BitView other) {
        for (u32 i = 0; i < words_.size(); ++i) words_[i] &= i < other.count ? other.words[i] : 0;
    }

  private:
    std::vector<u64> words_;
};

}  // namespace base
