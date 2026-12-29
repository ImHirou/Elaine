// SPDX-License-Identifier: GPL-3.0-or-later
// What worlds of noise are made by, read out of the files (server/packs/read/generation.cpp) and compiled (worldgen/compile.hpp).
// The oracle first: the generated tables are what vanilla's own compiler made of the jar's files (mcgen.py worldgen), and what is
// made of the same files here has to be the same program - sampler for sampler, cache for cache. (It does not lie there in the
// same order, and a function that is written out twice is two in the one and one in the other: so they are held against each
// other from what a world asks for on down.)
#include <yyjson.h>

#include <bit>
#include <functional>
#include <map>
#include <random>
#include <set>

#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "worldgen/biomes.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/generation.hpp"

#include PROTO_GEN_WORLDGEN_HPP

using namespace pack_numbers;
namespace wg = proto::gen::worldgen;
using wg::Op;

namespace {

// The rows of a program, wherever they lie.
struct Program {
    std::span<const wg::Node> nodes;
    std::span<const u16> select;
    std::span<const float> thresholds;
    std::span<const u16> coordinates;
    std::span<const wg::Spline> splines;
    std::span<const wg::SplinePoint> points;
};
Program of_the_jar() {
    return {wg::jar::kNodes,   wg::jar::kSelect,      wg::jar::kSelectThresholds, wg::jar::kSplineCoordinates,
            wg::jar::kSplines, wg::jar::kSplinePoints};
}
Program of(const base::LiveRows& rows) {
    return {rows.made_for(wg::kNodes),
            rows.made_for(wg::kSelect),
            rows.made_for(wg::kSelectThresholds),
            rows.made_for(wg::kSplineCoordinates),
            rows.made_for(wg::kSplines),
            rows.made_for(wg::kSplinePoints)};
}

// Whether two functions are the same samplers. The caches of the one are those of the other, each one's the same one's always.
class Same {
  public:
    Same(const Program& made, const Program& jar) : a_(made), b_(jar) {}

    testing::AssertionResult operator()(u32 made, u32 jar) {
        where_.clear();
        if (node(made, jar)) return testing::AssertionSuccess();
        return testing::AssertionFailure() << "node " << made << ", and " << jar << " in the program: " << where_;
    }
    usize pairs() const { return known_.size(); }

