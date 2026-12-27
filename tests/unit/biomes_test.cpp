// SPDX-License-Identifier: GPL-3.0-or-later
// What a biome is to world generation (src/worldgen/biomes.hpp): the order its features are placed in, held to what vanilla made
// of the jar's biomes, and to what FeatureSorter makes of lists that no jar has.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "base/live.hpp"
#include "proto/registries.hpp"
#include "worldgen/biomes.hpp"
#include "worldgen/generation.hpp"

namespace worldgen {
namespace {

namespace wg = proto::gen::worldgen;
namespace ft = wg::feature;
namespace biome = proto::reg::worldgen_biome;

using Steps = std::vector<std::vector<u16>>;

// The biomes 0, 1, 2... as they are given, in the place of all there are.
class OfBiomes {
  public:
    explicit OfBiomes(const std::vector<Steps>& biomes) {
        std::vector<ft::BiomeSteps> of;
        std::vector<ft::StepList> lists;
        std::vector<u16> rows;
        for (const Steps& steps : biomes) {
            of.push_back({static_cast<u32>(lists.size()), static_cast<u16>(steps.size())});
            for (const std::vector<u16>& step : steps) {
                lists.push_back({static_cast<u32>(rows.size()), static_cast<u16>(step.size())});
                rows.insert(rows.end(), step.begin(), step.end());
            }
            all_.push_back(static_cast<u16>(all_.size()));
        }
        rows_.take(ft::kBiomeSteps, std::move(of));
        rows_.take(ft::kStepLists, std::move(lists));
        rows_.take(ft::kStepRows, std::move(rows));
        tables_.apply(rows_.patches());
    }
    std::string sort(FeatureOrder& order) const { return sort(order, all_); }
    static std::string sort(FeatureOrder& order, std::span<const u16> biomes) {
        std::string why;
        return order.make(biomes, why) ? "" : why;
    }

