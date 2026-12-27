// SPDX-License-Identifier: GPL-3.0-or-later
// A feature's file on its way to its rows: shared by features.cpp and tree_features.cpp, and nobody else's.
#pragma once

#include <tuple>
#include <utility>
#include <vector>

#include "server/packs/json.hpp"
#include "server/packs/read/feature_tables.hpp"

namespace server::packs {

struct FeatureRows::Features {
    Features(FeatureRows& of, Record& record) : rows(of), in(record), t(*of.t_) {}

    void read(ft::Feature& f, std::string_view type);

  private:
    template <class T>
    u32 row(std::vector<T>& table, const T& it, std::string_view what);
    std::pair<u32, u32> targets();
    u16 ore();
    u16 block_of(std::string_view key);
    u32 fluid_state(std::string_view key);
    u32 position(std::string_view key);
    std::pair<i32, i32> bounds(std::string_view key, i32 least, i32 most);
    void geode(ft::Feature& f);
    void templates(ft::Feature& f);
    // tree_features.cpp
    void tree(ft::Feature& f);
    void fallen_tree(ft::Feature& f);
    u16 trunk(Record& its);
    u16 foliage(Record& its);
    u16 size(Record& its);
    u16 roots(Record& its);
    std::pair<u16, u16> decorators(std::string_view key);
    void decorator(Record& its, ft::TreeDecorator& out);

    FeatureRows& rows;
    Record& in;
    FeatureRows::Tables& t;
};

// Codec.doubleRange(least, most), of a field that has to be there or need not.
double real_in(Record& in, std::string_view key, double least, double most);
double real_in_or(Record& in, std::string_view key, double otherwise, double least, double most);

}  // namespace server::packs