  private:
    static bool same(float a, float b) { return std::bit_cast<u32>(a) == std::bit_cast<u32>(b); }
    static bool same(double a, double b) { return std::bit_cast<u64>(a) == std::bit_cast<u64>(b); }
    bool no(std::string what) {
        where_ = std::move(what) + (where_.empty() ? "" : " < " + where_);
        return false;
    }
    bool node(u32 made, u32 jar) {
        if (!known_.emplace(made, jar).second) return true;
        const wg::Node& a = a_.nodes[made];
        const wg::Node& b = b_.nodes[jar];
        const std::string at = "op " + std::to_string(static_cast<int>(b.op));
        if (a.op != b.op || a.axis != b.axis || a.noise != b.noise || a.count != b.count)
            return no(at + ": another op, axis, noise or count: " + std::to_string(static_cast<int>(a.op)) + ", noise " +
                      std::to_string(a.noise) + " and " + std::to_string(b.noise));
        if (!same(a.f0, b.f0) || !same(a.f1, b.f1) || !same(a.f2, b.f2) || !same(a.f3, b.f3) || !same(a.d0, b.d0) ||
            !same(a.d1, b.d1))
            return no(at + ": other numbers, " + std::to_string(a.f0) + " and " + std::to_string(b.f0));
        if (a.op == Op::kCache) {
            const auto [cache, is_new] = caches_.emplace(a.i0, b.i0);
            if (cache->second != b.i0 || (is_new && !taken_.insert(b.i0).second)) return no("another cache");
        } else if (a.op != Op::kSpline && a.i0 != b.i0) {
            return no(at + ": another i0");
        }
        if (a.i1 != b.i1 || a.i2 != b.i2) return no(at + ": another i1 or i2");
        if (a.op == Op::kSpline) {
            for (u32 i = 0; i < a.count; ++i)
                if (!node(a_.coordinates[static_cast<usize>(a.i0) + i], b_.coordinates[static_cast<usize>(b.i0) + i]))
                    return no("coordinate " + std::to_string(i));
            return spline(a.list, b.list);
        }
        if (a.op == Op::kIntervalSelect)
            for (u32 i = 0; i < a.count; ++i)
                if (!same(a_.thresholds[a.list + i], b_.thresholds[b.list + i]) ||
                    !node(a_.select[a.list + i], b_.select[b.list + i]))
                    return no("choice " + std::to_string(i));
        const u32 parts = parts_of(a.op);
        return (parts < 1 || node(a.a, b.a) || no(at + ".a")) && (parts < 2 || node(a.b, b.b) || no(at + ".b")) &&
               (parts < 3 || node(a.c, b.c) || no(at + ".c"));
    }
    bool spline(u32 made, u32 jar) {
        const wg::Spline &a = a_.splines[made], &b = b_.splines[jar];
        if (a.coordinate != b.coordinate || a.points != b.points) return no("another spline");
        for (u32 i = 0; i < a.points; ++i) {
            const wg::SplinePoint &p = a_.points[a.first_point + i], &q = b_.points[b.first_point + i];
            if (!same(p.location, q.location) || !same(p.derivative, q.derivative) || !same(p.value, q.value) ||
                (p.spline < 0) != (q.spline < 0))
                return no("another point of a spline");
            if (p.spline >= 0 && !spline(static_cast<u32>(p.spline), static_cast<u32>(q.spline))) return false;
        }
        return true;
    }
    static u32 parts_of(Op op) {
        switch (op) {
            case Op::kConstant:
            case Op::kNoise:
            case Op::kShiftB:
            case Op::kGradient:
            case Op::kGradientRepeat:
            case Op::kGradientMirror:
            case Op::kEndIslands:
            case Op::kDistanceToPoint: return 0;
            case Op::kAdd:
            case Op::kSub:
            case Op::kMul:
            case Op::kDiv:
            case Op::kMin:
            case Op::kMax:
            case Op::kPow:
            case Op::kRoundTo:
            case Op::kLerpConstFirst:
            case Op::kLerpConstSecond:
            case Op::kShiftedXzNoise:
            case Op::kFindTopSurface: return 2;
            case Op::kLerp:
            case Op::kRangeChoice:
            case Op::kShiftedXyzNoise: return 3;
            default: return 1;
        }
    }

