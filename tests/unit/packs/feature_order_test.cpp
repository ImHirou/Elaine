// SPDX-License-Identifier: GPL-3.0-or-later
// What a generator makes of all that its biomes name, held to what vanilla makes of the same packs, name by name (mcgen.py
// worldgen_packs: extract/WorldgenOrder.java says what the answers hold): which biomes a source has and in which order, the one
// order of their features (FeatureSorter), which of those a biome has (hasFeature), what bone meal grows in it, what digs in it.
//
// Of our own pack, tests/unit/data/worldgen_pack.json - and, for whoever has them, of the packs in .cache/packs, whose answers
// are in .cache/mc/<version>/worldgen/packs and not in the repository.
#include <yyjson.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <map>
#include <optional>

#include "numbers.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/carvers.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/world_rows.hpp"
#include "server/packs/repository.hpp"
#include "server/packs/tags.hpp"
#include "worldgen/biomes.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP
#include PROTO_GEN_WORLDGEN_HPP

using namespace pack_numbers;
namespace fs = std::filesystem;
namespace wg = proto::gen::worldgen;
namespace ft = wg::feature;

namespace {

constexpr char kPack[] = {
#embed "../data/worldgen_pack.json"
};
constexpr char kOrders[] = {
#embed "../data/worldgen_packs_mine_order.json"
};

struct Parsed {
    yyjson_doc* const doc;

    explicit Parsed(std::string_view text) : doc(yyjson_read(text.data(), text.size(), 0)) { EXPECT_NE(doc, nullptr); }
    ~Parsed() { yyjson_doc_free(doc); }
    Parsed(const Parsed&) = delete;
    Parsed& operator=(const Parsed&) = delete;
    yyjson_val* root() const { return yyjson_doc_get_root(doc); }
};

std::string written(yyjson_val* value) {
    char* const text = yyjson_val_write(value, 0, nullptr);
    std::string out(text ? text : "");
    std::free(text);
    return out;
}
Strings names_in(yyjson_val* list) {
    Strings out;
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(list, i, n, one) out.emplace_back(yyjson_get_str(one));
    return out;
}
using Places = std::vector<u32>;
Places places_in(yyjson_val* list) {
    Places out;
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(list, i, n, one) out.push_back(static_cast<u32>(yyjson_get_uint(one)));
    return out;
}

// What was held to vanilla's: a comparison of nothing with nothing is none.
struct Compared {
    u32 worlds = 0, biomes = 0, placed = 0, unnamed = 0, own = 0, more = 0, meals = 0, carvers = 0;
    u32 unread = 0;  // features that could not be read: they have their place in the order all the same
};

// What a row is called: "" is one that is written out where it is named.
struct RowNames {
    std::map<u32, std::string> of;

