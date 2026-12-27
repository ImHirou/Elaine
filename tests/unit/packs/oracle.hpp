// SPDX-License-Identifier: GPL-3.0-or-later
// The oracle of whoever reads a kind out of data packs: given the jar's own files and nothing else, a reader has to make the
// table that the generator made of them, row for row (docs/conventions/data-packs.md, "The oracle"). Two programs in two
// languages that agree on every value are the test; it needs no pack and no Minecraft, and comes before a reader is shown a pack.
//
// **It asks twice, for the first question can be answered without reading anything**: a reader's rows begin as the program's own
// (Reading::rows), and one that goes by an entry's number, or by its name, is right about the jar's alone.
//
//     TEST(PackPaintings, OfTheJarsFilesAreTheProgramsRows) {
//         oracle::Jar jar;
//         packs::Once made;
//         packs::read_paintings(jar.reading(), made);
//         EXPECT_TRUE(oracle::same_rows(made.rows.made_for(painting::kVariants), std::span(painting::jar::kVariants), kNames));
//     }
//     TEST(PackPaintings, OfTheSameFilesInAPackAreTheSameRows) {
//         oracle::Twice twice({"painting_variant"});  // each of the jar's files once more, as x:alban, x:aztec...
//         packs::Once made;
//         packs::read_paintings(twice.reading(), made);
//         const auto rows = made.rows.made_for(painting::kVariants);
//         EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(rows), std::span(painting::jar::kVariants), kNames));
//     }
//
// What the generator folded - inlined, merged, sorted - the reader folds as well, or the test folds what it compares, and says
// so; and where a row says its own name, the test takes that out of it first. What no file of the jar's says - a field that none
// has, an entry written out where all name one - no oracle sees: that is a list in the reader's test, and a pack for each.
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "../temp_dir.hpp"
#include "fields.hpp"
#include "server/packs/reading.hpp"

namespace oracle {

// The pack `vanilla` alone, as a reader is given it: all of it, though no pack touches it. Whatever is wrong with a file of the
// jar's fails the test that holds this.
struct Jar {
    server::packs::Resources files;
    server::packs::Numbers numbers;
    server::packs::Problems problems{files};
    server::packs::Compilation lines;

    Jar() : Jar(own()) {}
    ~Jar() {
        for (const auto& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    }

    server::packs::Reading reading() {
        server::packs::Reading r{files, numbers, problems, lines};
        r.whole = true;
        return r;
    }

  protected:
    static std::vector<server::packs::Pack> own() {
        std::vector<server::packs::Pack> only(1);
        only[0].id = server::packs::kVanilla, only[0].source = server::packs::Pack::kBuiltIn;
        return only;
    }
    // (The registries as the server has them: numbers for what a pack brings where somebody reads its kind.)
    explicit Jar(std::vector<server::packs::Pack> packs) : files(std::move(packs)) {
        server::packs::KeptNumbers none;
        std::string err;
        EXPECT_TRUE(server::packs::make_numbers(&files, none, &server::packs::takes_entries, names_, err)) << err;
        named_.apply(names_.patches());
    }

  private:
    base::LiveRows names_;
    base::LiveTables named_;
};

namespace detail {
// A pack with each of the jar's files of some kinds, under the namespace `x`.
struct Copied {
    TempDir dir;
    std::vector<server::packs::Pack> packs;

    Copied(std::vector<server::packs::Pack> own, std::initializer_list<std::string_view> folders) : packs(std::move(own)) {
        namespace fs = std::filesystem;
        const server::packs::Resources jar(packs);
        std::string bytes, why;
        for (const std::string_view folder : folders)
            jar.each(folder, ".json", [&](const std::string& id, std::span<const server::packs::Resources::Resource> stack) {
                EXPECT_TRUE(jar.read(stack.back(), bytes, why)) << why;
                const fs::path at =
                    fs::path(dir.path) / "data" / "x" / folder / (id.substr(std::string_view("minecraft:").size()) + ".json");
                fs::create_directories(at.parent_path());
                std::ofstream(at, std::ios::binary) << bytes;
            });
        server::packs::Pack& mine = packs.emplace_back();
        mine.id = "file/x", mine.path = dir.path;
    }
};
}  // namespace detail

// ...and with it a pack that has each of the jar's files of these kinds once more, as its own: behind the jar's rows stand as
// many again, in the same order (their files' names are the same).
struct Twice : private detail::Copied, public Jar {
    explicit Twice(std::initializer_list<std::string_view> folders) : Copied(own(), folders), Jar(packs) {}
};
template <class T>
std::span<const T> of_the_pack(std::span<const T> rows) {
    EXPECT_EQ(rows.size() % 2, 0u);
    return rows.subspan(rows.size() / 2);
}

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