    Program a_, b_;
    std::set<std::pair<u32, u32>> known_;
    std::map<i32, i32> caches_;
    std::set<i32> taken_;
    std::string where_;
};

// All that a preset asks for, held against the jar's row.
void expect_same(const wg::Preset& made, const wg::Preset& jar, const Program& a, const Program& b,
                 std::span<const u16> made_points, std::span<const wg::SpawnParameter> made_parameters,
                 std::span<const wg::OreVein> made_veins) {
    Same same(a, b);
    EXPECT_EQ(made.min_y, jar.min_y);
    EXPECT_EQ(made.height, jar.height);
    EXPECT_EQ(made.sea_level, jar.sea_level);
    EXPECT_EQ(made.level_min_y, jar.level_min_y);
    EXPECT_EQ(made.level_height, jar.level_height);
    EXPECT_EQ(made.default_block, jar.default_block);
    EXPECT_EQ(made.default_fluid, jar.default_fluid);
    EXPECT_EQ(made.legacy_random, jar.legacy_random);
    EXPECT_EQ(made.aquifers, jar.aquifers);
    EXPECT_EQ(made.mob_generation, jar.mob_generation);
    EXPECT_TRUE(same(made.temperature, jar.temperature));
    EXPECT_TRUE(same(made.vegetation, jar.vegetation));
    EXPECT_TRUE(same(made.continents, jar.continents));
    EXPECT_TRUE(same(made.erosion, jar.erosion));
    EXPECT_TRUE(same(made.depth, jar.depth));
    EXPECT_TRUE(same(made.ridges, jar.ridges));
    EXPECT_TRUE(same(made.chunk_surface_level, jar.chunk_surface_level));
    EXPECT_TRUE(same(made.final_density, jar.final_density));
    if (jar.aquifers) {
        EXPECT_TRUE(same(made.aquifer.barrier, jar.aquifer.barrier));
        EXPECT_TRUE(same(made.aquifer.floodedness, jar.aquifer.floodedness));
        EXPECT_TRUE(same(made.aquifer.spread, jar.aquifer.spread));
        EXPECT_TRUE(same(made.aquifer.lava, jar.aquifer.lava));
        EXPECT_TRUE(same(made.aquifer.exclusion, jar.aquifer.exclusion));
        EXPECT_TRUE(same(made.aquifer.surface_level, jar.aquifer.surface_level));
    }
    ASSERT_EQ(made.spawn.points, jar.spawn.points);
    for (u32 i = 0, k = 0; i < jar.spawn.points; ++i) {
        ASSERT_EQ(made_points[made.spawn.first + i], wg::jar::kSpawnPoints[jar.spawn.first + i]);
        for (u32 n = wg::jar::kSpawnPoints[jar.spawn.first + i]; n != 0; --n, ++k) {
            const wg::SpawnParameter &p = made_parameters[made.spawn.parameter + k],
                                     &q = wg::jar::kSpawnParameters[jar.spawn.parameter + k];
            EXPECT_EQ(p.min, q.min);
            EXPECT_EQ(p.max, q.max);
            EXPECT_TRUE(same(p.node, q.node));
        }
    }
    ASSERT_EQ(made.veins, jar.veins);
    for (u32 i = 0; i < jar.veins; ++i) {
        const wg::OreVein &p = made_veins[made.first_vein + i], &q = wg::jar::kOreVeins[jar.first_vein + i];
        EXPECT_EQ(p.ore, q.ore);
        EXPECT_EQ(p.raw_ore, q.raw_ore);
        EXPECT_EQ(p.filler, q.filler);
        EXPECT_EQ(p.raw_ore_chance, q.raw_ore_chance);
        EXPECT_TRUE(same(p.density, q.density));
        EXPECT_TRUE(same(p.richness, q.richness));
        EXPECT_TRUE(same(p.filler_gap, q.filler_gap));
    }
    EXPECT_EQ(made.caches, jar.caches);
    EXPECT_EQ(made.blended_sets, jar.blended_sets);
    EXPECT_EQ(made.nether_noises, jar.nether_noises);
}

// The rule of a preset, held against the jar's row by row: both are what each use of a rule was compiled to, in one order.
testing::AssertionResult same_rule(const base::LiveRows& rows, u32 made, u32 jar, const wg::Preset& p, const wg::Preset& q) {
    const auto rules = rows.made_for(wg::kMaterialRules);
    const auto conditions = rows.made_for(wg::kMaterialConditions);
    const auto biomes = rows.made_for(wg::kConditionBiomes);
    const auto children = rows.made_for(wg::kRuleChildren);
    const std::function<bool(u32, u32)> condition = [&](u32 a, u32 b) {
        const wg::MaterialCondition &x = conditions[a], &y = wg::jar::kMaterialConditions[b];
        if (x.op != y.op || x.flag != y.flag || x.i2 != y.i2 || x.d0 != y.d0 || x.d1 != y.d1) return false;
        if (x.op == wg::ConditionOp::kNot) return condition(static_cast<u32>(x.i0), static_cast<u32>(y.i0));
        if (x.op != wg::ConditionOp::kBiome) return x.i0 == y.i0 && x.i1 == y.i1;
        for (i32 i = 0; i < y.i1; ++i)
            if (biomes[static_cast<usize>(x.i0 + i)] != wg::jar::kConditionBiomes[y.i0 + i]) return false;
        return x.i1 == y.i1;
    };
    const std::function<bool(u32, u32)> rule = [&](u32 a, u32 b) {
        const wg::MaterialRule &x = rules[a], &y = wg::jar::kMaterialRules[b];
        if (x.op != y.op) return false;
        if (x.op == wg::RuleOp::kOreVein) return x.a - p.first_vein == y.a - q.first_vein;
        if (x.op == wg::RuleOp::kCondition) return condition(x.a, y.a) && rule(x.b, y.b);
        if (x.op != wg::RuleOp::kSequence) return x.a == y.a;
        for (u32 i = 0; i < y.b; ++i)
            if (!rule(children[x.a + i], wg::jar::kRuleChildren[y.a + i])) return false;
        return x.b == y.b;
    };
    return rule(made, jar) ? testing::AssertionSuccess() : testing::AssertionFailure() << "another rule";
}

void expect_same_noise(const wg::Noise& a, const wg::Noise& b, std::span<const wg::NoiseLayer> made) {
    EXPECT_EQ(a.base_octave, b.base_octave);
    EXPECT_EQ(a.octave_count, b.octave_count);
    EXPECT_EQ(a.legacy_nether, b.legacy_nether);
    const auto layers = [&](u32 first, u32 count, u32 jar_first, u32 jar_count) {
        EXPECT_TRUE(oracle::same_rows(made.subspan(first, count), std::span(wg::jar::kNoiseLayers).subspan(jar_first, jar_count)))
            << b.name;
    };
    layers(a.first_layer, a.layers, b.first_layer, b.layers);
    layers(a.plain_layer, a.plain_layers, b.plain_layer, b.plain_layers);
}

}  // namespace

