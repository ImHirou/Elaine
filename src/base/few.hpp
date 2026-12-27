// SPDX-License-Identifier: GPL-3.0-or-later
// An array that is as long as something is numerous, and nearly always short: a value for each enchantment there is, which are
// forty-three and as many more as somebody's data packs add. It lies on the stack for as long as there are no more than `kUsual`,
// and elsewhere beyond that. Made of noughts, and as long as it was made.
#pragma once

#include <algorithm>
#include <memory>
#include <type_traits>

#include "base/types.hpp"

namespace base {

template <class T, usize kUsual>
class Few {
    static_assert(std::is_trivially_copyable_v<T>);

  public:
    explicit Few(usize n) : n_(n), more_(n > kUsual ? new T[n] : nullptr) { std::fill_n(data(), n, T{}); }
    Few(const Few& of) : n_(of.n_), more_(of.n_ > kUsual ? new T[of.n_] : nullptr) { std::copy_n(of.data(), n_, data()); }
    Few& operator=(const Few&) = delete;

    usize size() const { return n_; }
    T* data() { return LIKELY(!more_) ? here_ : more_.get(); }
    const T* data() const { return LIKELY(!more_) ? here_ : more_.get(); }
    T& operator[](usize i) { return data()[i]; }
    const T& operator[](usize i) const { return data()[i]; }
    T* begin() { return data(); }
    T* end() { return data() + n_; }
    const T* begin() const { return data(); }
    const T* end() const { return data() + n_; }

  private:
    usize n_;
    std::unique_ptr<T[]> more_;
    T here_[kUsual];
};

}  // namespace base
