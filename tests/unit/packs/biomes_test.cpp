// SPDX-License-Identifier: GPL-3.0-or-later
// Biomes of data packs (server/packs/read/biomes.cpp): the rows that world generation and spawning go by, what a biome says of
// the attributes of a place (server/packs/attributes.hpp), and what a client is told of it.
//
// What no file of the jar's says: features and carvers by a tag, a single carver without a list and one feature without, more
// steps than there are, or none; a count that is neither a number nor uniform, a type of no category, a weight of nought; every
// modifier but `overlay` and `append`; a color as a number or as three; an attribute that no biome may speak of; a no to what a
// dimension says yes to.
#include <chrono>
#include <map>
#include <set>
#include <thread>

#include "base/workers.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/mobs/spawn_counts.hpp"
#include "server/packs/attributes.hpp"
#include "server/packs/fingerprint.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/spawns.hpp"
#include "server/packs/tags.hpp"
#include "server/packs/told.hpp"
#include "server/records/conditions.hpp"
#include "world/gen_chunk.hpp"
#include "world/gen_pipeline.hpp"
#include "worldgen/biomes.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/locate.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_WORLDGEN_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP

using namespace pack_numbers;
namespace biome = proto::reg::worldgen_biome;
namespace entity_type = proto::gen::entity_type;
namespace env = proto::gen::environment;
namespace sp = proto::gen::spawning;
namespace wg = proto::gen::worldgen;
namespace ft = wg::feature;

namespace {

// ---------------------------------------------------------------------------- the oracles: what a row points at, not where it
// lies

template <class T>
std::vector<T> run(std::span<const T> of, usize first, usize count) {
    if (first + count > of.size()) return ADD_FAILURE() << "a row reaches beyond its table", std::vector<T>();
    return {of.begin() + static_cast<std::ptrdiff_t>(first), of.begin() + static_cast<std::ptrdiff_t>(first + count)};
}

// Of what a reader made the biomes from `from` on against the jar's, one by one.
void expect_the_jars(Once& made, u32 from) {
    const auto of = [&](const auto& table) { return made.rows.made_for(table); };
    ASSERT_EQ(of(wg::kBiomeTemperature).size(), from + biome::kCount);
    EXPECT_TRUE(oracle::same_rows(of(wg::kBiomeTemperature).subspan(from), wg::jar::kBiomeTemperature, biome::kNames));
    EXPECT_TRUE(oracle::same_rows(of(sp::kCreatureChance).subspan(from), sp::jar::kCreatureChance, biome::kNames));
    EXPECT_TRUE(oracle::same_rows(of(env::kSays).subspan(from), env::jar::kSays, biome::kNames));
    for (u32 b = 0; b < biome::kCount; ++b) {
        SCOPED_TRACE(biome::kNames[b]);
        const u32 at = from + b;
        const ft::BiomeSteps &its = of(ft::kBiomeSteps)[at], &jars = ft::jar::kBiomeSteps[b];
        ASSERT_EQ(its.steps, jars.steps);
        for (u32 s = 0; s < its.steps; ++s) {
            const ft::StepList &a = of(ft::kStepLists)[its.first + s], &c = ft::jar::kStepLists[jars.first + s];
            EXPECT_EQ(run(of(ft::kStepRows), a.first, a.count), run<u16>(ft::jar::kStepRows, c.first, c.count)) << "step " << s;
        }
        const wg::BiomeCarvers &cut = of(wg::kBiomeCarvers)[at], &jars_cut = wg::jar::kBiomeCarvers[b];
        EXPECT_EQ(run(of(wg::kBiomeCarverRows), cut.first, cut.count),
                  run<u16>(wg::jar::kBiomeCarverRows, jars_cut.first, jars_cut.count));
        for (u32 c = 0; c < sp::kCategories; ++c) {
            const sp::List &list = made.rows.made_for(sp::kSpawns)[at][c], &jars_list = sp::jar::kSpawns[b][c];
            ASSERT_EQ(list.count, jars_list.count) << "category " << c;
            EXPECT_EQ(list.total, jars_list.total) << "category " << c;
            EXPECT_TRUE(oracle::same_rows(made.spawns->entries().subspan(list.first, list.count),
                                          std::span(sp::jar::kEntries).subspan(jars_list.first, jars_list.count)));
        }
        // (The generator has a biome's in the order of their names, a file in its own.)
        const sp::Costs &costs = of(sp::kCostsOf)[at], &jars_costs = sp::jar::kCostsOf[b];
        ASSERT_EQ(costs.count, jars_costs.count);
        for (const sp::Cost& c : run<sp::Cost>(sp::jar::kCosts, jars_costs.first, jars_costs.count)) {
            const std::vector<sp::Cost> all = run(of(sp::kCosts), costs.first, costs.count);
            const auto same = std::ranges::find(all, c.type, &sp::Cost::type);
            ASSERT_NE(same, all.end());
            EXPECT_EQ(same->charge, c.charge);
            EXPECT_EQ(same->budget, c.budget);
        }
    }
}

// ---------------------------------------------------------------------------- packs by hand

struct PackBiomes : PackNumbers {
    std::unique_ptr<Run> registries;
    Once made;
    base::LiveTables tables;
    std::map<std::string, std::string> wrong;  // by what is wrong, why

