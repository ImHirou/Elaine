// SPDX-License-Identifier: GPL-3.0-or-later
// The oracle of whoever reads a kind out of data packs: given the jar's own files and nothing else, a reader has to make the
// table that the generator made of them, row for row (docs/conventions/data-packs.md, "The oracle"). Two programs in two
// languages that agree on every value are the test; it needs no pack and no Minecraft, and comes before a reader is shown a pack.
//
//     TEST(PackPaintings, OfTheJarAreTheProgramsOwn) {
//         oracle::Jar jar;
//         packs::Once made;
//         packs::read_paintings(jar.reading(), made);
//         EXPECT_TRUE(oracle::same_rows(made.rows.made_for(painting::kVariants), std::span(painting::jar::kVariants), kNames));
//     }
//
// What the generator folded - inlined, merged, sorted - the reader folds as well, or the test folds what it compares, and says
// so.
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "fields.hpp"
#include "server/packs/reading.hpp"

namespace oracle {

// The pack `vanilla` alone, as a reader is given it: all of it, though no pack touches it. Whatever is wrong with a file of the
// jar's fails the test that holds this.
struct Jar {
    server::packs::Resources files{own()};
    server::packs::Numbers numbers;
    server::packs::Problems problems{files};
    server::packs::Compilation lines;

    // (Of the registries that no client is told of the names are the files' alone: while this is there they have them.)
    Jar() {
        server::packs::KeptNumbers none;
        std::string err;
        EXPECT_TRUE(server::packs::make_numbers(&files, none, nullptr, names_, err)) << err;
        EXPECT_TRUE(none.of.empty());
        named_.apply(names_.patches());
    }
    ~Jar() {
        for (const auto& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    }

    server::packs::Reading reading() {
        server::packs::Reading r{files, numbers, problems, lines};
        r.whole = true;
        return r;
    }

  private:
    static std::vector<server::packs::Pack> own() {
        std::vector<server::packs::Pack> only(1);
        only[0].id = server::packs::kVanilla, only[0].source = server::packs::Pack::kBuiltIn;
        return only;
    }
    base::LiveRows names_;
    base::LiveTables named_;
};

namespace detail {

template <class T>
std::string shown(const T& v) {
    std::ostringstream out;
    if constexpr (std::is_same_v<T, char> || std::is_same_v<T, unsigned char> || std::is_same_v<T, signed char>)
        out << static_cast<int>(v);
    else if constexpr (std::is_floating_point_v<T>)
        out.precision(17), out << v;
    else if constexpr (std::is_enum_v<T>)
        out << static_cast<long long>(v);
    else if constexpr (std::is_convertible_v<const T&, std::string_view>)
        out << '"' << std::string_view(v) << '"';
    else if constexpr (std::is_arithmetic_v<T>)
        out << v;
    else
        out << "(" << sizeof v << " bytes)";
    return out.str();
}

// Where two values differ, "[2], member 1: 5, and 7 in the program": empty where they do not. A float is what it is to the bit.
template <class T>
std::string differ(const T& made, const T& jar) {
    const auto two = [&] { return ": " + shown(made) + ", and " + shown(jar) + " in the program"; };
    if constexpr (std::is_array_v<T>) {
        for (std::size_t i = 0; i < std::extent_v<T>; ++i)
            if (const std::string at = differ(made[i], jar[i]); !at.empty()) return "[" + std::to_string(i) + "]" + at;
        return {};
    } else if constexpr (std::is_same_v<T, const char*>) {
        return std::string_view(made) == jar ? std::string() : two();
    } else if constexpr (std::is_floating_point_v<T>) {
        return std::memcmp(&made, &jar, sizeof made) == 0 ? std::string() : two();
    } else if constexpr (std::is_aggregate_v<T>) {
        std::string at;
        fields::each(made, jar, [&](std::size_t i, const auto& a, const auto& b) {
            at = differ(a, b);
            if (!at.empty()) at = ", member " + std::to_string(i) + at;
            return at.empty();
        });
        return at;
    } else {
        return made == jar ? std::string() : two();
    }
}

}  // namespace detail

// Whether the rows that were made are those of the program; else the first that is not, by its name if there is one, and in what.
// (Members are counted from nought, in the order the row's struct declares them.)
template <class T>
testing::AssertionResult same_rows(std::span<const T> made, std::type_identity_t<std::span<const T>> jar,
                                   std::span<const std::string_view> names = {}) {
    for (std::size_t i = 0; i < std::min(made.size(), jar.size()); ++i) {
        const std::string at = detail::differ(made[i], jar[i]);
        if (at.empty()) continue;
        return testing::AssertionFailure() << "row " << i << (i < names.size() ? " (" + std::string(names[i]) + ")" : "") << at;
    }
    if (made.size() == jar.size()) return testing::AssertionSuccess();
    return testing::AssertionFailure() << made.size() << " rows, and " << jar.size() << " in the program";
}

}  // namespace oracle
