// SPDX-License-Identifier: GPL-3.0-or-later
// FeatureSorter, of the 26.3 jar.
#include "worldgen/biomes.hpp"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/log.hpp"
#include "proto/registries.hpp"
#include "worldgen/budget.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/generation.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
namespace ft = wg::feature;

// What a generator has of a biome's features: all of them, or - of the one biome of a world of layers - lists of its own.
struct FeatureOrder::Brings {
    u32 biome = ~0u;
    std::vector<std::vector<u16>> own;

    u32 steps(u32 of) const { return of == biome ? static_cast<u32>(own.size()) : steps_of(of); }
    std::span<const u16> features(u32 of, u32 step) const {
        if (of != biome) return features_of(of, step);
        return step < own.size() ? std::span<const u16>(own[step]) : std::span<const u16>();
    }
};

namespace {

using Brings = FeatureOrder::Brings;

// Room for the sets of all biomes together: a pack of a thousand biomes and four thousand features takes one of these megabytes.
constexpr usize kMostWords = usize{64} << 17;  // 64 MB
// ...and features that all the biomes of a generator name, each as often as it is named.
constexpr usize kMostNamed = usize{8} << 20;
// What naming the biomes of a cycle may take, in features looked at: each biome is left out once, and all others are sorted.
constexpr u64 kMostNaming = u64{1} << 26;

// What a sorter goes through: a biome's features one behind the other, step by step, as nodes. A node is a feature in a step
// (FeatureSorter.FeatureData): the same feature in two steps is two of them.
struct Nodes {
    std::vector<u32> of;       // all the biomes', a number each
    std::vector<usize> first;  // ...of each biome; and the end
    std::vector<u32> step;     // by node: numbered as `featureDataComparator` orders them, the step first,
    std::vector<u16> placed;   // then by when a feature was first met
    u32 steps = 0;             // maxStep
    u32 count() const { return static_cast<u32>(step.size()); }
};

Nodes nodes_of(std::span<const u16> biomes, const Brings& brings) {
    Nodes out;
    std::vector<u32> met(ft::kPlaced.size(), ~0u);  // "featureIndex.computeIfAbsent(feature, nextFeatureIndex)"
    std::vector<u16> by_index;
    std::vector<u64> keys;
    out.first.push_back(0);
    for (const u16 biome : biomes) {
        out.steps = std::max(out.steps, brings.steps(biome));
        for (u32 step = 0; step < brings.steps(biome); ++step)
            for (const u16 placed : brings.features(biome, step)) {
                u32& index = met[placed];
                if (index == ~0u) index = static_cast<u32>(by_index.size()), by_index.push_back(placed);
                keys.push_back(u64{step} << 32 | index);
            }
        out.first.push_back(keys.size());
    }
    std::vector<u64> each = keys;
    std::sort(each.begin(), each.end());
    each.erase(std::unique(each.begin(), each.end()), each.end());
    for (const u64 key : each)
        out.step.push_back(static_cast<u32>(key >> 32)), out.placed.push_back(by_index[static_cast<u32>(key)]);
    out.of.reserve(keys.size());
    for (const u64 key : keys) out.of.push_back(static_cast<u32>(std::lower_bound(each.begin(), each.end(), key) - each.begin()));
    return out;
}

// Graph.depthFirstSearch from every node in their order, along the edges from each feature of a biome to the next: the nodes in
// the order in which they were done with - "reverseTopologicalOrder". False: there is a circle. `without`: biomes that are left
// out.
bool sorted(const Nodes& nodes, const std::vector<u8>& without, std::vector<u32>* out) {
    // `edges`: of each node those behind it, from the least up (a TreeSet), each once.
    std::vector<u64> edges;
    edges.reserve(nodes.of.size());
    for (usize b = 0; b + 1 < nodes.first.size(); ++b) {
        if (without[b]) continue;
        for (usize i = nodes.first[b] + 1; i < nodes.first[b + 1]; ++i) edges.push_back(u64{nodes.of[i - 1]} << 32 | nodes.of[i]);
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    std::vector<u32> first(nodes.count() + 1);
    for (const u64 edge : edges) ++first[(edge >> 32) + 1];
    for (u32 n = 0; n < nodes.count(); ++n) first[n + 1] += first[n];

    enum : u8 { kNew, kVisiting, kDone };
    std::vector<u8> is(nodes.count(), kNew);
    std::vector<std::pair<u32, u32>> path;  // a node, and the edge that is to be followed next (a call within a call, in vanilla)
    for (u32 from = 0; from < nodes.count(); ++from) {
        if (is[from] != kNew) continue;
        is[from] = kVisiting, path.emplace_back(from, first[from]);
        while (!path.empty()) {
            auto& [node, edge] = path.back();
            if (edge == first[node + 1]) {
                is[node] = kDone;
                if (out) out->push_back(node);
                path.pop_back();
                continue;
            }
            const u32 next = static_cast<u32>(edges[edge++]);
            if (is[next] == kVisiting) return false;
            if (is[next] == kNew) is[next] = kVisiting, path.emplace_back(next, first[next]);
        }
    }
    return true;
}

// A biome's name, the jar's or a pack's.
std::string named(u32 biome) {
    const std::span<const std::string_view> names = proto::reg::registries[proto::reg::worldgen_biome::kRegistry].all();
    if (biome < names.size() && !names[biome].empty()) return std::string(names[biome]);
    // (One of the jar's that a pack's filter has taken has no name there any more: it is what is missed.)
    if (biome < proto::reg::worldgen_biome::kCount) return std::string(proto::reg::worldgen_biome::kNames[biome]);
    return "biome " + std::to_string(biome);
}

// "tryReducingError": which biomes it takes for the circle. One after the other is left out, for good where there is a circle
// without it. (Vanilla goes through what is left again until it is no less. It is not: what had to stay among more has to among
// fewer.)
std::string involved(const Nodes& nodes, std::span<const u16> biomes) {
    if (nodes.of.size() * u64{biomes.size()} > kMostNaming) return "";
    std::vector<u8> without(biomes.size());
    for (usize b = 0; b < biomes.size(); ++b) {
        without[b] = true;
        without[b] = !sorted(nodes, without, nullptr);
    }
    std::string out;
    for (usize b = 0; b < biomes.size(); ++b)
        if (!without[b]) out += (out.empty() ? "" : ", ") + named(biomes[b]);
    return out;
}

// fn(list) of each placed feature of a biome that bone meal grows something of, until one says that it is the last.
template <class F>
void each_meal(u32 biome, F&& fn) {
    const auto meals = ft::kPlacedMeal;
    for (u32 step = 0; step < steps_of(biome); ++step)
        for (const u16 placed : features_of(biome, step))
            if (placed < meals.size() && UNLIKELY(meals[placed].count != 0) && fn(meals[placed])) return;
}

}  // namespace

u32 bone_meal_features(u32 biome) {
    u32 out = 0;
    each_meal(biome, [&](const ft::MealList& list) { return out += list.count, false; });
    return out;
}

u16 bone_meal_feature(u32 biome, u32 n) {
    u16 out = 0;
    each_meal(biome, [&](const ft::MealList& list) {
        if (n >= list.count) return n -= list.count, false;
        return out = ft::kMealFeatures[list.first + n], true;
    });
    return out;
}

bool FeatureOrder::make(std::span<const u16> biomes, std::string& why) { return make(biomes, Brings{}, why); }

bool FeatureOrder::make(std::span<const u16> biomes, const Brings& brings, std::string& why) {
    *this = {};
    usize named = 0;
    for (const u16 biome : biomes)
        for (u32 step = 0; step < brings.steps(biome); ++step) named += brings.features(biome, step).size();
    if (named > kMostNamed) {
        why = "Too many features in too many biomes: " + std::to_string(named);
        return false;
    }
    const Nodes nodes = nodes_of(biomes, brings);
    std::vector<u32> order;
    order.reserve(nodes.count());
    if (!sorted(nodes, std::vector<u8>(biomes.size()), &order)) {
        const std::string whose = involved(nodes, biomes);
        why = "Feature order cycle found" + (whose.empty() ? "" : ", involved sources: [" + whose + "]");
        return false;
    }

    // "Collections.reverse(sortedFeatures)", and of that what is of a step, step by step.
    std::reverse(order.begin(), order.end());
    std::vector<u32> count(nodes.steps + 1);
    for (const u32 node : order) ++count[nodes.step[node] + 1];
    std::vector<u32> first(nodes.steps + 1), word(nodes.steps + 1);
    for (u32 step = 0; step < nodes.steps; ++step) {
        first[step + 1] = first[step] + count[step + 1];
        word[step + 1] = word[step] + (count[step + 1] + 63) / 64;
    }
    const u32 all = std::size(ft::kBiomeSteps), stride = word[nodes.steps];
    if (stride && all > kMostWords / 2 / stride) {
        why = "Too many features in too many biomes: " + std::to_string(order.size()) + " and " + std::to_string(all);
        return false;
    }
    std::vector<u16> placed(order.size());
    std::vector<u32> next(first.begin(), first.end());
    // Where each stands, those that say the same side by side: a place among the words of a biome. (A row that has none in the
    // table - whoever made it has not said - is the same as nothing else.)
    const auto same = ft::kPlacedSame;
    const auto as = [&](u16 row) { return row < same.size() ? same[row] : row; };
    struct Stands {
        u16 same, placed;
        u32 step, bit;
        auto operator<=>(const Stands&) const = default;
    };
    std::vector<Stands> stands;
    stands.reserve(order.size());
    for (const u32 node : order) {
        const u32 step = nodes.step[node], at = next[step]++;
        placed[at] = nodes.placed[node];
        stands.push_back({as(placed[at]), placed[at], step, word[step] * 64 + (at - first[step])});
    }
    std::sort(stands.begin(), stands.end());

    // (Of every biome there is, those too that are of no place of this generator's.)
    std::vector<u64> bits(usize{all} * 2 * stride);
    for (u32 biome = 0; biome < all; ++biome) {
        u64* const of = bits.data() + usize{biome} * 2 * stride;
        for (u32 step = 0; step < brings.steps(biome); ++step)
            for (const u16 row : brings.features(biome, step))
                for (auto it = std::lower_bound(stands.begin(), stands.end(), Stands{as(row), 0, 0, 0});
                     it != stands.end() && it->same == as(row); ++it) {
                    of[stride + (it->bit >> 6)] |= u64{1} << (it->bit & 63);
                    if (it->step == step && it->placed == row) of[it->bit >> 6] |= u64{1} << (it->bit & 63);
                }
    }
    first_ = std::move(first), placed_ = std::move(placed), word_ = std::move(word), bits_ = std::move(bits), stride_ = stride;
    return true;
}

std::shared_ptr<const FeatureOrder> make_feature_order(const wg::Preset& preset) {
    auto out = std::make_shared<FeatureOrder>();
    // (That there is an order was asked as the server started.)
    if (std::string why; !out->make(possible_biomes(preset), why)) LOG_ERROR("No feature is placed: %s", why.c_str());
    return out;
}

std::shared_ptr<const FeatureOrder> make_flat_order(u16 biome, std::span<const u16> lakes, bool grows) {
    constexpr u32 kLakes = 1, kUndergroundStructures = 3, kSurfaceStructures = 4;  // GenerationStep.Decoration
    Brings its;
    its.biome = biome;
    const auto add = [&](u32 step, u16 placed) {
        if (its.own.size() <= step) its.own.resize(step + 1);
        its.own[step].push_back(placed);
    };
    for (const u16 lake : lakes) add(kLakes, lake);
    for (u32 step = 0; grows && step < steps_of(biome); ++step) {
        if (step == kUndergroundStructures || step == kSurfaceStructures || (step == kLakes && !lakes.empty())) continue;
        for (const u16 placed : features_of(biome, step)) add(step, placed);
    }
    auto out = std::make_shared<FeatureOrder>();
    if (std::string why; !out->make({&biome, 1}, its, why)) LOG_ERROR("No feature is placed: %s", why.c_str());
    return out;
}

bool biomes_are_whole(std::string& why, std::span<const u8> leaves_out) {
    namespace biome = proto::reg::worldgen_biome;
    FeatureOrder order;
    for (usize i = 0; i < wg::kPresets.size(); ++i) {
        const wg::Preset& preset = wg::kPresets[i];
        // (No pack's fault: who made this row has said which biomes there are, or in which order, and not both. A world of it
        // would place nothing, and say nothing of it.)
        u32 biomes = 0;
        preset.biomes.each([&](u32) { ++biomes; });
        if (UNLIKELY(biomes != preset.biome_count)) {
            why = "A generator (" + std::string(preset.dimension) + ") has " + std::to_string(biomes) + " biomes, and " +
                  std::to_string(preset.biome_count) + " in their order: that is a mistake in this server";
            return false;
        }
        for (const u16 b : possible_biomes(preset))
            if (UNLIKELY(!biome::has(b))) {
                why = "Unbound values in registry ResourceKey[minecraft:root / minecraft:worldgen/biome]: [" + named(b) + "]";
                return false;
            }
        const u8 less = i < leaves_out.size() ? leaves_out[i] : u8{0};
        if (!(less & kNoFeatures) && !order.make(possible_biomes(preset), why)) return false;
        if (less & kNoCarvers) continue;
        // (What a chunk takes but for these was reckoned as the preset was made.)
        constexpr u64 kMostKept = Costs::kMostHeld * sizeof(float);
        for (const u16 b : possible_biomes(preset)) {
            const CarverArea::Digging its = CarverArea::digging(b, preset);
            if (LIKELY(preset.reckoned + its.nanoseconds <= Budget::kMostOfAChunk && its.bytes <= kMostKept)) continue;
            why = "What the carvers of " + named(b) + " dig may take " + in_ms(its.nanoseconds) + " of a chunk and " +
                  std::to_string(its.bytes >> 20) + " MiB, and a server has " + in_ms(Budget::kMostOfAChunk - preset.reckoned) +
                  " and " + std::to_string(kMostKept >> 20) + " MiB for them";
            return false;
        }
    }
    return true;
}

}  // namespace worldgen