TEST(PackGeneration, OfTheJarsFilesVanillasOwnProgramIsMade) {
    oracle::Jar jar;
    Once made;
    const Reading reading = jar.reading();
    read_generation(reading, made);
    made.generators->put(made.rows);
    const base::LiveRows& rows = made.rows;
    const auto presets = rows.made_for(wg::kPresets);
    ASSERT_EQ(presets.size(), std::size(wg::jar::kPresets));
    const auto noises = rows.made_for(wg::kNoises);
    ASSERT_EQ(noises.size(), std::size(wg::jar::kNoises));
    for (usize i = 0; i < noises.size(); ++i) {
        EXPECT_EQ(noises[i].name, wg::jar::kNoises[i].name);
        EXPECT_EQ(noises[i].hash.lo, wg::jar::kNoises[i].hash.lo);
        EXPECT_EQ(noises[i].hash.hi, wg::jar::kNoises[i].hash.hi);
        expect_same_noise(noises[i], wg::jar::kNoises[i], rows.made_for(wg::kNoiseLayers));
    }
    for (usize i = 0; i < presets.size(); ++i) {
        SCOPED_TRACE(std::string(wg::jar::kPresets[i].name));
        expect_same(presets[i], wg::jar::kPresets[i], of(rows), of_the_jar(), rows.made_for(wg::kSpawnPoints),
                    rows.made_for(wg::kSpawnParameters), rows.made_for(wg::kOreVeins));
        EXPECT_TRUE(
            same_rule(rows, presets[i].material_root, wg::jar::kPresets[i].material_root, presets[i], wg::jar::kPresets[i]));
        const std::span<const wg::BlendedLayer> blended = rows.made_for(wg::kBlendedLayers);
        EXPECT_TRUE(oracle::same_rows(blended.subspan(presets[i].blended_layers, 40),
                                      std::span(wg::jar::kBlendedLayers).subspan(wg::jar::kPresets[i].blended_layers, 40)));
    }
    EXPECT_GT(of(rows).nodes.size(), std::size(wg::jar::kNodes)) << "nothing was compiled: the rows are the program's own";
    EXPECT_TRUE(oracle::same_rows(rows.made_for(wg::kRandomNameText), wg::jar::kRandomNameText));
}

