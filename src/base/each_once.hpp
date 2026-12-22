// SPDX-License-Identifier: GPL-3.0-or-later
// A list read as the set it stands for.
#pragma once

#include <algorithm>
#include <functional>
#include <numeric>
#include <utility>
#include <vector>

#include "base/types.hpp"

namespace base {

// What a java.util.LinkedHashSet holds that was given `v`: every value once, in the order they first came. Each of a few is
// looked for among those before it; more of them - a tag may list fifty thousand - are sorted beside the list. `less`
// orders the values, and two of which neither is less are one.
template <class T, class Less = std::less<T>>
void each_once(std::vector<T>& v, Less less = {}) {
    constexpr usize kFew = 16;
    std::vector<bool> again(v.size());
    if (v.size() <= kFew) {
        for (usize i = 1; i < v.size(); ++i)
            for (usize k = 0; k < i && !again[i]; ++k) again[i] = !less(v[k], v[i]) && !less(v[i], v[k]);
    } else {
        std::vector<u32> order(v.size());
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return less(v[a], v[b]) || (!less(v[b], v[a]) && a < b); });
        for (usize i = 1; i < order.size(); ++i) again[order[i]] = !less(v[order[i - 1]], v[order[i]]);
    }
    usize kept = 0;
    for (usize i = 0; i < v.size(); ++i) {
        if (again[i]) continue;
        if (kept != i) v[kept] = std::move(v[i]);
        ++kept;
    }
    v.erase(v.begin() + static_cast<isize>(kept), v.end());
}

}  // namespace base