    std::string operator[](u32 row) const {
        const auto at = of.find(row);
        return at == of.end() ? std::string() : at->second;
    }
};

struct Rows {
    RowNames placed, features;
    const Numbers::Of &biomes, &carvers;
};

void expect_vanillas(const wg::Preset& preset, yyjson_val* vanilla, const Rows& rows, Compared& done) {
    const std::span<const u16> biomes = worldgen::possible_biomes(preset);
    Strings names;
    for (const u16 b : biomes) names.emplace_back(rows.biomes.name(b));
    ASSERT_EQ(names, names_in(yyjson_obj_get(vanilla, "biomes")));
    ++done.worlds;

    worldgen::FeatureOrder order;
    std::string why;
    const bool there_is = order.make(biomes, why);
    if (const char* const wrong = yyjson_get_str(yyjson_obj_get(vanilla, "wrong"))) {
        EXPECT_FALSE(there_is) << "vanilla: " << wrong;
        return;
    }
    ASSERT_TRUE(there_is) << why;
    yyjson_val* const steps = yyjson_obj_get(vanilla, "steps");
    ASSERT_EQ(order.steps(), yyjson_arr_size(steps));
    for (u32 step = 0; step < order.steps(); ++step) {
        Strings its;
        for (u32 i = 0; i < order.count(step); ++i) its.push_back(rows.placed[order.placed(step, i)]);
        ASSERT_EQ(its, names_in(yyjson_arr_get(steps, step))) << "step " << step;
        done.placed += order.count(step), done.unnamed += static_cast<u32>(std::ranges::count(its, ""));
    }

    for (const u16 b : biomes) {
        SCOPED_TRACE(rows.biomes.name(b));
        yyjson_val* const its = yyjson_obj_get(yyjson_obj_get(vanilla, "of"), std::string(rows.biomes.name(b)).c_str());
        ASSERT_NE(its, nullptr);
        ++done.biomes;
        std::vector<Places> more;
        for (u32 step = 0; step < order.steps(); ++step) {
            // In the order of its file: the feature at the place that vanilla has it at.
            const Places at = places_in(yyjson_arr_get(yyjson_obj_get(its, "features"), step));
            const std::span<const u16> own = worldgen::features_of(b, step);
            ASSERT_EQ(own.size(), at.size()) << "step " << step;
            for (usize i = 0; i < own.size(); ++i)
                EXPECT_EQ(own[i], order.placed(step, at[i])) << "step " << step << ", its " << i;
            done.own += static_cast<u32>(own.size());
            for (u32 i = 0; i < order.count(step); ++i) {
                const bool here = std::ranges::contains(at, i);
                EXPECT_EQ(order.of(b, step).has(i), here) << "step " << step << ", " << rows.placed[order.placed(step, i)];
                if (order.has(b, step, i) && !here) more.push_back({step, i});
                EXPECT_TRUE(!here || order.has(b, step, i)) << "step " << step << ", " << rows.placed[order.placed(step, i)];
            }
        }
        std::vector<Places> vanillas;
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(yyjson_obj_get(its, "more"), i, n, one) vanillas.push_back(places_in(one));
        EXPECT_EQ(more, vanillas) << "what it has of what others place";
        done.more += static_cast<u32>(more.size());

        Strings meals, carvers;
        for (u32 m = 0; m < worldgen::bone_meal_features(b); ++m)
            meals.push_back(rows.features[worldgen::bone_meal_feature(b, m)]);
        EXPECT_EQ(meals, names_in(yyjson_obj_get(its, "meal")));
        for (const u16 row : worldgen::carvers_of(b))
            carvers.emplace_back(row < rows.carvers.count() ? rows.carvers.name(row) : std::string_view());
        EXPECT_EQ(carvers, names_in(yyjson_obj_get(its, "carvers")));
        done.meals += static_cast<u32>(meals.size()), done.carvers += static_cast<u32>(carvers.size());
    }
}

// All the worlds that vanilla was asked about, with these packs on: a dimension of a pack's by its file; one of the game's that
// no pack has a file of by the row that a server goes by; and settings that no dimension has with the overworld's biomes.
void expect_vanillas(const Resources& all, yyjson_val* vanilla, Compared& done) {
    KeptNumbers kept;
    PackNumbers::Run registries;
    std::string err;
    ASSERT_TRUE(make_numbers(all.packs().size() == 1 ? nullptr : &all, kept, &takes_entries, registries.rows, err)) << err;
    registries.tables.apply(registries.rows.patches());
    const Numbers numbers;
    const Compilation lines;
    Problems problems(all);
    const std::shared_ptr<const proto::Tags> tags = read_tags(&all, numbers, nullptr);
    const Reading r{all, numbers, problems, lines, nullptr, tags.get()};
    Once once;
    Generators& made = Generators::of(r, once);

    std::map<std::string, std::string> dimensions;
    r.each("dimension", [&](const Element& e, std::string&) {
        dimensions[std::string(e.id)] = written(yyjson_obj_get(e.json, "generator"));
        return true;
    });
    struct Asked {
        std::string name;
        yyjson_val* vanilla;
        usize preset;
    };
    std::vector<Asked> asked;
    usize i, n;
    yyjson_val *key, *value;
    yyjson_obj_foreach(vanilla, i, n, key, value) {
        const std::string name = yyjson_get_str(key);
        SCOPED_TRACE(name);
        ASSERT_TRUE(yyjson_is_obj(value)) << "vanilla was not asked: " << written(value);
        wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
        std::string why;
        if (name.starts_with("settings ")) {
            ASSERT_TRUE(made.sources.of_the_list("minecraft:overworld", preset, why)) << why;
        } else if (dimensions.contains(name)) {
            const Parsed generator(dimensions[name]);
            Record in(r, generator.root(), nbt::Tag{}, why);
            ASSERT_TRUE(made.sources.source(in, "biome_source", preset)) << why;
        } else {
            const auto at = std::ranges::find(wg::jar::kPresets, name, &wg::Preset::dimension);
            ASSERT_NE(at, std::end(wg::jar::kPresets));
            asked.push_back({name, value, static_cast<usize>(at - std::begin(wg::jar::kPresets))});
            continue;
        }
        asked.push_back({name, value, made.presets.size()});
        made.presets.push_back(preset);
    }

    read_carvers(r, once), read_placed_features(r, once), read_biomes(r, once);
    for (const auto& w : problems.all())
        if (w.folder == "worldgen/feature" || w.folder == "worldgen/placed_feature")
            ++done.unread;
        else
            ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    Rows rows{{}, {}, numbers.of("worldgen/biome"), numbers.of("worldgen/carver")};
    const Numbers::Of &placed = numbers.of("worldgen/placed_feature"), &features = numbers.of("worldgen/feature");
    for (u32 e = 0; e < placed.count(); ++e)
        rows.placed.of[features_of(r, once).placed_named(std::string(placed.name(e)))] = placed.name(e);
    for (u32 e = 0; e < features.count(); ++e)
        rows.features.of[features_of(r, once).feature_named(std::string(features.name(e)))] = features.name(e);
    // (In the order of read_kinds.)
    if (once.features) once.features->put(once.rows);
    if (once.carvers) once.carvers->put(once.rows);
    if (once.world) once.world->done();
    made.put(once.rows);
    base::LiveTables tables;
    tables.apply(once.rows.patches());

    for (const Asked& a : asked) {
        SCOPED_TRACE(a.name);
        expect_vanillas(wg::kPresets[a.preset], a.vanilla, rows, done);
    }
}

// .cache of this tree, from where the tests are run - in a build of it - or above that.
std::optional<fs::path> cache() {
    std::error_code ec;
    for (fs::path at = fs::current_path(ec); !ec; at = at.parent_path()) {
        if (fs::is_directory(at / ".cache" / "packs", ec)) return at / ".cache";
        if (at == at.parent_path()) break;
    }
    return std::nullopt;
}

struct FeatureOrderOfPacks : PackNumbers {};

}  // namespace

