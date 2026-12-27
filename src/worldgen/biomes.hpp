// SPDX-License-Identifier: GPL-3.0-or-later
// What a biome is to world generation: its rows, by its number in minecraft:worldgen/biome - the jar's by
// tools/mcgen, with a data pack all of them by server/packs/read/biomes.cpp -, and the order in which a generator places what
// its biomes bring.
//
//   Biome.ClimateSettings                  wg::kBiomeTemperature[biome]
//   BiomeGenerationSettings.features       features_of(biome, step): placed features, as rows of ft::kPlaced
//   BiomeGenerationSettings.getCarvers     carvers_of(biome): rows of wg::kCarvers
//   BiomeGenerationSettings.getBoneMealFeatures   bone_meal_features(biome): rows of ft::kFeatures
//   BiomeGenerationSettings.hasFeature     FeatureOrder::has
//   FeatureSorter.buildFeaturesPerStep     FeatureOrder
//
// (What the game asks of a biome - what spawns there, its attributes - is in the game's tables: docs/conventions/spawning.md.)
//
// **A placed feature is its row of ft::kPlaced**, here and wherever one names another. A row is one of vanilla's objects: an
// entry of the registry minecraft:worldgen/placed_feature has one, whoever names it (ft::kPlacedOf, by the entry's number), and
// one that is written out where it stands has a row of its own each time. **Two that say the same are two to a FeatureSorter**
// (Reference2IntOpenHashMap), and each is placed; **and they are one to hasFeature**, which looks into a set of records: at the
// border of two biomes that have one each vanilla places both in both. ft::kPlacedSame says which are the same.
#pragma once

#include <span>
#include <string>
#include <vector>

#include "base/bits.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_WORLDGEN_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace worldgen {

// How many steps of features a biome's file has: any number, more than there are GenerationStep.Decoration or fewer.
inline u32 steps_of(u32 biome) { return proto::gen::worldgen::feature::kBiomeSteps[biome].steps; }
// Those of one step, in the order of the file; none of a step beyond its last.
inline std::span<const u16> features_of(u32 biome, u32 step) {
    namespace ft = proto::gen::worldgen::feature;
    const ft::BiomeSteps& its = ft::kBiomeSteps[biome];
    if (step >= its.steps) return {};
    const ft::StepList& list = ft::kStepLists[its.first + step];
    return {ft::kStepRows.data() + list.first, list.count};
}
// In the order in which a chunk runs them; each is seeded by its place among them.
inline std::span<const u16> carvers_of(u32 biome) {
    const proto::gen::worldgen::BiomeCarvers& its = proto::gen::worldgen::kBiomeCarvers[biome];
    return {proto::gen::worldgen::kBiomeCarverRows.data() + its.first, its.count};
}
// What bone meal may grow there, in the order in which the biome places it - one that several of its placed features have is
// there as often: how many, and which one is the n-th.
u32 bone_meal_features(u32 biome);
u16 bone_meal_feature(u32 biome, u32 n);
// BiomeSource.possibleBiomes of a preset, each once, in the order of that set.
inline std::span<const u16> possible_biomes(const proto::gen::worldgen::Preset& preset) {
    return {proto::gen::worldgen::kPresetBiomes.data() + preset.first_biome, preset.biome_count};
}

// The features of all the biomes a generator has, in one order: an order a step, in which what a biome names before another
// stands before it, whichever biome that is. A feature's place among those of its step is the index its random source is seeded
// with. Where two biomes name two features the other way round there is no such order, and vanilla does not start.
//
// It is a generator's (Generation::features), and made of the rows that hold when that is made.
class FeatureOrder {
  public:
    // Of these biomes, which are each there once: whose come first decides where there is a choice. False, with `why`, in
    // vanilla's words and the biomes by their names: there is none, and the order is one of nothing.
    bool make(std::span<const u16> biomes, std::string& why);
    // ...where one of them does not bring all that it names (make_flat_order).
    struct Brings;
    bool make(std::span<const u16> biomes, const Brings& brings, std::string& why);

    // The longest list of steps that a biome has.
    u32 steps() const { return static_cast<u32>(first_.size()) - 1; }
    u32 count(u32 step) const { return first_[step + 1] - first_[step]; }
    // The feature at a place of a step: a row of kPlaced. And its number among those of all steps.
    u16 placed(u32 step, u32 index) const { return placed_[first_[step] + index]; }
    u32 slot(u32 step, u32 index) const { return first_[step] + index; }
    std::span<const u16> slots() const { return placed_; }  // (all of them, by that)
    // Those of a step that a biome has in that step, as places in it: what a decoration goes through where the biome is around.
    base::BitView of(u32 biome, u32 step) const {
        return {bits_.data() + usize{biome} * 2 * stride_ + word_[step], word_[step + 1] - word_[step]};
    }
    // hasFeature: whether a biome has the feature of that place at all, or one that says the same, in whichever step. (Any biome
    // there is: what stands at a place may be none of the generator's.)
    bool has(u32 biome, u32 step, u32 index) const {
        return bits_[(usize{biome} * 2 + 1) * stride_ + word_[step] + (index >> 6)] >> (index & 63) & 1;
    }

  private:
    std::vector<u32> first_{0};  // of each step, in placed_; and where the last one ends
    std::vector<u16> placed_;
    std::vector<u32> word_{0};  // where a step begins in a biome's words
    u32 stride_ = 0;            // so many words: of(), and as many again: has()
    std::vector<u64> bits_;
};

// Whether every biome that a preset's source names is there - a data pack may have taken one of the jar's away -, they can be
// sorted (ChunkGenerator.validate), and their carvers have an end. False, with `why`. Asked once as the server starts, when all
// the rows that packs bring stand in their places: where it is not so the start is refused. `leaves_out`: by a preset's number,
// of a world that no noise makes: nothing digs there (kNoCarvers), and it may be that nothing of its biome grows (kNoFeatures).
enum LeavesOut : u8 { kNoCarvers = 1, kNoFeatures = 2 };
bool biomes_are_whole(std::string& why, std::span<const u8> leaves_out = {});

}  // namespace worldgen
