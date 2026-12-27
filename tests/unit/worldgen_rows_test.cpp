// SPDX-License-Identifier: GPL-3.0-or-later
// World generation by tables that have grown (docs/conventions/world-generation.md, "What can grow"): rows as a data pack's would
// stand in the place of the program's, made here by hand of the program's own. What they say is the same in other numbers -
// numbers beyond all that the jar's data reaches -, and so the chunks have to be the same as well.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <thread>
#include <vector>

#include "base/bits.hpp"
#include "base/live.hpp"
#include "base/workers.hpp"
#include "world/gen_chunk.hpp"
#include "world/gen_pipeline.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/names.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_WORLDGEN_CLIMATE_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {
namespace {

namespace wg = proto::gen::worldgen;
namespace st = wg::structure;
namespace ft = wg::feature;
namespace biome = proto::reg::worldgen_biome;

constexpr i64 kSeed = 20261123;

struct At {
    i32 x, z;
    auto operator<=>(const At&) const = default;
};
using Chunks = std::map<At, std::unique_ptr<world::GenChunk>>;

// `side` x `side` chunks from (x, z) on, as a world gets them.
Chunks made_by(NoiseGenerator& generator, At from, i32 side) {
    Chunks made;
    base::Workers workers(2);
    world::GenPipeline pipeline(
        workers, generator, [](void* to, i32 x, i32 z, world::GenChunk* g) { (*static_cast<Chunks*>(to))[{x, z}].reset(g); },
        &made);
    u64 seq = 0;
    for (i32 z = 0; z < side; ++z)
        for (i32 x = 0; x < side; ++x) pipeline.request(from.x + x, from.z + z, seq++);
    while (pipeline.waiting() != 0) {
        workers.kick();
        if (workers.poll() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    pipeline.stop();
    workers.drain();
    return made;
}

// Two chunks have the same blocks, heights and all that is left to be done; and the same biomes, by what the first one's are
// called in the second.
template <class Named>
void expect_same(const world::GenChunk& a, const world::GenChunk& b, Named&& named) {
    ASSERT_EQ(a.sections_count, b.sections_count);
    for (u32 s = 0; s < a.sections_count; ++s) {
        world::BlockState mine[4096], theirs[4096];
        a.sections[s].unpack(mine);
        b.sections[s].unpack(theirs);
        ASSERT_TRUE(std::equal(std::begin(mine), std::end(mine), std::begin(theirs))) << "section " << s;
        for (u32 cell = s * 64; cell < s * 64 + 64; ++cell) {
            ASSERT_EQ(named(a.cells[cell]), b.cells[cell]) << "cell " << cell;
            ASSERT_TRUE(b.biomes_present.has(b.cells[cell])) << "cell " << cell;
        }
    }
    EXPECT_TRUE(std::equal(&a.height[0][0], &a.height[0][0] + sizeof a.height / sizeof(i16), &b.height[0][0]));
    EXPECT_EQ(a.marks, b.marks);
    EXPECT_EQ(a.block_ticks.size(), b.block_ticks.size());
    EXPECT_EQ(a.fluid_ticks.size(), b.fluid_ticks.size());
    EXPECT_EQ(a.block_entities.size(), b.block_entities.size());
    EXPECT_EQ(a.tags, b.tags);
    EXPECT_EQ(a.entity_count, b.entity_count);
}

template <class T>
std::vector<T> copied(const base::Rows<T>& rows) {
    return {rows.begin(), rows.end()};
}
// ...of a table of arrays.
template <class T, usize N>
std::vector<std::array<T, N>> copied(const base::Rows<T[N]>& rows) {
    std::vector<std::array<T, N>> out(rows.size());
    for (u32 i = 0; i < rows.size(); ++i) std::copy(std::begin(rows[i]), std::end(rows[i]), out[i].begin());
    return out;
}

}  // namespace

// The biomes of the overworld have other numbers: a set of them is four words long, and their rows stand behind a hundred that
// are nobody's. (But those that the code names - the badlands with pillars, the oceans with icebergs - and those of the other
// dimensions.)
TEST(WorldgenRows, BiomesMayHaveNumbersBeyondTwoWords) {
    constexpr u32 kBy = 140;
    constexpr u32 kStay[] = {biome::kErodedBadlands, biome::kFrozenOcean, biome::kDeepFrozenOcean};
    const base::Bits of_the_overworld(wg::kPresets[wg::preset::kOverworld].biomes);
    const auto moved = [&](u32 b) {
        return of_the_overworld.has(b) && std::find(std::begin(kStay), std::end(kStay), b) == std::end(kStay) ? b + kBy : b;
    };
    constexpr At kPlaces[] = {{-459, 309}, {12, -40}, {900, 1500}};  // (the first about a village of the desert)
    std::vector<Chunks> before;
    {
        NoiseGenerator generator(kSeed, ported_structures());
        for (const At& at : kPlaces) before.push_back(made_by(generator, at, 8));
    }

    base::LiveRows rows;
    const auto by_biome = [&](auto& table) {
        auto all = copied(table);
        const auto own = all;
        all.resize(own.size() + kBy);
        for (u32 b = 0; b < own.size(); ++b) all[moved(b)] = own[b];
        rows.take(table, std::move(all));
    };
    const auto set_of = [&](base::BitView was) -> base::BitView {
        base::Bits all;
        was.each([&](u32 b) { all.set(moved(b)); });
        const std::span<const u64> its =
            rows.hold(std::vector<u64>(base::BitView(all).words, base::BitView(all).words + base::BitView(all).count));
        return {its.data(), static_cast<u32>(its.size())};
    };
    by_biome(wg::kBiomeTemperature), by_biome(ft::kBiomeMeal), by_biome(ft::kBiomeSteps), by_biome(wg::kBiomeCarvers);
    auto possible = copied(wg::kPresetBiomes);
    for (u16& b : possible) b = static_cast<u16>(moved(b));
    rows.take(wg::kPresetBiomes, std::move(possible));
    auto climate = copied(wg::kClimate);
    for (wg::ClimateNode& n : climate)
        if (n.children == 0) n.first = static_cast<u16>(moved(n.first));
    rows.take(wg::kClimate, std::move(climate));
    auto conditions = copied(wg::kConditionBiomes);
    for (u16& b : conditions) b = static_cast<u16>(moved(b));
    rows.take(wg::kConditionBiomes, std::move(conditions));
    auto presets = copied(wg::kPresets);
    for (wg::Preset& p : presets) p.biomes = set_of(p.biomes);
    rows.take(wg::kPresets, std::move(presets));
    auto structures = copied(st::kStructures);
    for (st::Structure& s : structures) s.biomes = set_of(s.biomes);
    rows.take(st::kStructures, std::move(structures));
    auto sets = copied(st::kSets);
    for (st::Set& s : sets) s.preferred = set_of(s.preferred);
    rows.take(st::kSets, std::move(sets));
    for (base::Rows<u64>* tag : {&st::kMineshaftBlocking, &st::kMoreFrequentDrowned, &st::kCoralNautilus,
                                 &st::kMonumentSurrounding, &st::kWaterOnMapOutlines}) {
        const base::BitView all = set_of(*tag);
        rows.take(*tag, std::vector<u64>(all.words, all.words + all.count));
    }

    base::LiveTables tables;
    tables.apply(rows.patches());
    NoiseGenerator generator(kSeed, ported_structures());
    ASSERT_GT(generator.world().preset().biomes.count, 2u);
    u32 far = 0;
    for (usize place = 0; place < std::size(kPlaces); ++place) {
        const Chunks after = made_by(generator, kPlaces[place], 8);
        ASSERT_EQ(after.size(), before[place].size());
        for (const auto& [at, chunk] : after) {
            SCOPED_TRACE("chunk " + std::to_string(at.x) + ", " + std::to_string(at.z));
            ASSERT_NO_FATAL_FAILURE(expect_same(*before[place][at], *chunk, moved));
            chunk->biomes_present.each([&](u32 b) { far += b >= 128; });
        }
    }
    EXPECT_GT(far, 0u);
}

// A structure of a number beyond four words, which its set draws from among forty: a village of the desert that is another's, and
// stands where the jar's own does, with the same people in it.
TEST(WorldgenRows, AStructureMayHaveANumberBeyondAWord) {
    constexpr At kVillage{-460, 308};
    constexpr u32 kNumber = 200;
    const u32 own = find_structure("village_desert");
    ASSERT_NE(own, ~0u);
    Chunks before;
    {
        base::Bits one;
        one.set(own);
        NoiseGenerator generator(kSeed, one);
        before = made_by(generator, kVillage, 10);
    }

    base::LiveRows rows;
    auto structures = copied(st::kStructures);
    st::Structure nothing = structures[own];
    nothing.name = "x:nothing", nothing.ported = false, nothing.biomes = {};
    st::Structure village = structures[own];
    village.name = "x:village";
    structures.resize(kNumber, nothing);
    structures.push_back(village);
    rows.take(st::kStructures, std::move(structures));
    auto boxes = copied(st::kSpawnBoxes);
    boxes.resize(kNumber, 0);
    boxes.push_back(st::kAskedPieces);
    rows.take(st::kSpawnBoxes, std::move(boxes));
    // ...placed behind the others of its step,
    auto first = copied(st::kStepFirst);
    auto in_step = copied(st::kStepStructures);
    in_step.insert(in_step.begin() + first[village.step + 1u], static_cast<u16>(kNumber));
    for (usize step = village.step + 1u; step < first.size(); ++step) ++first[step];
    rows.take(st::kStepFirst, std::move(first)), rows.take(st::kStepStructures, std::move(in_step));
    // ...and one of forty that its set draws from, of which no other starts anywhere.
    auto entries = copied(st::kEntries);
    auto sets = copied(st::kSets);
    for (st::Set& s : sets) {
        if (!is_named(s.name, "villages")) continue;
        s.first = static_cast<u16>(entries.size()), s.entries = 40;
        for (u32 i = 0; i < 39; ++i) entries.push_back({static_cast<u16>(100 + i), 3});
        entries.push_back({static_cast<u16>(kNumber), 1});
    }
    rows.take(st::kEntries, std::move(entries)), rows.take(st::kSets, std::move(sets));

    base::LiveTables tables;
    tables.apply(rows.patches());
    EXPECT_EQ(find_structure("x:village"), kNumber);
    EXPECT_EQ(find_structure("village"), ~0u);  // (minecraft's, of which there is none)
    ASSERT_TRUE(ported_structures().has(kNumber));
    EXPECT_FALSE(ported_structures().has(kNumber - 1));
    base::Bits one;
    one.set(kNumber);
    NoiseGenerator generator(kSeed, one);
    const Chunks after = made_by(generator, kVillage, 10);
    u32 people = 0, held = 0;
    for (const auto& [at, chunk] : after) {
        SCOPED_TRACE("chunk " + std::to_string(at.x) + ", " + std::to_string(at.z));
        ASSERT_NO_FATAL_FAILURE(expect_same(*before[at], *chunk, [](u32 b) { return b; }));
        EXPECT_EQ(before[at]->entities, chunk->entities);
        people += chunk->entity_count;
        held += static_cast<u32>(chunk->structure_boxes.size());
        for (const world::StructureBox& box : chunk->structure_boxes) {
            EXPECT_EQ(box.structure(), kNumber);
            EXPECT_FALSE(box.whole());
        }
        EXPECT_TRUE(before[at]->structure_boxes.empty());
    }
    EXPECT_GT(people, 0u);
    EXPECT_GT(held, 0u);

    // `/locate` finds it by the same number.
    Search search;
    search.wanted.push_back(static_cast<u16>(kNumber));
    search.x = kVillage.x * 16, search.z = kVillage.z * 16;
    while (!search.done) generator.locate(search);
    ASSERT_TRUE(search.found);
    EXPECT_EQ(search.structure, kNumber);
}

}  // namespace worldgen