TEST_F(FeatureOrderOfPacks, OfOurOwnIsVanillas) {
    const Parsed pack({kPack, sizeof kPack}), orders({kOrders, sizeof kOrders});
    Strings files;
    usize i, n;
    yyjson_val *path, *value;
    yyjson_obj_foreach(pack.root(), i, n, path, value) {
        const std::string_view at = yyjson_get_str(path);
        if (at.starts_with("data/")) files.push_back(std::string(at.substr(5)) + "=" + written(value));
    }
    put("mine", files);
    Compared done;
    expect_vanillas(laid({"mine"}), orders.root(), done);
    EXPECT_EQ(done.worlds, yyjson_obj_size(orders.root()));
    EXPECT_EQ(done.worlds, 20u);
    // (One that is written out, some that a biome has though another places them, meals, and carvers in more than one order.)
    EXPECT_EQ(done.unread, 0u);
    EXPECT_EQ(done.unnamed, 1u);
    EXPECT_EQ(done.more, 46u);
    EXPECT_GT(done.meals, 400u);
    EXPECT_GT(done.carvers, 1500u);
}

TEST_F(FeatureOrderOfPacks, OfTheCorpusIsVanillas) {
    const std::optional<fs::path> cache = ::cache();
    if (!cache) GTEST_SKIP() << "no .cache/packs here";
    std::error_code ec;
    std::vector<fs::path> answers;
    for (const auto& file :
         fs::directory_iterator(*cache / "mc" / std::string(proto::gen::kVersionName) / "worldgen" / "packs", ec))
        if (file.path().string().ends_with(".order.json")) answers.push_back(file.path());
    std::ranges::sort(answers);
    u32 packs = 0;
    for (const fs::path& answer : answers) {
        const std::string file = answer.filename().string(), name = file.substr(0, file.find(".order.json"));
        const fs::path pack = *cache / "packs" / name / "pack.bin";
        if (name != "jar" && !fs::exists(pack, ec)) continue;  // ("mine": the test above)
        SCOPED_TRACE(name);
        std::vector<Pack> on(1);
        on[0].id = kVanilla, on[0].source = Pack::kBuiltIn;
        if (name != "jar") {
            // (As a world has it, with those of its overlays that are for this version.)
            const fs::path there = fs::path(dir.path) / name;
            fs::create_directories(there);
            fs::copy_file(pack, there / (name + ".zip"));
            for (Pack& found : discover({there.string(), {}, false}))
                if (found.source == Pack::kWorld) on.push_back(std::move(found));
            ASSERT_EQ(on.size(), 2u);
        }
        std::ifstream in(answer, std::ios::binary);
        const Parsed orders(std::string(std::istreambuf_iterator<char>(in), {}));
        Compared done;
        expect_vanillas(Resources(std::move(on)), orders.root(), done);
        EXPECT_EQ(done.worlds, yyjson_obj_size(orders.root()));
        std::printf(
            "%-20s %2u worlds, %4u biomes, %5u features in order, %5u of biomes, %4u more, %3u meals, %4u carvers; %u unread\n",
            name.c_str(), done.worlds, done.biomes, done.placed, done.own, done.more, done.meals, done.carvers, done.unread);
        ++packs;
    }
    if (packs == 0) GTEST_SKIP() << "vanilla was not asked here: mcgen.py worldgen_packs --corpus";
}