  private:
    std::vector<u16> all_;
    base::LiveRows rows_;
    base::LiveTables tables_;
};

Steps steps_in(const FeatureOrder& order) {
    Steps out(order.steps());
    for (u32 step = 0; step < order.steps(); ++step)
        for (u32 index = 0; index < order.count(step); ++index) out[step].push_back(order.placed(step, index));
    return out;
}

std::vector<u32> places(base::BitView of) {
    std::vector<u32> out;
    of.each([&](u32 n) { out.push_back(n); });
    return out;
}

}  // namespace

// The oracle: of the biomes of the three presets what vanilla told the extractor it had made of them.
TEST(Biomes, TheJarsFeaturesAreInVanillasOrder) {
    u32 compared = 0;
    for (u32 p = 0; p < std::size(wg::kPresets); ++p) {
        FeatureOrder order;
        std::string why;
        const std::span<const u16> biomes = possible_biomes(wg::kPresets[p]);
        ASSERT_TRUE(order.make(biomes, why)) << why;
        base::Bits all;
        for (const u16 b : biomes) all.set(b);
        EXPECT_TRUE(base::BitView(all) == wg::kPresets[p].biomes);
        const u16* const first = ft::kSortedFirst[p];
        for (u32 step = 0; step < ft::kSteps; ++step) {
            const u32 count = step < order.steps() ? order.count(step) : 0;
            ASSERT_EQ(count, first[step + 1] - first[step]) << wg::kPresets[p].name << ", " << ft::kStepNames[step];
            for (u32 index = 0; index < count; ++index, ++compared)
                ASSERT_EQ(order.placed(step, index), ft::kSortedPlaced[first[step] + index])
                    << wg::kPresets[p].name << ", " << ft::kStepNames[step] << ", " << index << ": "
                    << ft::kPlacedNames[order.placed(step, index)];
            for (const u16 b : biomes) {
                if (step >= order.steps()) {
                    EXPECT_FALSE(ft::kSortedOf[b][step].any());
                    continue;
                }
                EXPECT_TRUE(order.of(b, step) == ft::kSortedOf[b][step]) << biome::kNames[b] << ", " << ft::kStepNames[step];
                for (u32 index = 0; index < count; ++index)
                    ASSERT_EQ(order.has(b, step, index), ft::kSortedOf[b][step].has(index)) << biome::kNames[b];
            }
        }
    }
    EXPECT_EQ(compared, std::size(ft::kSortedPlaced));
    std::string why;
    EXPECT_TRUE(biomes_are_whole(why)) << why;
}

// Every placed feature of the registry has one row, by its number, and every carver.
TEST(Biomes, AnEntryOfARegistryHasItsRow) {
    std::vector<bool> taken(std::size(ft::kPlaced));
    for (const u16 row : ft::kPlacedOf) {
        ASSERT_LT(row, std::size(ft::kPlaced));
        EXPECT_FALSE(ft::kPlacedNames[row].empty());
        EXPECT_FALSE(taken[row]) << ft::kPlacedNames[row];
        taken[row] = true;
    }
    for (u32 row = 0; row < std::size(ft::kPlaced); ++row) EXPECT_EQ(taken[row], !ft::kPlacedNames[row].empty()) << row;
    ASSERT_EQ(std::size(wg::kBiomeCarvers), +biome::kCount);
    // (Which it is of all the biomes of a preset that have the same: nobody asks then in which of them a chunk lies.)
    for (const wg::Preset& preset : wg::kPresets)
        for (const u16 b : possible_biomes(preset)) {
            const std::span<const u16> its = carvers_of(b), first = carvers_of(possible_biomes(preset)[0]);
            EXPECT_TRUE(std::ranges::equal(its, first)) << biome::kNames[b];
        }
}

// getBoneMealFeatures: of the jar's biomes what the generator found by going through their files.
TEST(Biomes, BoneMealGrowsWhatTheBiomePlaces) {
    u32 all = 0;
    for (u32 b = 0; b < biome::kCount; ++b) {
        const ft::MealList& list = ft::kBiomeMeal[b];
        ASSERT_EQ(bone_meal_features(b), list.count) << biome::kNames[b];
        for (u32 n = 0; n < list.count; ++n, ++all)
            EXPECT_EQ(bone_meal_feature(b, n), ft::kMealFeatures[list.first + n]) << biome::kNames[b];
    }
    EXPECT_GT(all, 40u);
}

// What stands before another in one biome stands before it in all; where nothing says which, the one that was met first does: the
// comparator is "step, then featureIndex", and the depth-first search goes through both the nodes and what follows each by that.
TEST(Biomes, WhoseBiomeComesFirstDecidesWhereThereIsAChoice) {
    FeatureOrder order;
    {
        const OfBiomes of({{{5, 7}}, {{9, 7}}, {{3}}});
        ASSERT_EQ(of.sort(order), "");
        // (5, 7, 9, 3 are met in that order. From 5: 7 is done with, then 5; then 9; then 3 - and all that the other way round.)
        EXPECT_EQ(steps_in(order), (Steps{{3, 9, 5, 7}}));
        EXPECT_EQ(places(order.of(0, 0)), (std::vector<u32>{2, 3}));
        EXPECT_EQ(places(order.of(1, 0)), (std::vector<u32>{1, 3}));
        const std::array<u16, 3> other_way{2, 1, 0};
        ASSERT_EQ(OfBiomes::sort(order, other_way), "");
        EXPECT_EQ(steps_in(order), (Steps{{5, 9, 7, 3}}));
        const std::array<u16, 1> one{1};
        ASSERT_EQ(OfBiomes::sort(order, one), "");
        EXPECT_EQ(steps_in(order), (Steps{{9, 7}}));
        EXPECT_FALSE(order.of(2, 0).any());
        EXPECT_TRUE(order.has(0, 0, 1));  // (a biome that is none of the generator's, and has 7 all the same)
        EXPECT_FALSE(order.has(0, 0, 0));
    }
    // A number of steps is the longest list's, and one may be empty.
    const OfBiomes of({{{}, {4}}, {}, {{2}, {}, {}, {8}}});
    ASSERT_EQ(of.sort(order), "");
    EXPECT_EQ(steps_in(order), (Steps{{2}, {4}, {}, {8}}));
    EXPECT_FALSE(order.of(1, 0).any());
}

// More of them than a word has bits, in a step that is not the first.
TEST(Biomes, AStepMayHaveMoreFeaturesThanAWordHasBits) {
    std::vector<u16> many, few;
    for (u16 i = 0; i < 200; ++i) (i % 3 ? many : few).push_back(i);
    const OfBiomes of({{{250, 251}, many, {250}}, {{251}, few}});
    FeatureOrder order;
    ASSERT_EQ(of.sort(order), "");
    ASSERT_EQ(order.count(1), 200u);
    u32 seen = 0;
    order.of(0, 1).each([&](u32 index) { seen += order.placed(1, index) % 3 != 0; });
    EXPECT_EQ(seen, many.size());
    for (u32 index = 0; index < 200; ++index) {
        EXPECT_EQ(order.has(0, 1, index), order.placed(1, index) % 3 != 0);
        EXPECT_EQ(order.has(1, 1, index), order.placed(1, index) % 3 == 0);
    }
    ASSERT_EQ(order.count(2), 1u);
    EXPECT_EQ(order.placed(2, 0), 250);
}

// "this.featureSet.get().contains(feature)": of all a biome's steps, and not of the one that is asked in.
TEST(Biomes, ABiomeHasAFeatureInWhicheverStep) {
    const OfBiomes of({{{6}, {}}, {{}, {6}}, {{}, {}}});
    FeatureOrder order;
    ASSERT_EQ(of.sort(order), "");
    EXPECT_EQ(steps_in(order), (Steps{{6}, {6}}));
    EXPECT_FALSE(order.of(1, 0).any());
    EXPECT_FALSE(order.of(0, 1).any());
    for (const u32 step : {0u, 1u}) {
        EXPECT_TRUE(order.has(0, step, 0));
        EXPECT_TRUE(order.has(1, step, 0));
        EXPECT_FALSE(order.has(2, step, 0));
    }
}

// Two entries that say the same are two in the order, each placed where its biome is around; and to a place of either's biome
// they are one: "featureSet.contains(feature)", of records. (The jar has no such pair: nearly all of its placements have a height
// or a predicate, and those are equal to themselves alone.)
TEST(Biomes, TwoThatSayTheSameAreOneToABiome) {
    for (u16 row = 0; row < ft::kPlacedSame.size(); ++row) EXPECT_EQ(ft::kPlacedSame[row], row) << ft::kPlacedNames[row];
    constexpr u16 one = 2, other = 5;
    std::vector<u16> same(std::begin(ft::kPlacedSame), std::end(ft::kPlacedSame));
    same[other] = one;
    base::LiveRows rows;
    rows.take(ft::kPlacedSame, std::move(same));
    base::LiveTables tables;
    tables.apply(rows.patches());
    const OfBiomes of({{{one, 1}}, {{other}}, {{1}}});
    FeatureOrder order;
    ASSERT_EQ(of.sort(order), "");
    ASSERT_EQ(order.count(0), 3u);
    for (u32 index = 0; index < 3; ++index) {
        const u16 placed = order.placed(0, index);
        EXPECT_EQ(order.of(0, 0).has(index), placed == one || placed == 1);
        EXPECT_EQ(order.of(1, 0).has(index), placed == other);
        EXPECT_EQ(order.has(0, 0, index), true);
        EXPECT_EQ(order.has(1, 0, index), placed != 1);
        EXPECT_EQ(order.has(2, 0, index), placed == 1);
    }
}

// Two biomes that say it the other way round: vanilla does not start, and says which - those without which there would be no
// circle, the last of the list where one of several would do.
TEST(Biomes, ACircleIsNamedByItsBiomes) {
    FeatureOrder order;
    const std::string plain = "Feature order cycle found, involved sources: ";
    const auto named = [&](std::vector<u32> of) {
        std::string out;
        for (const u32 b : of) out += (out.empty() ? "" : ", ") + std::string(biome::kNames[b]);
        return plain + "[" + out + "]";
    };
    EXPECT_EQ(OfBiomes({{{1, 2}}, {{4}}, {{2, 1}}}).sort(order), named({0, 2}));
    EXPECT_EQ(order.steps(), 0u);
    EXPECT_EQ(OfBiomes({{{1, 2}}, {{1, 2}}, {{2, 1}}, {{2, 1}}}).sort(order), named({1, 3}));
    EXPECT_EQ(OfBiomes({{{1, 2}}, {{2, 3}}, {{5, 6}}, {{3, 1}}}).sort(order), named({0, 1, 3}));
    // One that names a feature twice in a step is a circle by itself; in two steps it is not.
    EXPECT_EQ(OfBiomes({{{4}}, {{1, 1}}}).sort(order), named({1}));
    EXPECT_EQ(OfBiomes({{{4}}, {{1, 3, 1}}}).sort(order), named({1}));
    EXPECT_EQ(OfBiomes({{{1}, {1}}}).sort(order), "");
    // A step comes behind all of the one before it: that is no circle either, whichever way round the features are.
    EXPECT_EQ(OfBiomes({{{1}, {2}}, {{2}, {1}}}).sort(order), "");
}

// A chain as long as somebody likes is no call within a call.
TEST(Biomes, AChainMayBeLong) {
    std::vector<u16> all(ft::kPlaced.size());
    for (usize i = 0; i < all.size(); ++i) all[i] = static_cast<u16>(i);
    Steps steps(200, all);
    FeatureOrder order;
    ASSERT_EQ(OfBiomes({steps}).sort(order), "");
    ASSERT_EQ(order.steps(), 200u);
    for (u32 step = 0; step < 200; ++step)
        for (u32 index = 0; index < all.size(); ++index) ASSERT_EQ(order.placed(step, index), all[index]);
}

}  // namespace worldgen