    void read(const Strings& on) {
        tables.undo(), registries.reset(), made.rows = {}, made.sounds.reset(), made.spawns.reset(), made.told = {},
                                           wrong.clear();
        registries = run(on);
        const Resources files = laid(on);
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        Told hears;
        const std::shared_ptr<const proto::Tags> tags = read_tags(&files, numbers, nullptr);
        read_kinds(Reading{files, numbers, problems, lines, nullptr, tags.get(), false, &hears}, made);
        for (const Problems::Wrong& w : problems.all()) wrong[w.id] = w.what;
        tables.apply(made.rows.patches());
        if (wrong.empty()) {
            EXPECT_TRUE(hears.all(made.told, err)) << err;
        }
    }
    // One biome of a pack's, `x:mine`, and what is wrong with it: "" where nothing is.
    std::string of(const std::string& json) {
        put("a", {"x/worldgen/biome/mine.json=" + json});
        read({"a"});
        return wrong.contains("x:mine") ? wrong["x:mine"] : "";
    }
    static constexpr u32 kMine = biome::kCount;
    // What a client is told of it, or of what lies there: told("attributes", "minecraft:visual/fog_color").
    template <class... Keys>
    std::string told(Keys... keys) const {
        if (made.told.size() <= biome::kRegistry || made.told[biome::kRegistry].empty()) return "nothing";
        nbt::Doc doc;
        const proto::ToldEntry& e = made.told[biome::kRegistry].back();
        EXPECT_EQ(e.number, kMine);
        EXPECT_EQ(doc.parse(e.what, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        nbt::Tag tag = doc.root();
        for (const std::string_view key : std::initializer_list<std::string_view>{keys...}) {
            tag = tag.get(key);
            if (!tag) return "nothing";
        }
        std::string out;
        nbt::print_snbt(tag, out);
        return out;
    }
};

std::string biome_of(const std::string& attributes, const std::string& carvers = "[]", const std::string& features = "[]",
                     const std::string& more = "") {
    return "{\"has_precipitation\":true,\"temperature\":0.5,\"downfall\":0.25,\"effects\":{\"water_color\":\"#3F76e4\"},"
           "\"attributes\":{" +
           attributes + "},\"carvers\":" + carvers + ",\"features\":" + features + more + "}";
}
std::string spawns(const std::string& monsters, const std::string& costs = "") {
    return "\"gameplay/natural_mob_spawns\":{\"spawns_by_category\":{\"monster\":[" + monsters + "]},\"spawn_costs\":{" + costs +
           "}}";
}
// `side` x `side` chunks from (x, z) on, by so many workers, asked for from the first or from the last on.
using Chunks = std::map<std::pair<i32, i32>, std::unique_ptr<world::GenChunk>>;
Chunks made_by(worldgen::NoiseGenerator& generator, i32 x0, i32 z0, i32 side, u32 threads, bool backwards) {
    Chunks out;
    base::Workers workers(threads);
    world::GenPipeline pipeline(
        workers, generator, [](void* to, i32 x, i32 z, world::GenChunk* g) { (*static_cast<Chunks*>(to))[{x, z}].reset(g); },
        &out);
    for (i32 i = 0; i < side * side; ++i) {
        const i32 at = backwards ? side * side - 1 - i : i;
        pipeline.request(x0 + at % side, z0 + at / side, static_cast<u64>(i));
    }
    while (pipeline.waiting() != 0) {
        workers.kick();
        if (workers.poll() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    pipeline.stop();
    workers.drain();
    return out;
}
u32 row_of(std::string_view placed) {
    return static_cast<u32>(std::ranges::find(ft::kPlacedNames, placed) - ft::kPlacedNames.begin());
}

}  // namespace

TEST(PackBiomesOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_biomes(jar.reading(), made);
    expect_the_jars(made, 0);
    // (And nothing was laid beside what is there: the lists are the jar's, one after the other.)
    EXPECT_EQ(made.rows.made_for(ft::kBiomeSteps).size(), +biome::kCount);
}
TEST(PackBiomesOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"worldgen/biome"});
    Once made;
    read_biomes(twice.reading(), made);
    expect_the_jars(made, biome::kCount);
}

// Without a pack that says anything of them nothing is read, and nobody has rows.
TEST_F(PackBiomes, NobodyReadsThemUnasked) {
    put("a", {"x/recipe/none.json"}, "");
    const Resources files = laid({});
    const Numbers numbers;
    const Compilation lines;
    Problems problems(files);
    read_biomes(Reading{files, numbers, problems, lines}, made);
    EXPECT_TRUE(made.rows.patches().empty());
}

TEST_F(PackBiomes, ABiomeHasItsRows) {
    ASSERT_EQ(
        of("{\"has_precipitation\":false,\"temperature\":-0.7,\"temperature_modifier\":\"frozen\",\"downfall\":0.4,"
           "\"effects\":{\"water_color\":4159204,\"grass_color\":[1.0,0.5,0.0],\"grass_color_modifier\":\"swamp\"},"
           "\"carvers\":\"canyon\",\"features\":[[\"lake_lava_surface\",\"minecraft:lake_lava_underground\"],[],[\"ice_spike\"]],"
           "\"attributes\":{\"gameplay/creature_world_gen_spawn_probability\":0.25}}"),
        "");
    ASSERT_TRUE(biome::has(kMine));
    EXPECT_EQ(wg::kBiomeTemperature[kMine].temperature, -0.7f);
    EXPECT_EQ(wg::kBiomeTemperature[kMine].frozen, 1);
    EXPECT_EQ(wg::kBiomeTemperature[kMine].has_precipitation, 0);
    ASSERT_EQ(worldgen::steps_of(kMine), 3u);
    const auto step = [](u32 s) {
        const auto its = worldgen::features_of(kMine, s);
        return std::vector<u16>(its.begin(), its.end());
    };
    EXPECT_EQ(step(0), (std::vector<u16>{static_cast<u16>(row_of("minecraft:lake_lava_surface")),
                                         static_cast<u16>(row_of("minecraft:lake_lava_underground"))}));
    EXPECT_EQ(step(1), std::vector<u16>{});
    EXPECT_EQ(step(2), std::vector<u16>{static_cast<u16>(row_of("minecraft:ice_spike"))});
    EXPECT_EQ(step(3), std::vector<u16>{});
    ASSERT_EQ(worldgen::carvers_of(kMine).size(), 1u);
    EXPECT_EQ(worldgen::carvers_of(kMine)[0], worldgen::carvers_of(biome::kPlains)[2]);  // (cave, cave_extra_underground, canyon)
    EXPECT_EQ(sp::kCreatureChance[kMine], 0.25f);
    for (const sp::List& list : sp::kSpawns[kMine]) EXPECT_EQ(list.count, 0u);
    EXPECT_EQ(env::kSays[kMine], env::kSaysNothing);

    // What a client is told: every field as its codec writes it, and what is as if it were not there is not.
    EXPECT_EQ(told("has_precipitation"), "0b");
    EXPECT_EQ(told("temperature"), "-0.7f");
    EXPECT_EQ(told("temperature_modifier"), "\"frozen\"");
    EXPECT_EQ(told("effects", "water_color"), "\"#3f76e4\"");
    EXPECT_EQ(told("effects", "grass_color"), "\"#ff7f00\"");
    EXPECT_EQ(told("effects", "grass_color_modifier"), "\"swamp\"");
    EXPECT_EQ(told("effects", "foliage_color"), "nothing");
    EXPECT_EQ(told("carvers"), "nothing");
    EXPECT_EQ(told("features"), "nothing");
    EXPECT_EQ(told("attributes"), "{}");  // (something is said, and it is all the server's)
    ASSERT_EQ(of(biome_of("")), "");
    EXPECT_EQ(told("attributes"), "nothing");
    EXPECT_EQ(told("temperature_modifier"), "nothing");
    EXPECT_EQ(told("effects"), "{water_color:\"#3f76e4\"}");
}

// Whoever keeps something by a biome of the jar's has nothing of one that a pack adds: no criterion asks for it (Game::Criteria::
// location, once a second of every player).
TEST_F(PackBiomes, NoCriterionOfTheJarsAsksForOne) {
    ASSERT_EQ(of(biome_of("")), "");
    EXPECT_FALSE(server::criteria::of_biome(biome::kMeadow).empty());
    for (const u32 b : {kMine, kMine + 1, 0xffffu, ~0u}) EXPECT_TRUE(server::criteria::of_biome(b).empty()) << b;
}

// One of the jar's that a pack says anew is the pack's, with the jar's number, and a client is told it whole.
TEST_F(PackBiomes, OneOfTheJarsMayBeSaidAnew) {
    put("a", {"minecraft/worldgen/biome/plains.json=" + biome_of("\"visual/sky_color\":\"#010203\"", "[]", "[[\"ice_spike\"]]")});
    read({"a"});
    ASSERT_TRUE(wrong.empty()) << wrong.begin()->first << ": " << wrong.begin()->second;
    EXPECT_EQ(biome::count(), +biome::kCount);
    EXPECT_TRUE(worldgen::carvers_of(biome::kPlains).empty());
    EXPECT_EQ(worldgen::steps_of(biome::kPlains), 1u);
    EXPECT_EQ(worldgen::steps_of(biome::kDesert), 11u);
    EXPECT_EQ(sp::kSpawns[biome::kPlains][sp::kCreature].count, 0u);
    EXPECT_NE(sp::kSpawns[biome::kDesert][sp::kCreature].count, 0u);
    EXPECT_EQ(worldgen::bone_meal_features(biome::kPlains), 0u);
    EXPECT_NE(worldgen::bone_meal_features(biome::kForest), 0u);
    ASSERT_EQ(made.told[biome::kRegistry].size(), 1u);
    EXPECT_EQ(made.told[biome::kRegistry][0].number, +biome::kPlains);
}

TEST_F(PackBiomes, FeaturesAndCarversMayBeATags) {
    put("a", {"x/worldgen/biome/mine.json=" + biome_of("", "\"#x:deep\"", "[\"#x:some\",[\"ice_patch\"],\"#x:none\"]"),
              "x/tags/worldgen/carver/deep.json={\"values\":[\"canyon\",\"cave\"]}",
              "x/tags/worldgen/placed_feature/some.json={\"values\":[\"ice_spike\",\"blue_ice\",\"desert_well\"]}",
              "x/tags/worldgen/placed_feature/none.json={\"values\":[]}"});
    read({"a"});
    ASSERT_TRUE(wrong.empty()) << wrong.begin()->first << ": " << wrong.begin()->second;
    ASSERT_EQ(worldgen::carvers_of(kMine).size(), 2u);
    EXPECT_EQ(worldgen::carvers_of(kMine)[0], worldgen::carvers_of(biome::kPlains)[2]);
    EXPECT_EQ(worldgen::carvers_of(kMine)[1], worldgen::carvers_of(biome::kPlains)[0]);
    ASSERT_EQ(worldgen::steps_of(kMine), 3u);
    const auto first = worldgen::features_of(kMine, 0);
    ASSERT_EQ(first.size(), 3u);  // (in the tag's own order)
    EXPECT_EQ(first[0], row_of("minecraft:ice_spike"));
    EXPECT_EQ(first[1], row_of("minecraft:blue_ice"));
    EXPECT_EQ(first[2], row_of("minecraft:desert_well"));
    EXPECT_TRUE(worldgen::features_of(kMine, 2).empty());
}

// The two lists that go on without an element that is none; and a step that is none moves those behind it up.
TEST_F(PackBiomes, WhatIsNoFeatureIsLeftOutAndTheRestIsThere) {
    ASSERT_EQ(of(biome_of("", "[5,\"cave\",{\"type\":\"x:none\"}]",
                          "[[\"ice_spike\",7,\"blue_ice\"],\"ice_patch\",{},[\"desert_well\"]]")),
              "");
    EXPECT_EQ(worldgen::carvers_of(kMine).size(), 1u);
    ASSERT_EQ(worldgen::steps_of(kMine), 2u);
    EXPECT_EQ(worldgen::features_of(kMine, 0).size(), 2u);
    ASSERT_EQ(worldgen::features_of(kMine, 1).size(), 1u);
    EXPECT_EQ(worldgen::features_of(kMine, 1)[0], row_of("minecraft:desert_well"));
}

TEST_F(PackBiomes, WhatIsWrongIsNamed) {
    const auto expect = [&](const std::string& json, const std::string& why) {
        const std::string said = of(json);
        EXPECT_NE(said.find(why), std::string::npos) << json << "\n  says: " << said;
    };
    expect("[]", "Not a JSON object");
    expect("{}", "No key has_precipitation");
    // (Codec.FLOAT takes what is beyond a float.)
    EXPECT_EQ(of("{\"has_precipitation\":true,\"temperature\":1e39,\"downfall\":-1e39,\"effects\":{\"water_color\":0},"
                 "\"carvers\":[],\"features\":[]}"),
              "");
    EXPECT_EQ(wg::kBiomeTemperature[kMine].temperature, kMostFloat);
    expect(biome_of("", "[\"x:none\"]"), "Failed to get element x:none from registry minecraft:worldgen/carver");
    expect(biome_of("", "7"), "carvers: ");
    expect(biome_of("", "[]", "[[\"ice_spike\",\"x:none\"]]"),
           "Failed to get element x:none from registry minecraft:worldgen/placed_feature");
    expect(biome_of("", "[]", "[\"#x:none\"]"), "Missing tag: 'x:none' in 'minecraft:worldgen/placed_feature'");
    expect(biome_of("", "[]", "{}"), "features: Not a json array");
    // Biome.validateRegistry: a chunk to either side of its own is as far as what grows for it may stand.
    const auto placed = [&](const std::string& placement) {
        return biome_of("", "[]", R"([[{"feature":{"type":"no_op"},"placement":[)" + placement + "]}]]");
    };
    const std::string in_square = R"({"type":"in_square"})", further = R"({"type":"offset","x":1,"y":0,"z":0})";
    EXPECT_EQ(of(placed(in_square + "," + in_square)), "");
    EXPECT_EQ(of(placed(in_square + R"(,{"type":"cuboid","xz_size":16,"y_size":16})")), "");
    EXPECT_EQ(of(placed(R"({"type":"offset","x":-16,"y":0,"z":{"type":"uniform","min_inclusive":-3,"max_inclusive":16}})")), "");
    expect(placed(in_square + "," + in_square + "," + further + "," + further), "must be at most [-16, 31]");
    expect(placed(R"({"type":"offset","x":-16,"y":0,"z":0},{"type":"offset","x":0,"y":0,"z":-1})"), "must be at most [-16, 31]");
    // (A feature that cannot be read is left out, and the biome is one: no position is none of a list.)
    EXPECT_EQ(of(placed(R"({"type":"fixed_placement","positions":[]})")), "");
    EXPECT_TRUE(worldgen::steps_of(kMine) == 0 || worldgen::features_of(kMine, 0).empty());
    expect(biome_of("", "[]", "[]", ",\"temperature_modifier\":\"warm\""), "Unknown element name: warm");
    expect(biome_of("\"visual/none\":1"), "minecraft:environment_attribute]: minecraft:visual/none");
    expect(biome_of("\"gameplay/fast_lava\":true"),
           "The following attributes cannot be positional: [minecraft:gameplay/fast_lava]");
    expect(biome_of("\"visual/sky_color\":\"#010203\",\"minecraft:visual/sky_color\":\"#010203\""),
           "Duplicate entry for key: 'minecraft:visual/sky_color'");
    expect(biome_of("\"visual/sky_color\":null"), "(minecraft:visual/sky_color)");
    std::string many = "[";
    for (u32 i = 0; i < 256; ++i) many += i ? ",[]" : "[]";
    expect(biome_of("", "[]", many + "]"), "more of them than there is room for");
    many = "[";
    for (u32 i = 0; i < 255; ++i) many += i ? ",[]" : "[]";
    EXPECT_EQ(of(biome_of("", "[]", many + "]")), "");
    EXPECT_EQ(worldgen::steps_of(kMine), 255u);
}

// ---------------------------------------------------------------------------- attributes

TEST_F(PackBiomes, AttributesAreToldAsTheirCodecsWriteThem) {
    const struct {
        const char *name, *json, *told;
    } kSaid[] = {
        {"visual/sky_color", "\"#78A7ff\"", "\"#78a7ff\""},
        {"visual/sky_color", "7907327", "\"#78a7ff\""},
        {"visual/sky_color", "[1,0,0.5]", "\"#ff007f\""},
        {"visual/sky_color", "{\"modifier\":\"override\",\"argument\":255}", "\"#0000ff\""},
        {"visual/sky_color", "{\"modifier\":\"alpha_blend\",\"argument\":\"#80ffffff\"}",
         "{argument:\"#80ffffff\",modifier:\"alpha_blend\"}"},
        {"visual/sky_color", "{\"modifier\":\"multiply\",\"argument\":\"#808080\"}",
         "{argument:\"#808080\",modifier:\"multiply\"}"},
        {"visual/cloud_color", "{\"modifier\":\"multiply\",\"argument\":\"#40808080\"}",
         "{argument:\"#40808080\",modifier:\"multiply\"}"},
        {"visual/cloud_color", "[0,0,1,0.25]", "\"#3f0000ff\""},
        {"visual/sky_color", "[9000000,0,-0.001]", "\"#ff00ff\""},  // ("(int)Math.floor" ends at the greatest there is, "& 255")
        {"visual/fog_color", "{\"modifier\":\"blend_to_gray\",\"argument\":{\"brightness\":0.5,\"factor\":1}}",
         "{argument:{brightness:0.5f,factor:1.0f},modifier:\"blend_to_gray\"}"},
        {"visual/fog_start_distance", "-3", "-3.0f"},
        {"visual/fog_end_distance", "{\"modifier\":\"multiply\",\"argument\":-0.5}", "{argument:-0.5f,modifier:\"multiply\"}"},
        {"visual/fog_end_distance", "{\"modifier\":\"alpha_blend\",\"argument\":{\"value\":3,\"alpha\":0.5}}",
         "{argument:{alpha:0.5f,value:3.0f},modifier:\"alpha_blend\"}"},
        {"visual/fog_end_distance", "{\"modifier\":\"alpha_blend\",\"argument\":{\"value\":3}}",
         "{argument:3.0f,modifier:\"alpha_blend\"}"},
        {"visual/moon_phase", "\"new_moon\"", "\"new_moon\""},
        {"visual/default_dripstone_particle", "{\"type\":\"dripping_lava\"}", "{type:\"minecraft:dripping_lava\"}"},
        {"visual/ambient_particles", "[{\"particle\":{\"type\":\"ash\"},\"probability\":0.1}]",
         "[{particle:{type:\"minecraft:ash\"},probability:0.1f}]"},
        {"visual/ambient_particles", "{\"modifier\":\"append\",\"argument\":[]}", "{argument:[],modifier:\"append\"}"},
        {"audio/background_music", "{\"default\":{\"sound\":\"music.game\",\"min_delay\":1,\"max_delay\":2}}",
         "{default:{max_delay:2,min_delay:1,sound:\"minecraft:music.game\"}}"},
        // (A record all of whose fields may be left out is what anything is, before anybody looks for a modifier.)
        {"audio/background_music", "{\"modifier\":\"override\",\"argument\":{}}", "{}"},
        {"audio/ambient_sounds", "{\"loop\":{\"sound_id\":\"x:hum\"},\"additions\":[{\"sound\":\"x\",\"tick_chance\":0.5}]}",
         nullptr},
        {"audio/ambient_sounds",
         "{\"loop\":{\"sound_id\":\"x:hum\"},\"additions\":[{\"sound\":\"ambient.cave\",\"tick_chance\":0.5}],"
         "\"mood\":{\"sound\":\"ambient.cave\",\"tick_delay\":6000,\"block_search_extent\":8,\"offset\":2}}",
         "{additions:{sound:\"minecraft:ambient.cave\",tick_chance:0.5d},loop:{sound_id:\"x:hum\"},"
         "mood:{block_search_extent:8,offset:2.0d,sound:\"minecraft:ambient.cave\",tick_delay:6000}}"},
        {"audio/firefly_bush_sounds", "{\"modifier\":\"xor\",\"argument\":true}", "{argument:1b,modifier:\"xor\"}"},
        {"audio/music_volume", "0", "0.0f"},
        {"gameplay/piglins_zombify", "false", "0b"},
        // What is the server's own is told nobody, and is held to its codec all the same.
        {"gameplay/eyeblossom_open", "\"default\"", "nothing"},
        {"gameplay/villager_activity", "\"rest\"", "nothing"},
        {"gameplay/bed_rule", "{\"can_sleep\":\"always\",\"can_set_spawn\":\"never\",\"error_message\":\"no\"}", "nothing"},
        // ...and nullptr: it is none.
        {"gameplay/eyeblossom_open", "\"maybe\"", nullptr},
        {"gameplay/villager_activity", "\"minecraft:none\"", nullptr},
        {"gameplay/bed_rule", "{\"can_sleep\":\"always\"}", nullptr},
        {"visual/sky_color", "\"#78a7f\"", nullptr},
        {"visual/sky_color", "\"#78a7fg\"", nullptr},
        {"visual/sky_color", "\"#ff78a7ff\"", nullptr},
        {"visual/sky_color", "[1,2]", nullptr},
        {"visual/sky_color", "{\"modifier\":\"minimum\",\"argument\":1}", nullptr},
        {"visual/sky_color", "{\"modifier\":\"none\",\"argument\":1}", nullptr},
        {"visual/sky_color", "{\"argument\":1}", nullptr},
        {"visual/sky_color", "{\"modifier\":\"add\"}", nullptr},
        {"visual/fog_end_distance", "-1", nullptr},
        {"visual/fog_end_distance", "{\"modifier\":\"alpha_blend\",\"argument\":{\"value\":3,\"alpha\":1.5}}", nullptr},
        {"visual/moon_phase", "3", nullptr},
        {"visual/default_dripstone_particle", "{\"type\":\"none\"}", nullptr},
        {"visual/ambient_particles", "[{\"particle\":{\"type\":\"ash\"},\"probability\":1.1}]", nullptr},
        {"audio/background_music", "{\"default\":{\"sound\":\"music.game\",\"min_delay\":-1,\"max_delay\":2}}", nullptr},
        {"audio/music_volume", "1.5", nullptr},
        {"gameplay/piglins_zombify", "1", nullptr},
    };
    for (const auto& [name, json, expected] : kSaid) {
        SCOPED_TRACE(std::string(name) + ": " + json);
        const std::string why = of(biome_of("\"" + std::string(name) + "\":" + json));
        EXPECT_EQ(why.empty(), expected != nullptr) << why;
        if (expected && why.empty()) {
            EXPECT_EQ(told("attributes", "minecraft:" + std::string(name)), expected);
        }
    }
}

// A yes or a no that the game asks: what comes of the dimension's own no, and of its yes.
TEST_F(PackBiomes, WhatABiomeSaysStandsOverTheDimensionsWord) {
    const auto says = [&](const std::string& json) {
        EXPECT_EQ(of(biome_of("\"gameplay/snow_golem_melts\":" + json)), "");
        EXPECT_EQ(env::says(kMine, env::kAsksIncreasedFireBurnout, false), false);
        EXPECT_EQ(env::says(kMine, env::kAsksCanPillagerPatrolSpawn, true), true);
        return std::pair{env::says(kMine, env::kAsksSnowGolemMelts, false), env::says(kMine, env::kAsksSnowGolemMelts, true)};
    };
    const auto with = [&](const char* modifier, const char* argument) {
        return says("{\"modifier\":\"" + std::string(modifier) + "\",\"argument\":" + argument + "}");
    };
    using Both = std::pair<bool, bool>;
    EXPECT_EQ(says("true"), Both(true, true));
    EXPECT_EQ(says("false"), Both(false, false));
    EXPECT_EQ(with("and", "true"), Both(false, true));
    EXPECT_EQ(with("nand", "true"), Both(true, false));
    EXPECT_EQ(with("or", "true"), Both(true, true));
    EXPECT_EQ(with("nor", "false"), Both(true, false));
    EXPECT_EQ(with("xor", "true"), Both(true, false));
    EXPECT_EQ(with("xnor", "true"), Both(false, true));
    // (A biome that there is nothing of - one that a table does not reach - says nothing.)
    EXPECT_TRUE(env::says(~0u, env::kAsksSnowGolemMelts, true));
}

TEST_F(PackBiomes, TheChanceOfAHerdIsAlwaysOneThatEnds) {
    const auto chance = [&](const std::string& json) {
        EXPECT_EQ(of(biome_of("\"gameplay/creature_world_gen_spawn_probability\":" + json)), "");
        return sp::kCreatureChance[kMine];
    };
    EXPECT_EQ(chance("0"), 0.0f);
    EXPECT_EQ(chance("0.9999999"), 0.9999999f);
    EXPECT_EQ(chance("{\"modifier\":\"add\",\"argument\":0.25}"), 0.1f + 0.25f);
    EXPECT_EQ(chance("{\"modifier\":\"multiply\",\"argument\":1e30}"), 0.9999999f);
    EXPECT_EQ(chance("{\"modifier\":\"subtract\",\"argument\":5}"), 0.0f);
    EXPECT_EQ(chance("{\"modifier\":\"maximum\",\"argument\":0.5}"), 0.5f);
    EXPECT_NE(of(biome_of("\"gameplay/creature_world_gen_spawn_probability\":1")), "");
}

// A name that is there twice is the last (JsonObject.add), wherever a map is read.
TEST_F(PackBiomes, OfTwoOfANameTheLastCounts) {
    ASSERT_EQ(of(biome_of("\"visual/sky_color\":\"#010203\",\"visual/fog_color\":\"#040506\",\"visual/sky_color\":\"#070809\"")),
              "");
    EXPECT_EQ(told("attributes", "minecraft:visual/sky_color"), "\"#070809\"");
    EXPECT_EQ(told("attributes", "minecraft:visual/fog_color"), "\"#040506\"");
    const std::string zombie = "{\"type\":\"zombie\",\"count\":1,\"weight\":7}",
                      husk = "{\"type\":\"husk\",\"count\":1,\"weight\":9}";
    ASSERT_EQ(
        of(biome_of(
            "\"gameplay/natural_mob_spawns\":{\"spawns_by_category\":{\"monster\":[" + zombie + "],\"ambient\":[],\"monster\":[" +
            husk +
            "]},\"spawn_costs\":{\"husk\":{\"energy_budget\":1,\"charge\":1},\"husk\":{\"energy_budget\":2,\"charge\":3}}}")),
        "");
    ASSERT_EQ(sp::kSpawns[kMine][sp::kMonster].count, 1u);
    EXPECT_EQ(sp::kSpawns[kMine][sp::kMonster].total, 9u);
    ASSERT_EQ(sp::kCostsOf[kMine].count, 1u);
    EXPECT_EQ(sp::kCosts[sp::kCostsOf[kMine].first].charge, 3.0);
}

// ---------------------------------------------------------------------------- what spawns

// WeightedListInt has no equals: two lists that are written alike are two, and one that is drawn otherwise is what it says.
TEST_F(PackBiomes, CountsThatAreWeighedAreNoOneElses) {
    const auto with = [](const std::string& count) { return "{\"type\":\"zombie\",\"count\":" + count + ",\"weight\":1}"; };
    const std::string weighed = "{\"type\":\"weighted_list\",\"distribution\":[{\"data\":2,\"weight\":1}]}",
                      low = "{\"type\":\"biased_to_bottom\",\"min_inclusive\":1,\"max_inclusive\":9}";
    ASSERT_EQ(of(biome_of(spawns(with(weighed) + "," + with(weighed) + "," + with(low) + "," + with(low)))), "");
    const sp::Entry* const e = &sp::kEntries[sp::kSpawns[kMine][sp::kMonster].first];
    EXPECT_NE(e[0].count, e[1].count);
    EXPECT_NE(e[0].count, 0);
    EXPECT_EQ(e[2].count, e[3].count);
}

TEST_F(PackBiomes, WhatSpawnsIsARowEach) {
    ASSERT_EQ(of(biome_of(spawns(
                  "{\"type\":\"zombie\",\"count\":3,\"weight\":70000},"
                  "{\"type\":\"item\",\"count\":{\"type\":\"uniform\",\"min_inclusive\":2,\"max_inclusive\":5},\"weight\":0},"
                  "{\"type\":\"x:none\",\"count\":1,\"weight\":1},"
                  "{\"type\":\"skeleton\",\"count\":{\"type\":\"biased_to_bottom\",\"min_inclusive\":1,\"max_inclusive\":9},"
                  "\"weight\":4},{\"type\":\"creeper\",\"count\":2000000000,\"weight\":1}",
                  "\"zombie\":{\"energy_budget\":0.5,\"charge\":-2},\"minecraft:ghast\":{\"energy_budget\":1,\"charge\":3}"))),
              "");
    const sp::List& monsters = sp::kSpawns[kMine][sp::kMonster];
    ASSERT_EQ(monsters.count, 4u);  // (one is of no type there is: it is left out, and the log has it)
    EXPECT_EQ(monsters.total, 70005u);
    const sp::Entry* const e = &sp::kEntries[monsters.first];
    EXPECT_EQ(e[0].type, +entity_type::kZombie);
    EXPECT_EQ(e[0].weight, 70000);
    EXPECT_EQ(e[0].min, 3);
    EXPECT_EQ(e[0].max, 3);
    EXPECT_EQ(e[1].type, +entity_type::kPig);
    EXPECT_EQ(e[1].min, 2);
    EXPECT_EQ(e[1].max, 5);  // "MISC ? PIG : type"
    ASSERT_NE(server::spawn_counts, nullptr);
    ASSERT_NE(e[2].count, 0);
    const Draws zeroes{nullptr, [](void*, i32) { return 0; }, [](void*) { return 0.0f; }, [](void*) { return 0.0; }};
    EXPECT_EQ(server::spawn_count(e[0], zeroes), 3);
    EXPECT_EQ(server::spawn_count(e[1], zeroes), 2);
    EXPECT_EQ(server::spawn_count(e[2], zeroes), 1);
    EXPECT_EQ(server::spawn_count(e[3], zeroes), server::kMostAtATime);
    const sp::Costs& costs = sp::kCostsOf[kMine];
    ASSERT_EQ(costs.count, 2u);
    EXPECT_EQ(sp::kCosts[costs.first].type, +entity_type::kZombie);
    EXPECT_EQ(sp::kCosts[costs.first].charge, -2.0);
    EXPECT_EQ(sp::kCosts[costs.first].budget, 0.5);
    EXPECT_EQ(sp::kCosts[costs.first + 1].type, +entity_type::kGhast);
    EXPECT_EQ(told("attributes"), "{}");
}

TEST_F(PackBiomes, WhatNothingComesOfIsRefused) {
    EXPECT_NE(of(biome_of("\"gameplay/natural_mob_spawns\":{\"spawns_by_category\":{}}")), "");  // (the costs have to be there)
    EXPECT_NE(of(biome_of("\"gameplay/natural_mob_spawns\":{\"spawns_by_category\":{\"beasts\":[]},\"spawn_costs\":{}}")), "");
    EXPECT_NE(of(biome_of("\"gameplay/natural_mob_spawns\":{\"spawns_by_category\":{\"monster\":{}},\"spawn_costs\":{}}")), "");
    EXPECT_NE(of(biome_of(spawns("", "\"x:none\":{\"energy_budget\":0.5,\"charge\":-2}"))), "");
    const std::string heavy = "{\"type\":\"zombie\",\"count\":1,\"weight\":2147483647}";
    EXPECT_EQ(of(biome_of(spawns(heavy))), "");
    EXPECT_NE(of(biome_of(spawns(heavy + ",{\"type\":\"zombie\",\"count\":1,\"weight\":1}"))), "");
    // A list of what weighs nothing is there, and nothing is drawn of it.
    EXPECT_EQ(of(biome_of(spawns("{\"type\":\"zombie\",\"count\":1,\"weight\":0}"))), "");
    EXPECT_EQ(sp::kSpawns[kMine][sp::kMonster].count, 1u);
    EXPECT_EQ(sp::kSpawns[kMine][sp::kMonster].total, 0u);
}

// ---------------------------------------------------------------------------- the order

// A biome of the overworld that has two features the other way round than its neighbours: no order, and it is named.
TEST_F(PackBiomes, BiomesThatDisagreeAreNamed) {
    put("a", {"minecraft/worldgen/biome/plains.json=" + biome_of("", "[]", "[[\"ice_spike\",\"blue_ice\"]]"),
              "minecraft/worldgen/biome/desert.json=" + biome_of("", "[]", "[[\"blue_ice\",\"ice_spike\"]]")});
    read({"a"});
    ASSERT_TRUE(wrong.empty());
    std::string why;
    EXPECT_FALSE(worldgen::biomes_are_whole(why));
    EXPECT_EQ(why, "Feature order cycle found, involved sources: [minecraft:plains, minecraft:desert]");
    // One of the jar's that a filter takes, and that the overworld is made of, is missed; one of no source is not.
    put("a", {}, "^worldgen/biome/desert.json$");
    read({"a"});
    EXPECT_FALSE(worldgen::biomes_are_whole(why));
    EXPECT_EQ(why, "Unbound values in registry ResourceKey[minecraft:root / minecraft:worldgen/biome]: [minecraft:desert]");
    put("a", {}, "^worldgen/biome/the_void.json$");
    read({"a"});
    EXPECT_TRUE(worldgen::biomes_are_whole(why)) << why;
    // ...and of a biome that no source has nobody asks which way round its features are.
    put("a", {"x/worldgen/biome/one.json=" + biome_of("", "[]", "[[\"ice_spike\",\"blue_ice\"]]"),
              "x/worldgen/biome/two.json=" + biome_of("", "[]", "[[\"blue_ice\",\"ice_spike\"]]")});
    read({"a"});
    EXPECT_TRUE(worldgen::biomes_are_whole(why)) << why;
}

// What a pack's biome places is in the ground: plains with the boulders of an old taiga. And a chunk of theirs is the same
// whoever makes it, one worker or five, and in whichever order it is asked for.
TEST_F(PackBiomes, AChunkOfAPacksBiomeIsAFunctionOfItsPlace) {
    constexpr i64 kSeed = 20261123;
    constexpr i32 kSide = 6;
    i32 cx = 0, cz = 0;
    usize before = 0;
    const auto stones_in = [](const Chunks& chunks) {
        const std::string_view kStone = "minecraft:mossy_cobblestone";
        usize out = 0;
        for (const auto& [at, chunk] : chunks)
            for (u32 s = 0; s < chunk->sections_count; ++s) {
                world::BlockState states[4096];
                chunk->sections[s].unpack(states);
                for (const world::BlockState state : states) out += world::block_name(world::block_of(state)) == kStone;
            }
        return out;
    };
    {
        worldgen::NoiseGenerator generator(kSeed, 0);
        worldgen::BiomeSearch search;
        search.y = 64;
        search.wanted.set(biome::kPlains);
        while (!search.done) generator.locate_biome(search);
        ASSERT_TRUE(search.found);
        cx = search.at[0] >> 4, cz = search.at[2] >> 4;
        before = stones_in(made_by(generator, cx, cz, kSide, 5, false));
    }
    put("a", {"minecraft/worldgen/biome/plains.json=" +
              biome_of("", "[]", "[[],[],[\"forest_rock\"],[],[],[],[],[],[],[],[\"freeze_top_layer\"]]")});
    read({"a"});
    ASSERT_TRUE(wrong.empty());
    std::string why;
    ASSERT_TRUE(worldgen::biomes_are_whole(why)) << why;
    worldgen::NoiseGenerator generator(kSeed, 0);
    const Chunks one = made_by(generator, cx, cz, kSide, 1, false), five = made_by(generator, cx, cz, kSide, 5, true);
    EXPECT_GT(stones_in(one), before);
    ASSERT_EQ(one.size(), five.size());
    for (const auto& [at, chunk] : one) {
        const world::GenChunk& other = *five.at(at);
        SCOPED_TRACE("chunk " + std::to_string(at.first) + ", " + std::to_string(at.second));
        for (u32 s = 0; s < chunk->sections_count; ++s) {
            world::BlockState mine[4096], theirs[4096];
            chunk->sections[s].unpack(mine), other.sections[s].unpack(theirs);
            ASSERT_TRUE(std::equal(std::begin(mine), std::end(mine), std::begin(theirs))) << "section " << s;
        }
        EXPECT_EQ(chunk->marks, other.marks);
        EXPECT_EQ(chunk->tags, other.tags);
    }
}

// The word of what packs say of generation: of the biomes' files, and of the tags that generation goes by, whoever says them.
// None where it is the jar's word, and nobody else's tags are in it.
TEST_F(PackBiomes, TheWordOfGenerationIsOfFilesAndOfTags) {
    const auto word = [&](const Strings& on) {
        const std::unique_ptr<Run> its = (tables.undo(), registries.reset(), run(on));
        const Resources files = laid(on);
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        const std::shared_ptr<const proto::Tags> tags = read_tags(&files, numbers, nullptr);
        const Reading reading{files, numbers, problems, lines, nullptr, tags.get()};
        return fingerprint(&reading, {});  // (and of no templates: structures_test.cpp)
    };
    put("none", {"x/recipe/a.json", "x/tags/block/mine.json={\"values\":[\"stone\"]}",
                 "minecraft/tags/item/planks.json={\"values\":[\"stick\"]}",
                 "minecraft/tags/timeline/in_overworld.json={\"replace\":true,\"values\":[]}"});
    EXPECT_EQ(word({"none"}), "");
    put("stone", {"minecraft/tags/block/base_stone_overworld.json={\"values\":[\"obsidian\"]}"});
    put("glass", {"minecraft/tags/block/base_stone_overworld.json={\"values\":[\"glass\"]}"});
    put("code", {"minecraft/tags/block/features_cannot_replace.json={\"values\":[\"dirt\"]}"});
    put("set", {"minecraft/tags/block/sculk_growth_inhibitors.json={\"values\":[\"dirt\"]}"});  // (ft::kTagSets)
    put("biome", {"x/worldgen/biome/mine.json=" + biome_of("")});
    put("other", {"x/worldgen/biome/mine.json=" + biome_of("", "[]", "[[]]")});
    std::set<std::string> all;
    for (const char* name : {"stone", "glass", "code", "set", "biome", "other"}) {
        const std::string one = word({name});
        EXPECT_EQ(one.size(), 16u) << name;
        EXPECT_EQ(one, word({name})) << name;
        EXPECT_TRUE(all.insert(one).second) << name;
    }
    EXPECT_TRUE(all.insert(word({"stone", "biome"})).second);
    // (A tag that says what the jar says is the jar's.)
    put("same", {"minecraft/tags/block/features_cannot_replace.json={\"values\":[]}"});
    EXPECT_EQ(word({"same"}), "");
    const proto::Tags& jar = proto::Tags::of_the_jar();
    for (const auto& [registry, name] : tags_of_generation())
        EXPECT_NE(jar.find(registry, name), nullptr) << registry << " " << name;
}