// PlacedFeature.equals, by which hasFeature goes: two files that say the same word for word are the same as long as all that they
// are made of has an `equals` - a record has, and of a class that has none each file makes one of its own.
TEST_F(FeatureOrderOfPacks, WhatHasNoEqualsIsTheSameAsNothing) {
    const auto by = [](const std::string& predicate) {
        return R"({"type":"block_predicate_filter","predicate":)" + predicate + "}";
    };
    const std::string named = R"("blue_ice")";
    const struct {
        std::string feature, placement;
        bool same;
    } cases[] = {
        {named, "", true},
        {named,
         R"({"type":"count","count":3},{"type":"in_square"},{"type":"heightmap","heightmap":"MOTION_BLOCKING"},{"type":"biome"})",
         true},
        {named, R"({"type":"count","count":{"type":"uniform","min_inclusive":1,"max_inclusive":3}})", true},
        {named, R"({"type":"count","count":{"type":"weighted_list","distribution":[{"data":1,"weight":1}]}})", false},
        {named, R"({"type":"height_range","height":{"absolute":3}})", false},
        {named, by(R"({"type":"solid"})"), false},
        {named, by(R"({"type":"minecraft:not","predicate":{"type":"true"}})"), false},
        {named, by(R"({"type":"true"})"), true},  // (there is one of it)
        {named, by(R"({"type":"unobstructed"})"), true},
        {named, by(R"({"type":"height_range","min_inclusive":{"absolute":1},"max_inclusive":{"absolute":3}})"), true},
        {R"({"type":"simple_block","to_place":{"id":"dirt"}})", "", true},
        {R"({"type":"ore","targets":[],"size":3,"discard_chance_on_air_exposure":0})", "", false},
        {R"({"type":"random_selector","features":[],"default":{"feature":"blue_ice","placement":[]}})", "", true},
        {R"({"type":"random_selector","features":[],"default":{"feature":"blue_ice","placement":[)" + by(R"({"type":"solid"})") +
             "]}}",
         "", false},
    };
    Strings files;
    for (usize i = 0; i < std::size(cases); ++i)
        for (const char* one : {"a", "b"})
            files.push_back("x/worldgen/placed_feature/" + std::string(one) + std::to_string(i) +
                            ".json={\"feature\":" + cases[i].feature + ",\"placement\":[" + cases[i].placement + "]}");
    put("a", files);
    const std::unique_ptr<Run> registries = run({"a"});
    const Resources all = laid({"a"});
    const Numbers numbers;
    const Compilation lines;
    Problems problems(all);
    const Reading r{all, numbers, problems, lines};
    Once once;
    read_placed_features(r, once);
    for (const auto& w : problems.all()) ADD_FAILURE() << w.id << ": " << w.what;
    std::vector<std::pair<u32, u32>> rows;
    for (usize i = 0; i < std::size(cases); ++i)
        rows.emplace_back(features_of(r, once).placed_named("x:a" + std::to_string(i)),
                          features_of(r, once).placed_named("x:b" + std::to_string(i)));
    once.features->put(once.rows), once.world->done();
    base::LiveTables tables;
    tables.apply(once.rows.patches());
    for (usize i = 0; i < std::size(cases); ++i) {
        const auto [a, b] = rows[i];
        ASSERT_NE(a, b);
        SCOPED_TRACE(cases[i].feature + " " + cases[i].placement);
        EXPECT_EQ(ft::kPlacedSame[a], a);
        EXPECT_EQ(ft::kPlacedSame[b], cases[i].same ? a : b);
    }
}