// The same files as a pack's own: read by what stands in them, and by nothing that the program knew of theirs.
TEST(PackGeneration, OfTheSameFilesInAPackTheSameProgramIsMade) {
    oracle::Twice twice({"worldgen/noise_settings", "worldgen/noise", "worldgen/density_function", "worldgen/material_rule",
                         "worldgen/material_condition"});
    const Reading r = twice.reading();
    base::LiveRows rows;
    Generators made(r, rows);
    std::vector<wg::Preset> presets(std::begin(wg::jar::kPresets), std::end(wg::jar::kPresets));
    const Numbers::Of& entries = r.numbers.of("worldgen/noise_settings");
    std::string why;
    constexpr std::string_view kNames[] = {"x:overworld", "x:nether", "x:end"};
    for (usize i = 0; i < presets.size(); ++i) {
        const u32 settings = made.settings_of(entries.find(kNames[i]));
        ASSERT_NE(settings, Generators::kNone) << kNames[i];
        ASSERT_TRUE(made.preset(settings, presets[i].level_min_y, presets[i].level_height, presets[i], why)) << why;
    }
    made.put(rows);
    for (usize i = 0; i < presets.size(); ++i) {
        SCOPED_TRACE(std::string(kNames[i]));
        expect_same(presets[i], wg::jar::kPresets[i], of(rows), of_the_jar(), rows.made_for(wg::kSpawnPoints),
                    rows.made_for(wg::kSpawnParameters), rows.made_for(wg::kOreVeins));
        EXPECT_TRUE(
            same_rule(rows, presets[i].material_root, wg::jar::kPresets[i].material_root, presets[i], wg::jar::kPresets[i]));
    }
    const Numbers::Of& noises = r.numbers.of("worldgen/noise");
    for (const wg::Noise& n : wg::jar::kNoises) {
        const u32 at = noises.find("x:" + std::string(n.name.substr(10)));
        ASSERT_NE(at, Numbers::kNone) << n.name;
        // (The nether's two are what they are by their names: under another one is a noise as all others.)
        wg::Noise jar = n;
        if (n.legacy_nether)
            jar.legacy_nether = 0, jar.first_layer = n.plain_layer, jar.layers = n.plain_layers,
            jar.plain_layer = jar.plain_layers = 0;
        expect_same_noise(rows.made_for(wg::kNoises)[at], jar, rows.made_for(wg::kNoiseLayers));
    }
}

