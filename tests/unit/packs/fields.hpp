// SPDX-License-Identifier: GPL-3.0-or-later
// The members of an aggregate, one after the other: what two rows of a generated table differ in, without a word about it in the
// table (C++23 has no reflection). For plain structs of numbers, strings, arrays and such structs; no unions, no bases.
#pragma once

#include <array>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace fields {

namespace detail {

struct Any {
    template <class T>
    constexpr operator T() const noexcept;  // (never called)
};
template <std::size_t>
using AnyAt = Any;

template <class T, std::size_t... I>
constexpr bool takes(std::index_sequence<I...>) {
    return requires { T{AnyAt<I>{}...}; };
}
// How many things T is made of where every array is written out: the most that can stand between its braces.
template <class T, std::size_t N = 256>
constexpr std::size_t flat() {
    if constexpr (N == 0)
        return 0;
    else if constexpr (takes<T>(std::make_index_sequence<N>()))
        return N;
    else
        return flat<T, N - 1>();
}
// Whether what stands behind `Before` others may be written as so many things in braces of their own, with `Behind` more after
// it.
template <class T, std::size_t... Before, std::size_t... Inside, std::size_t... Behind>
constexpr bool nests(std::index_sequence<Before...>, std::index_sequence<Inside...>, std::index_sequence<Behind...>) {
    return requires { T{AnyAt<Before>{}..., {AnyAt<Inside>{}...}, AnyAt<Behind>{}...}; };
}
// How many of them the member that stands at `At` is: an array has so many that nothing fits behind the rest. (A string may be
// made of two things as well, and is one.)
template <class T, std::size_t Flat, std::size_t At, std::size_t Of>
constexpr std::size_t width() {
    if constexpr (Of <= 1) {
        return 1;
    } else {
        constexpr auto kBefore = std::make_index_sequence<At>();
        constexpr auto kInside = std::make_index_sequence<Of>();
        if constexpr (nests<T>(kBefore, kInside, std::make_index_sequence<Flat - At - Of>()) &&
                      !nests<T>(kBefore, kInside, std::make_index_sequence<Flat - At - Of + 1>()))
            return Of;
        else
            return width<T, Flat, At, Of - 1>();
    }
}
template <class T, std::size_t Flat, std::size_t At = 0>
constexpr std::size_t members() {
    if constexpr (At >= Flat)
        return 0;
    else
        return 1 + members<T, Flat, At + width<T, Flat, At, Flat - At>()>();
}

}  // namespace detail

template <class T>
inline constexpr std::size_t count = detail::members<T, detail::flat<T>()>();

