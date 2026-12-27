// SPDX-License-Identifier: GPL-3.0-or-later
// The tables of worldgen_features.hpp while they are made longer: what FeatureRows (feature_rows.hpp) has, for the files that
// make its rows. A table that features come to have is entered here, or nothing of a pack's is ever in it.
#pragma once

#include <array>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "server/packs/read/feature_rows.hpp"

namespace server::packs {

// (kFixedPositions is one more: a table of arrays.)
#define FEATURE_TABLES(X)                       \
    X(ints, kInts)                              \
    X(int_entries, kIntEntries)                 \
    X(heights, kHeights)                        \
    X(height_entries, kHeightEntries)           \
    X(floats, kFloats)                          \
    X(predicates, kPredicates)                  \
    X(predicate_lists, kPredicateLists)         \
    X(predicate_biomes, kPredicateBiomes)       \
    X(doubles, kDoubles)                        \
    X(modifiers, kModifiers)                    \
    X(features, kFeatures)                      \
    X(chances, kChances)                        \
    X(placed_lists, kPlacedLists)               \
    X(weighted, kWeighted)                      \
    X(rules, kRules)                            \
    X(rule_lists, kRuleLists)                   \
    X(ore_targets, kOreTargets)                 \
    X(ores, kOres)                              \
    X(providers, kProviders)                    \
    X(provider_entries, kProviderEntries)       \
    X(provider_states, kProviderStates)         \
    X(provider_rules, kProviderRules)           \
    X(provider_layers, kProviderLayers)         \
    X(noise_providers, kNoiseProviders)         \
    X(rotations, kRotations)                    \
    X(int_states, kIntStates)                   \
    X(survive, kSurvive)                        \
    X(column_layers, kColumnLayers)             \
    X(columns, kColumns)                        \
    X(bamboos, kBamboos)                        \
    X(mushrooms, kMushrooms)                    \
    X(fungi, kFungi)                            \
    X(disks, kDisks)                            \
    X(magmas, kMagmas)                          \
    X(springs, kSprings)                        \
    X(lakes, kLakes)                            \
    X(deltas, kDeltas)                          \
    X(neighbor_spreads, kNeighborSpreads)       \
    X(pillars, kPillars)                        \
    X(patchy_squares, kPatchySquares)           \
    X(column_clusters, kColumnClusters)         \
    X(trunks, kTrunks)                          \
    X(foliages, kFoliages)                      \
    X(tree_sizes, kTreeSizes)                   \
    X(roots, kRoots)                            \
    X(tree_decorators, kTreeDecorators)         \
    X(trees, kTrees)                            \
    X(fallen_trees, kFallenTrees)               \
    X(patches, kPatches)                        \
    X(root_systems, kRootSystems)               \
    X(speleothems, kSpeleothems)                \
    X(speleothem_clusters, kSpeleothemClusters) \
    X(large_dripstones, kLargeDripstones)       \
    X(geodes, kGeodes)                          \
    X(multifaces, kMultifaces)                  \
    X(sculk_patches, kSculkPatches)             \
    X(template_entries, kTemplateEntries)       \
    X(template_rotations, kTemplateRotations)   \
    X(template_features, kTemplateFeatures)     \
    X(fossil_templates, kFossilTemplates)       \
    X(fossils, kFossils)                        \
    X(spikes, kSpikes)                          \
    X(placed, kPlaced)                          \
    X(placed_names, kPlacedNames)               \
    X(named, kNamedFeatures)                    \
    X(sets, kStateSets)

template <class T>
T row_of_table(const base::Rows<T>&);

struct FeatureRows::Tables {
    Tables();
#define MEMBER(member, table) std::vector<decltype(row_of_table(ft::table))> member;
    FEATURE_TABLES(MEMBER)
#undef MEMBER
    std::vector<std::array<i32, 3>> positions;

    // ---- how to come by them
    std::map<std::array<u32, 6>, u16> int_of;
    std::map<std::array<i32, 4>, u16> predicate_of;
    std::unordered_map<u16, u16> simple_of;
    u16 by_rule = 0;  // of kSurvive: SurviveOp::kByRule
    u16 nothing = 0;  // of kFeatures: what places nothing
    // How many placed features lie one within another below each row of the two; and of the feature that is being read, so far.
    std::vector<u8> depth_of_feature, depth_of_placed;
    u8 deepest = 0;
};

inline constexpr usize kMostRows = 0xFFFF;  // (what a row has of another is sixteen bits, for most)

template <class T>
u16 FeatureRows::add(Record& in, std::vector<T>& table, const T& row, std::string_view what) {
    return static_cast<u16>(run<T>(in, table, std::span<const T>(&row, 1), what));
}
template <class T>
u32 FeatureRows::run(Record& in, std::vector<T>& table, std::span<const T> rows, std::string_view what) {
    if (!in.good()) return 0;
    if (table.size() + rows.size() > kMostRows)
        return none(in, "There are more " + std::string(what) + " than there is room for");
    if (!r_.files.may().keep(rows.size_bytes())) return none(in, "there is more of it than is kept");
    const u32 first = static_cast<u32>(table.size());
    table.insert(table.end(), rows.begin(), rows.end());
    return first;
}

}  // namespace server::packs
