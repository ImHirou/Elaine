// SPDX-License-Identifier: GPL-3.0-or-later
// The rows of a table that a data pack may make longer: where they begin, and how many they are
// (docs/conventions/data-packs.md, "Four ways to keep a table"). Whoever reads one does as with an array: `kTypes[i]`,
// `for (const Type& t : kTypes)`, `std::size(kTypes)`.
//
// The generated headers have two of each: `jar::kTypes`, the program's own, an array and a constant - what a constant expression
// is made of -, and `kTypes`, which says those, or somebody's who has made more of them (base/live.hpp: LiveRows::take).
#pragma once

#include "base/types.hpp"

namespace base {

template <class T>
struct Rows {
    const T* rows;
    u32 count;

    constexpr Rows(const T* first, u32 n) : rows(first), count(n) {}
    template <usize N>
    constexpr Rows(const T (&own)[N]) : rows(own), count(N) {}

    ALWAYS_INLINE const T& operator[](usize i) const { return rows[i]; }
    const T* begin() const { return rows; }
    const T* end() const { return rows + count; }
    constexpr const T* data() const { return rows; }
    constexpr u32 size() const { return count; }
};

}  // namespace base