// fn(i, x's, y's) of each member of two rows, while it says true.
template <class T, class F>
bool each(const T& x, const T& y, F&& fn) {
    constexpr std::size_t n = count<T>;
    static_assert(std::is_aggregate_v<T> && n <= 48, "no plain struct, or one of more members than are written out here");
    if constexpr (n == 0) {
        return true;
    } else if constexpr (n == 1) {
        const auto& [a0] = x;
        const auto& [b0] = y;
        return fn(0, a0, b0);
    } else if constexpr (n == 2) {
        const auto& [a0, a1] = x;
        const auto& [b0, b1] = y;
        return fn(0, a0, b0) && fn(1, a1, b1);
    } else if constexpr (n == 3) {
        const auto& [a0, a1, a2] = x;
        const auto& [b0, b1, b2] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2);
    } else if constexpr (n == 4) {
        const auto& [a0, a1, a2, a3] = x;
        const auto& [b0, b1, b2, b3] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3);
    } else if constexpr (n == 5) {
        const auto& [a0, a1, a2, a3, a4] = x;
        const auto& [b0, b1, b2, b3, b4] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4);
    } else if constexpr (n == 6) {
        const auto& [a0, a1, a2, a3, a4, a5] = x;
        const auto& [b0, b1, b2, b3, b4, b5] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5);
    } else if constexpr (n == 7) {
        const auto& [a0, a1, a2, a3, a4, a5, a6] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6);
    } else if constexpr (n == 8) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7);
    } else if constexpr (n == 9) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8);
    } else if constexpr (n == 10) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9);
    } else if constexpr (n == 11) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10);
    } else if constexpr (n == 12) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11);
    } else if constexpr (n == 13) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12);
    } else if constexpr (n == 14) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13);
    } else if constexpr (n == 15) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14);
    } else if constexpr (n == 16) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15);
    } else if constexpr (n == 17) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16);
    } else if constexpr (n == 18) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17);
    } else if constexpr (n == 19) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18);
    } else if constexpr (n == 20) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19);
    } else if constexpr (n == 21) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20);
    } else if constexpr (n == 22) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21);
    } else if constexpr (n == 23) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22);
    } else if constexpr (n == 24) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22,
                     a23] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22,
                     b23] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23);
    } else if constexpr (n == 25) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24);
    } else if constexpr (n == 26) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25);
    } else if constexpr (n == 27) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26);
    } else if constexpr (n == 28) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27);
    } else if constexpr (n == 29) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28);
    } else if constexpr (n == 30) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29);
    } else if constexpr (n == 31) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30);
    } else if constexpr (n == 32) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31);
    } else if constexpr (n == 33) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32);
    } else if constexpr (n == 34) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33);
    } else if constexpr (n == 35) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34);
    } else if constexpr (n == 36) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35);
    } else if constexpr (n == 37) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36);
    } else if constexpr (n == 38) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37);
    } else if constexpr (n == 39) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38);
    } else if constexpr (n == 40) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39);
    } else if constexpr (n == 41) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40);
    } else if constexpr (n == 42) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41);
    } else if constexpr (n == 43) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41, b42] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41) &&
               fn(42, a42, b42);
    } else if constexpr (n == 44) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41, b42, b43] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41) &&
               fn(42, a42, b42) && fn(43, a43, b43);
    } else if constexpr (n == 45) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43, a44] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41, b42, b43, b44] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41) &&
               fn(42, a42, b42) && fn(43, a43, b43) && fn(44, a44, b44);
    } else if constexpr (n == 46) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43, a44,
                     a45] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41, b42, b43, b44,
                     b45] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41) &&
               fn(42, a42, b42) && fn(43, a43, b43) && fn(44, a44, b44) && fn(45, a45, b45);
    } else if constexpr (n == 47) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43, a44, a45,
                     a46] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41, b42, b43, b44, b45,
                     b46] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41) &&
               fn(42, a42, b42) && fn(43, a43, b43) && fn(44, a44, b44) && fn(45, a45, b45) && fn(46, a46, b46);
    } else if constexpr (n == 48) {
        const auto& [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21, a22, a23,
                     a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43, a44, a45,
                     a46, a47] = x;
        const auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21, b22, b23,
                     b24, b25, b26, b27, b28, b29, b30, b31, b32, b33, b34, b35, b36, b37, b38, b39, b40, b41, b42, b43, b44, b45,
                     b46, b47] = y;
        return fn(0, a0, b0) && fn(1, a1, b1) && fn(2, a2, b2) && fn(3, a3, b3) && fn(4, a4, b4) && fn(5, a5, b5) &&
               fn(6, a6, b6) && fn(7, a7, b7) && fn(8, a8, b8) && fn(9, a9, b9) && fn(10, a10, b10) && fn(11, a11, b11) &&
               fn(12, a12, b12) && fn(13, a13, b13) && fn(14, a14, b14) && fn(15, a15, b15) && fn(16, a16, b16) &&
               fn(17, a17, b17) && fn(18, a18, b18) && fn(19, a19, b19) && fn(20, a20, b20) && fn(21, a21, b21) &&
               fn(22, a22, b22) && fn(23, a23, b23) && fn(24, a24, b24) && fn(25, a25, b25) && fn(26, a26, b26) &&
               fn(27, a27, b27) && fn(28, a28, b28) && fn(29, a29, b29) && fn(30, a30, b30) && fn(31, a31, b31) &&
               fn(32, a32, b32) && fn(33, a33, b33) && fn(34, a34, b34) && fn(35, a35, b35) && fn(36, a36, b36) &&
               fn(37, a37, b37) && fn(38, a38, b38) && fn(39, a39, b39) && fn(40, a40, b40) && fn(41, a41, b41) &&
               fn(42, a42, b42) && fn(43, a43, b43) && fn(44, a44, b44) && fn(45, a45, b45) && fn(46, a46, b46) &&
               fn(47, a47, b47);
    }
}

}  // namespace fields
