// SPDX-License-Identifier: GPL-3.0-or-later
// Is a value one of a generated table's? The tags the generator writes out are arrays of ids, sorted.
#pragma once

#include <algorithm>
#include <iterator>

#include "base/types.hpp"

namespace base {

template <usize N>
constexpr bool among(const unsigned short (&sorted)[N], u32 id) {
    return std::binary_search(std::begin(sorted), std::end(sorted), static_cast<unsigned short>(id));
}

}  // namespace base
