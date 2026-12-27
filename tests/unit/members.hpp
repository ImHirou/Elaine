// SPDX-License-Identifier: GPL-3.0-or-later
// What a tag's set has, and what a mob is fed or lured with, as a list from the least number up: what a test holds against the
// names it has written out.
#pragma once

#include <vector>

#include "proto/gen/current.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_TAG_SETS_HPP

template <class Set>
std::vector<unsigned> members_of(Set set) {
    std::vector<unsigned> out;
    proto::gen::tag::each(set, [&](unsigned id) { out.push_back(id); });
    return out;
}
inline std::vector<unsigned> members_of(proto::gen::mobs::Items items) {
    namespace mobs = proto::gen::mobs;
    if (items.what == mobs::kNoItems.what) return {};
    if (items.what & mobs::kOneItem) return {items.what & ~unsigned{mobs::kOneItem}};
    return members_of(proto::gen::tag::Item{items.what});
}
