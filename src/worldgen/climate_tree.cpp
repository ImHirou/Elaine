// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/climate_tree.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace worldgen {

using proto::gen::worldgen::ClimateNode;

namespace {

constexpr usize kChildren = 19;  // CHILDREN_PER_NODE
constexpr u32 kDimensions = 7;
constexpr usize kMostNodes = 0xFFFF;  // (a node says by a u16 where its children begin)

struct Box {
    std::array<i64, kDimensions> min, max;

    void span(const Box& o) {
        for (u32 d = 0; d < kDimensions; ++d) min[d] = std::min(min[d], o.min[d]), max[d] = std::max(max[d], o.max[d]);
    }
    i64 center(u32 d) const { return (min[d] + max[d]) / 2; }  // (towards nought, as a long is divided)
    i64 cost() const {
        i64 all = 0;
        for (u32 d = 0; d < kDimensions; ++d) all += std::abs(max[d] - min[d]);
        return all;
    }
};

// A leaf, or a node over some: `children` of it, in the order the search visits them.
struct Made {
    Box box;
    u16 biome = 0;
    std::vector<Made> children;
};
using Leaves = std::vector<const ClimatePoint*>;

Box box_of(const ClimatePoint& p) { return {p.min, p.max}; }

// sort(children, dimensions, dimension, absolute): by where each lies along one dimension, then along the next, and so on around.
template <class T, class BoxOf>
void sort(std::vector<T>& all, u32 dimension, bool absolute, BoxOf&& box) {
    std::stable_sort(all.begin(), all.end(), [&](const T& a, const T& b) {
        const Box x = box(a), y = box(b);
        for (u32 d = 0; d < kDimensions; ++d) {
            const u32 at = (dimension + d) % kDimensions;
            const i64 p = absolute ? std::abs(x.center(at)) : x.center(at), q = absolute ? std::abs(y.center(at)) : y.center(at);
            if (p != q) return p < q;
        }
        return false;
    });
}

struct Bucket {
    Box box;
    Leaves leaves;
};

// bucketize: "(int) Math.pow(childrenPerNode, Math.floor(Math.log(nodes.size() - 0.01) / Math.log(childrenPerNode)))" at a time -
// the highest power of nineteen that is less than there are.
std::vector<Bucket> bucketize(const Leaves& leaves) {
    usize each = kChildren;
    while (each * kChildren < leaves.size()) each *= kChildren;
    std::vector<Bucket> out;
    for (usize i = 0; i < leaves.size(); ++i) {
        const Box box = box_of(*leaves[i]);
        if (i % each == 0)
            out.push_back({box, {}});
        else
            out.back().box.span(box);
        out.back().leaves.push_back(leaves[i]);
    }
    return out;
}

Made build(Leaves leaves) {
    if (leaves.size() == 1) return {box_of(*leaves[0]), leaves[0]->biome, {}};
    Made out;
    if (leaves.size() <= kChildren) {
        // By how far from nought they lie in all.
        const auto magnitude = [](const ClimatePoint* p) {
            i64 all = 0;
            for (u32 d = 0; d < kDimensions; ++d) all += std::abs(box_of(*p).center(d));
            return all;
        };
        std::stable_sort(leaves.begin(), leaves.end(),
                         [&](const ClimatePoint* a, const ClimatePoint* b) { return magnitude(a) < magnitude(b); });
        for (const ClimatePoint* p : leaves) out.children.push_back({box_of(*p), p->biome, {}});
    } else {
        // Cut along the dimension along which the pieces are the smallest, the first of those that are equally good.
        i64 least = std::numeric_limits<i64>::max();
        u32 along = 0;
        std::vector<Bucket> best;
        for (u32 d = 0; d < kDimensions; ++d) {
            // (In place: what is equal in every dimension stands in the order the last one left it in.)
            sort(leaves, d, false, [](const ClimatePoint* p) { return box_of(*p); });
            std::vector<Bucket> buckets = bucketize(leaves);
            i64 cost = 0;
            for (const Bucket& b : buckets) cost += b.box.cost();
            if (least > cost) least = cost, along = d, best = std::move(buckets);
        }
        sort(best, along, true, [](const Bucket& b) { return b.box; });
        for (Bucket& b : best) out.children.push_back(build(std::move(b.leaves)));
    }
    out.box = out.children[0].box;
    for (const Made& child : out.children) out.box.span(child.box);
    return out;
}

usize count(const Made& of) {
    usize all = of.children.size();
    for (const Made& child : of.children) all += count(child);
    return all;
}

void lay(const Made& of, usize at, std::vector<ClimateNode>& nodes) {
    ClimateNode n{};
    for (u32 d = 0; d < kDimensions; ++d) n.min[d] = static_cast<i16>(of.box.min[d]), n.max[d] = static_cast<i16>(of.box.max[d]);
    n.first = of.children.empty() ? of.biome : static_cast<u16>(nodes.size());
    n.children = static_cast<u16>(of.children.size());
    nodes[at] = n;
    const usize first = nodes.size();
    nodes.resize(first + of.children.size());
    for (usize i = 0; i < of.children.size(); ++i) lay(of.children[i], first + i, nodes);
}

}  // namespace

u32 append_climate_tree(std::span<const ClimatePoint> points, std::vector<ClimateNode>& nodes, std::string& why) {
    if (points.empty()) return why = "Need at least one value to build the search tree.", ~0u;
    const char* const kTooMany = "The biomes that are found by climate come to more than 65535 boxes";
    if (points.size() > kMostNodes) return why = kTooMany, ~0u;
    Leaves leaves;
    for (const ClimatePoint& p : points) leaves.push_back(&p);
    const Made root = build(std::move(leaves));
    if (nodes.size() + 1 + count(root) > kMostNodes) return why = kTooMany, ~0u;
    const u32 at = static_cast<u32>(nodes.size());
    nodes.emplace_back();
    lay(root, at, nodes);
    return at;
}

}  // namespace worldgen