// What a world places is what its biomes say, and which those are is its source's to say, whichever of the four kinds it is: a
// preset that has no order of its biomes would be a world without a tree in it, and nothing would tell of it.
TEST_F(PackNumbers, AWorldHasTheFeaturesOfItsBiomesWhicheverSourceTheyComeFrom) {
    namespace biome = reg::worldgen_biome;
    // (No two biomes at one place: Climate.ParameterList.validate.)
    const auto point = [](const char* temperature) {
        return std::string(R"("parameters":{"temperature":)") + temperature +
               R"(,"humidity":0,"continentalness":0,"erosion":0,"depth":0,"weirdness":0,"offset":0})";
    };
    const std::vector<u16> nether(wg::jar::kPresetBiomes + wg::jar::kPresets[wg::preset::kNether].first_biome,
                                  wg::jar::kPresetBiomes + wg::jar::kPresets[wg::preset::kNether].first_biome +
                                      wg::jar::kPresets[wg::preset::kNether].biome_count);
    const struct {
        std::string source;
        std::vector<u16> biomes;
    } kSources[] = {
        {R"({"type":"fixed","biome":"plains"})", {biome::kPlains}},
        {R"({"type":"checkerboard","biomes":["taiga","desert","taiga","plains"],"scale":1})",
         {biome::kTaiga, biome::kDesert, biome::kPlains}},
        {R"({"type":"the_end"})",
         {biome::kTheEnd, biome::kEndHighlands, biome::kEndMidlands, biome::kSmallEndIslands, biome::kEndBarrens}},
        {std::string(R"({"type":"multi_noise","biomes":[{"biome":"savanna",)") + point("0.1") + R"(},{"biome":"plains",)" +
             point("0.2") + R"(},{"biome":"savanna",)" + point("[0,0.15]") + R"(},{"biome":"desert",)" + point("0.3") + "}]}",
         {biome::kSavanna, biome::kPlains, biome::kDesert}},
        {R"({"type":"multi_noise","preset":"nether"})", nether},
    };
    put("one", {"x/worldgen/density_function/one.json=1.0"});
    const auto registries = run({"one"});
    const Resources all = laid({"one"});
    const Numbers numbers;
    Problems problems(all);
    const Compilation lines;
    const Reading reading{all, numbers, problems, lines};
    base::LiveRows rows;
    Generators made(reading, rows);
    for (const auto& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    for (const auto& of : kSources) {
        const std::string text = "{\"biome_source\":" + of.source + "}";
        yyjson_doc* const doc = yyjson_read(text.data(), text.size(), 0);
        ASSERT_NE(doc, nullptr) << text;
        std::string why;
        Record in(reading, yyjson_doc_get_root(doc), nbt::Tag{}, why);
        // (All else is the overworld's: a number of its row that is left standing is found by that.)
        wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
        EXPECT_TRUE(made.sources.source(in, "biome_source", preset)) << of.source << ": " << why;
        made.presets.push_back(preset);
        yyjson_doc_free(doc);
    }
    made.put(rows);
    base::LiveTables tables;
    tables.apply(rows.patches());
    std::string why;
    EXPECT_TRUE(worldgen::biomes_are_whole(why)) << why;
    for (usize i = 0; i < std::size(kSources); ++i) {
        SCOPED_TRACE(kSources[i].source);
        const wg::Preset& preset = wg::kPresets[wg::preset::kCount + i];
        const std::span<const u16> its = worldgen::possible_biomes(preset);
        EXPECT_EQ(std::vector<u16>(its.begin(), its.end()), kSources[i].biomes);
        base::Bits set;
        for (const u16 b : kSources[i].biomes) set.set(b);
        EXPECT_TRUE(preset.biomes == base::BitView(set));
        worldgen::FeatureOrder order;
        ASSERT_TRUE(order.make(its, why)) << why;
        u32 placed = 0;
        preset.biomes.each([&](u32 b) {
            for (u32 step = 0; step < worldgen::steps_of(b); ++step) {
                u32 here = 0;
                order.of(b, step).each([&](u32) { ++here; });
                EXPECT_EQ(here, worldgen::features_of(b, step).size()) << biome::kNames[b] << ", step " << step;
                placed += here;
            }
        });
        EXPECT_GT(placed, 0u);
    }
    // ...and whoever forgets to say it is told as the server starts.
    base::LiveRows forgotten;
    std::vector<wg::Preset> presets(wg::kPresets.begin(), wg::kPresets.end());
    presets.back().biome_count = 0;
    forgotten.take(wg::kPresets, std::move(presets));
    base::LiveTables over;
    over.apply(forgotten.patches());
    EXPECT_FALSE(worldgen::biomes_are_whole(why));
}

// The boxes of a list of biomes by climate may be any. Those of the jar's lists fill their space, and an index over them is made
// between the faces they have; of two dozen that have no face in common it would have two hundred million cells - and of sixty
// more than there is memory. Of any the nearest is what the tree has: over one another or apart, twice the same, as many depths
// as there are boxes.
TEST_F(PackNumbers, TheNearestOfAnyBoxesIsTheTrees) {
    std::mt19937 random(4);
    const auto between = [&](i32 a, i32 b) { return std::uniform_int_distribution<i32>(a, b)(random); };
    static constexpr const char* kBiomes[] = {"plains", "desert", "taiga", "savanna", "river"};
    // `round`: all numbers are so many ten thousandths apart, for faces that are shared.
    const auto list = [&](i32 boxes, i32 depths, i32 round) {
        std::string text, box;
        for (i32 i = 0; i < boxes; ++i) {
            const auto number = [&](i32 v) { return std::to_string(v / round * round * 1e-4); };
            if (box.empty() || between(0, 7) != 0) {  // (else the last one once more, of another biome)
                const i32 depth = between(0, depths - 1) * 400 - 15000;
                box = "\"parameters\":{\"depth\":[" + number(depth) + "," + number(depth + 9000) + "]";
                for (const char* const name : {"temperature", "humidity", "continentalness", "erosion", "weirdness"}) {
                    const i32 from = between(-19000, 9000);
                    box += std::string(",\"") + name + "\":[" + number(from) + "," + number(from + between(1, 9000)) + "]";
                }
            }
            // (Two biomes may lie over one another where they have no offset in common: each has its own.)
            const i32 offset = (between(0, 3) == 0 ? between(0, 1000) : 0) * 5 + i % 5;
            text += std::string(i ? "," : "") + R"({"biome":")" + kBiomes[i % 5] + "\"," + box +
                    ",\"offset\":" + std::to_string((offset + 0.5) * 1e-4) + "}}";
        }
        return R"({"biome_source":{"type":"multi_noise","biomes":[)" + text + "]}}";
    };
    // `whole`: so few to a range of depths that they are looked at one by one, as the few of the jar's are.
    static constexpr struct {
        i32 boxes, depths, round;
        bool whole;
    } kLists[] = {{1, 1, 1, true},        {24, 1, 1, false},   {24, 24, 500, true},   {200, 3, 2000, false},
                  {700, 31, 1000, false}, {300, 40, 1, false}, {1500, 5, 500, false}, {400, 1, 4000, false}};
    put("one", {"x/worldgen/density_function/one.json=1.0"});
    const auto registries = run({"one"});
    const Resources all = laid({"one"});
    const Numbers numbers;
    Problems problems(all);
    const Compilation lines;
    const Reading reading{all, numbers, problems, lines};
    base::LiveRows rows;
    Generators made(reading, rows);
    for (const auto& [boxes, depths, round, whole] : kLists) {
        const std::string text = list(boxes, depths, round);
        yyjson_doc* const doc = yyjson_read(text.data(), text.size(), 0);
        ASSERT_NE(doc, nullptr) << text;
        std::string why;
        Record in(reading, yyjson_doc_get_root(doc), nbt::Tag{}, why);
        wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
        EXPECT_TRUE(made.sources.source(in, "biome_source", preset)) << why;
        made.presets.push_back(preset);
        yyjson_doc_free(doc);
    }
    made.put(rows);
    base::LiveTables tables;
    tables.apply(rows.patches());
    for (u32 which = 0; which <= std::size(kLists); ++which) {
        SCOPED_TRACE(which);
        const bool packs = which != 0;
        const worldgen::Generation of(packs ? wg::preset::kCount + which - 1 : u32{wg::preset::kOverworld});
        EXPECT_EQ(worldgen::climate_is_indexed(of), !packs || kLists[which - 1].whole);
        EXPECT_LE(worldgen::climate_index_cells(of), 2u << 22);
        i32 last = worldgen::kNoLeaf;
        for (i32 i = 0; i < 1500; ++i) {
            worldgen::ClimateTarget at{};
            const i32 round = i % 3 == 0 ? 1 : i % 3 == 1 ? 500 : 2000;
            for (u32 p = 0; p < 6; ++p) at.v[p] = between(-21000, 21000) / round * round;
            // (Of several that are as near it is the one that was found last, or else the first: begun with either.)
            const i32 found = worldgen::climate_search(of, at, last);
            ASSERT_EQ(found, worldgen::climate_search_tree(at, last, of.preset.climate_root)) << i;
            last = i % 4 == 0 ? worldgen::kNoLeaf : found;
            // (And of a climate so far out that its way to a box is no number any more, whatever was found before.)
            static constexpr i64 kFar[] = {1'300'000'000, -3'100'000'000, 1'000'000'000'000, INT64_MAX, INT64_MIN};
            at.v[i % 6] = kFar[i % 5];
            ASSERT_EQ(worldgen::climate_search(of, at, found),
                      worldgen::climate_search_tree(at, worldgen::kNoLeaf, of.preset.climate_root))
                << i;
        }
    }
}
