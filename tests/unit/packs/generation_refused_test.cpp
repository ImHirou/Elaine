// SPDX-License-Identifier: GPL-3.0-or-later
// What keeps a server from starting: a file that worlds are made by in which something is wrong, said of that file in vanilla's
// words (its codecs', where they have some) - and what vanilla has no word for, for it would take for ever or all the memory
// there is.
#include <yyjson.h>

#include <string>
#include <vector>

#include "numbers.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/carvers.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/world_rows.hpp"
#include "worldgen/biomes.hpp"
#include "worldgen/carver.hpp"

#include PROTO_GEN_WORLDGEN_HPP

using namespace pack_numbers;

namespace {

struct GenerationRefused : PackNumbers {
    // What is wrong with a pack of these files: "worldgen/noise x:n: ...", or with no name where it is no one file's.
    Strings wrong(const Strings& files) {
        put("one", files);
        const auto registries = run({"one"});
        const Resources all = laid({"one"});
        const Numbers numbers;
        Problems problems(all);
        const Compilation lines;
        const Reading reading{all, numbers, problems, lines};
        Once made;
        read_generation(reading, made);
        read_carvers(reading, made);
        Strings out;
        for (const Problems::Wrong& w : problems.all()) out.push_back(w.folder + " " + w.id + ": " + w.what);
        return out;
    }
    // One thing is, and it is said so: of what, and what (some of it).
    void expect(const std::string& file, const std::string& of, const std::string& what, Strings others = {}) {
        others.push_back(file);
        const Strings its = wrong(others);
        ASSERT_EQ(its.size(), 1u) << file << (its.empty() ? ": nothing is wrong" : ": " + its[0] + ", and more");
        EXPECT_TRUE(its[0].starts_with(of) && its[0].find(what) != std::string::npos) << file << "\n  says " << its[0];
    }
};

// The overworld's settings with these of its own.
std::string settings(const std::string& density, const std::string& rule = R"({"type":"block","result_state":"stone"})",
                     const std::string& noise = R"({"min_y":-64,"height":384})",
                     const std::string& more = R"("spawn_target":[])") {
    return R"(minecraft/worldgen/noise_settings/overworld.json={"noise":)" + noise +
           R"(,"default_fluid":"water","noise_router":{"temperature":0,"vegetation":0,"continents":0,)"
           R"("erosion":0,"depth":0,"ridges":0,"chunk_surface_level":0,"final_density":)" +
           density + R"(},"material_rule":)" + rule + "," + more +
           R"(,"sea_level":63,"disable_mob_generation":false,"legacy_random_source":false})";
}
std::string cave(const std::string& y, const std::string& more = R"("probability":0.5,"count":2)",
                 const std::string& thickness = "2.0") {
    return R"({"type":"cave",)" + (y.empty() ? "" : "\"y\":" + y + ",") + more + R"(,"thickness":)" + thickness +
           R"(,"room_vertical_radius_multiplier":0.8,"horizontal_radius_multiplier":1.0,)"
           R"("vertical_radius_multiplier":1.0,"floor_level":-0.5})";
}

constexpr char kSettings[] = "worldgen/noise_settings ", kFunction[] = "worldgen/density_function x:f: ",
               kNoise[] = "worldgen/noise x:n: ", kRule[] = "worldgen/material_rule x:r: ",
               kCondition[] = "worldgen/material_condition x:c: ", kCarver[] = "worldgen/carver x:k: ";

}  // namespace

// What all of the below is but for one thing.
TEST_F(GenerationRefused, NothingIsWrongWithWhatIsRight) {
    const Strings its = wrong(
        {"x/worldgen/density_function/f.json={\"type\":\"abs\",\"input\":0.5}", "x/worldgen/density_function/g.json=1.5",
         "x/worldgen/noise/n.json={\"base_octave\":-3}",
         R"(x/worldgen/material_rule/r.json={"type":"condition","if_true":"x:c","then_run":{"type":"block","result_state":"dirt"}})",
         R"(x/worldgen/material_condition/c.json={"type":"steep"})", "x/worldgen/carver/k.json=" + cave(R"({"absolute":30})"),
         settings(R"({"type":"add","left":"x:f","right":{"type":"noise","noise":"x:n","xz_scale":1,"y_scale":1}})", "\"x:r\"")});
    EXPECT_TRUE(its.empty()) << its[0];
}

TEST_F(GenerationRefused, AFunctionThatIsNone) {
    const auto of = [&](const std::string& text, const std::string& what) {
        expect("x/worldgen/density_function/f.json=" + text, kFunction, what);
    };
    of(R"("overworld/base_3d_noise")", "Not a JSON object: \"overworld/base_3d_noise\"");  // (a file is no name of another)
    of(R"({"type":"nonsense"})",
       "Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/density_function_type]: minecraft:nonsense");
    of(R"({"type":"x:abs","input":1})", "minecraft:worldgen/density_function_type]: x:abs");
    of(R"({"input":1})", "No key type");
    of("2000000", "Value outside of range [-1000000.0:1000000.0]");
    of(R"({"type":"abs"})", "No key input");
    of(R"({"type":"abs","input":"x:nobody"})",
       "Failed to get element x:nobody from registry minecraft:worldgen/density_function");
    of(R"({"type":"abs","input":[1]})", "Not a JSON object");
    of(R"({"type":"noise","noise":"x:nobody","xz_scale":1,"y_scale":1})",
       "Failed to get element x:nobody from registry minecraft:worldgen/noise");
    of(R"({"type":"clamp","input":1,"min":2,"max":1})", "min (2) must be less than or equal to max (1)");
    of(R"({"type":"gradient","axis":"w","from_coordinate":0,"to_coordinate":1,"from_value":0,"to_value":1})",
       "Unknown element name: w");
    of(R"({"type":"gradient","axis":"y","from_coordinate":7,"to_coordinate":7,"from_value":0,"to_value":1})",
       "from_coordinate cannot be equal to to_coordinate");
    of(R"({"type":"interpolated","input":1,"cell_size_xz":4,"cell_size_y":8})",  // (as 26.3 had it)
       "minecraft:worldgen/density_function_type]: minecraft:interpolated");
    of(in_cells("1", 0, 8), "outside of range [1:64] (cell_size)");
    of(in_cells("1", 4, 65), "outside of range [1:64] (cell_size)");
    of(R"({"type":"upscale","input":1,"x":{"mode":"interpolate_linear","cell_size":4},"y":{"mode":"interpolate_linear","cell_size":4}})",
       "No key z");
    of(R"({"type":"upscale","input":1,"x":{"mode":"round","cell_size":4}})", "round");
    of(R"({"type":"domain_warp","input":1})", "At least one of offset_x, offset_y, or offset_z must be specified");
    of(R"({"type":"gradient","axis":"x","from_coordinate":{"absolute":0},"to_coordinate":1,"from_value":0,"to_value":1})",
       "Cannot use vertical anchor for x axis");
    of(R"({"type":"gradient","axis":"y","from_coordinate":{"absolute":0,"below_top":0},"to_coordinate":1,"from_value":0,"to_value":1})",
       "(from_coordinate)");
    of(R"({"type":"interval_select","input":1,"thresholds":[],"functions":[1]})", "List is too short: 1");
    of(R"({"type":"interval_select","input":1,"thresholds":[1,2],"functions":[1,2]})",
       "Expected 1 thresholds for 2 functions, but got 2");
    of(R"({"type":"interval_select","input":1,"thresholds":[2,1],"functions":[1,2,3]})", "Thresholds must be in ascending order");
    of(R"({"type":"spline","spline":{"coordinate":1,"points":[]}})", "List must have contents");
    of(R"({"type":"old_blended_noise","xz_scale":0,"y_scale":1,"xz_factor":80,"y_factor":160,"smear_scale_multiplier":8})",
       "xz_scale");
}

TEST_F(GenerationRefused, ANoiseThatIsNone) {
    const auto of = [&](const std::string& text, const std::string& what) {
        expect("x/worldgen/noise/n.json=" + text, kNoise, what);
    };
    of("{}", "No key base_octave");
    of(R"({"base_octave":40})", "outside of range [-32:32] (base_octave)");
    of(R"({"base_octave":-3,"octave_count":33})", "outside of range [1:32] (octave_count)");
    of(R"({"base_octave":-3,"octave_count":2,"amplitude_modifiers":[1]})", "Expected 2 amplitude modifiers, got 1");
    of(R"({"base_octave":-3,"amplitude_modifiers":[-1]})", "outside of range [0.0:1000000.0]");
    of(R"({"base_octave":-3,"normalize":"new"})", "normalize");
}

TEST_F(GenerationRefused, SettingsThatAreNone) {
    const std::string of = std::string(kSettings) + "minecraft:overworld: ";
    const std::string stone = R"({"type":"block","result_state":"stone"})";
    expect(settings("0", stone, R"({"min_y":-64,"height":100})"), of, "height has to be a multiple of 16 (noise)");
    expect(settings("0", stone, R"({"min_y":-60,"height":96})"), of, "min_y has to be a multiple of 16 (noise)");
    expect(settings("0", stone, R"({"min_y":2016,"height":32})"), of, "min_y + height cannot be higher than: 2032 (noise)");
    expect(settings("0", stone, R"({"min_y":0,"height":4080})"), of, "outside of range [0:4064] (height)");
    expect(settings("0", R"({"type":"block","result_state":"x:none"})"), of, "result_state");
    expect(settings("0", R"("x:none")"), of, "Failed to get element x:none from registry minecraft:worldgen/material_rule");
    expect(settings("0", R"({"type":"nonsense"})"), of, "minecraft:worldgen/material_rule_type]: minecraft:nonsense");
    expect(settings("0", stone, R"({"min_y":0,"height":16})", R"("spawn_target":[{"overworld/continents":[1,-1]}])"), of,
           "min > max");
    expect(settings("0", stone, R"({"min_y":0,"height":16})", R"("spawn_target":[{"x:none":0}])"), of,
           "Failed to get element x:none from registry minecraft:worldgen/density_function");
    expect(R"(minecraft/worldgen/noise_settings/nether.json={"noise":{"min_y":0,"height":128}})",
           std::string(kSettings) + "minecraft:nether: ", "No key default_fluid");
    // One that no world goes by is read as well: vanilla reads a registry whole.
    expect("x/worldgen/noise_settings/s.json={}", std::string(kSettings) + "x:s: ", "No key noise");
    // ...and a world whose settings a pack takes away has none.
    put("taken", {}, "worldgen/noise_settings/end.json");
    const auto registries = run({"taken"});
    const Resources all = laid({"taken"});
    const Numbers numbers;
    Problems problems(all);
    const Compilation lines;
    Once made;
    read_generation({all, numbers, problems, lines}, made);
    ASSERT_EQ(problems.all().size(), 1u);
    EXPECT_NE(problems.all()[0].what.find("there is no minecraft:end"), std::string::npos) << problems.all()[0].what;
}

TEST_F(GenerationRefused, ARuleOrAConditionThatIsNone) {
    const auto rule = [&](const std::string& text, const std::string& what) {
        expect("x/worldgen/material_rule/r.json=" + text, kRule, what);
    };
    const auto condition = [&](const std::string& text, const std::string& what) {
        expect("x/worldgen/material_condition/c.json=" + text, kCondition, what);
    };
    rule(R"({"type":"sequence"})", "No key sequence");
    rule(R"({"type":"condition","if_true":"x:none","then_run":{"type":"block","result_state":"stone"}})",
         "Failed to get element x:none from registry minecraft:worldgen/material_condition");
    rule(R"({"type":"block","result_state":"furnace[lit=perhaps]"})", "No block state");
    condition(R"({"type":"nonsense"})", "minecraft:worldgen/material_condition_type]: minecraft:nonsense");
    condition(R"({"type":"y_above","anchor":{"absolute":4000},"surface_depth_multiplier":0,"add_stone_depth":false})",
              "(anchor)");
    condition(
        R"({"type":"y_above","anchor":{"above_bottom":1,"below_top":1},"surface_depth_multiplier":0,"add_stone_depth":false})",
        "(anchor)");
}

TEST_F(GenerationRefused, ACarverThatIsNone) {
    const auto of = [&](const std::string& text, const std::string& what) {
        expect("x/worldgen/carver/k.json=" + text, kCarver, what);
    };
    of(R"({"type":"nonsense"})", "minecraft:worldgen/carver_type]: minecraft:nonsense");
    of(cave(""), "No key y");
    of(cave(R"({"absolute":30})", R"("probability":2,"count":1)"), "probability");
    of(cave(R"({"absolute":30})", R"("probability":1,"count":-1)"), "count");
    of(cave(R"({"absolute":30})", R"("probability":1,"count":100000000)"), "count");  // (vanilla would dig them, one by one)
}

// What digs in a biome is reckoned together (CarverArea::digging): how many caves begin, and how wide they are - of one that is
// wider than the world every step comes upon every chunk around.
TEST_F(GenerationRefused, ABiomeWithTooManyCaves) {
    const auto of = [&](i32 carvers, const std::string& thickness) {
        Strings files;
        std::string names;
        for (i32 i = 0; i < carvers; ++i) {
            const std::string name = "k" + std::to_string(i);
            files.push_back("x/worldgen/carver/" + name + ".json=" +
                            cave(R"({"absolute":30})",
                                 R"("probability":1,"count":{"type":"uniform","min_inclusive":0,"max_inclusive":10})",
                                 thickness));
            names += (i ? ",\"x:" : "\"x:") + name + "\"";
        }
        files.push_back(R"(minecraft/worldgen/biome/plains.json={"has_precipitation":true,"temperature":0.8,"downfall":0.4,)"
                        R"("effects":{"water_color":4159204},"features":[],"carvers":[)" +
                        names + "]}");
        put("one", files);
        const auto registries = run({"one"});
        const Resources all = laid({"one"});
        const Numbers numbers;
        Problems problems(all);
        const Compilation lines;
        const Reading reading{all, numbers, problems, lines};
        Once made;
        read_generation(reading, made), read_carvers(reading, made), read_biomes(reading, made);
        for (const Problems::Wrong& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
        if (made.generators) made.generators->put(made.rows);
        if (made.features) made.features->put(made.rows);
        made.carvers->put(made.rows);
        if (made.world) made.world->done();
        base::LiveTables tables;
        tables.apply(made.rows.patches());
        std::string why;
        const bool whole = worldgen::biomes_are_whole(why);
        EXPECT_EQ(whole, why.empty());
        return why;
    };
    EXPECT_EQ(of(5, "2.0"), "");
    for (const std::string& why : {of(1000, "2.0"), of(1, "9000")}) {
        EXPECT_TRUE(why.starts_with("What the carvers of minecraft:plains dig may take ")) << why;
        EXPECT_NE(why.find(", and a server has 1000 ms and 64 MiB for them"), std::string::npos) << why;
    }
    // (One that draws gaussians may go another way for each chunk of a square that asks for it: five of them are too many.)
    const std::string normal = R"({"type":"clamped_normal","mean":2,"deviation":1,"min":1,"max":2})";
    EXPECT_EQ(of(1, normal), "");
    EXPECT_TRUE(of(5, normal).starts_with("What the carvers of minecraft:plains dig may take "));
}

// ...and so is one of a pack's own, by its name.
TEST_F(GenerationRefused, ABiomeOfAPacksWithTooManyCaves) {
    Strings files{
        "x/worldgen/carver/k.json=" +
        cave(R"({"absolute":30})", R"("probability":1,"count":{"type":"uniform","min_inclusive":0,"max_inclusive":256})", "100")};
    for (i32 i = 0; i < 40; ++i)
        files.push_back("x/worldgen/biome/b" + std::to_string(i) +
                        R"(.json={"has_precipitation":true,"temperature":0.8,"downfall":0.4,"effects":{"water_color":4159204},)"
                        R"("features":[],"carvers":["x:k","x:k","x:k","x:k","x:k"]})");
    put("one", files);
    const auto registries = run({"one"});
    const Resources all = laid({"one"});
    const Numbers numbers;
    Problems problems(all);
    const Compilation lines;
    const Reading reading{all, numbers, problems, lines};
    Once made;
    Generators& generators = Generators::of(reading, made);
    read_carvers(reading, made), read_biomes(reading, made);
    for (const Problems::Wrong& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    constexpr std::string_view kSource = R"({"biome_source":{"type":"fixed","biome":"x:b39"}})";
    yyjson_doc* const doc = yyjson_read(kSource.data(), kSource.size(), 0);
    std::string why;
    Record in(reading, yyjson_doc_get_root(doc), nbt::Tag{}, why);
    proto::gen::worldgen::Preset preset = proto::gen::worldgen::jar::kPresets[0];
    EXPECT_TRUE(generators.sources.source(in, "biome_source", preset)) << why;
    generators.presets.push_back(preset);
    yyjson_doc_free(doc);
    generators.put(made.rows), made.carvers->put(made.rows);
    if (made.features) made.features->put(made.rows);
    if (made.world) made.world->done();
    base::LiveTables tables;
    tables.apply(made.rows.patches());
    EXPECT_FALSE(worldgen::biomes_are_whole(why));
    EXPECT_TRUE(why.starts_with("What the carvers of x:b39 dig may take ")) << why;
}

// What a world is made by has an end, or there is no world: it is said of the settings that ask for it.
TEST_F(GenerationRefused, WhatHasNoEnd) {
    const auto world = [&](const std::string& density, const std::string& what, Strings others = {},
                           const std::string& rule = R"({"type":"block","result_state":"stone"})") {
        expect(settings(density, rule), kSettings, what, std::move(others));
    };
    world(R"("x:f")", "It is made of itself", {R"(x/worldgen/density_function/f.json={"type":"abs","input":"x:f"})"});
    world(R"("x:f")", "It is made of itself",
          {R"(x/worldgen/density_function/f.json={"type":"abs","input":"x:g"})",
           R"(x/worldgen/density_function/g.json={"type":"add","left":1,"right":"x:f"})"});
    Strings deep;
    for (i32 i = 0; i < 1100; ++i)
        deep.push_back(
            "x/worldgen/density_function/d" + std::to_string(i) + R"(.json={"type":"abs","input":)" +
            (i == 0 ? R"({"type":"noise","noise":"surface","xz_scale":1,"y_scale":1})" : "\"x:d" + std::to_string(i - 1) + "\"") +
            "}");
    world(R"("x:d1099")", "more than a thousand functions one within the other", deep);
    // (And a curve within a curve is one within the other as well: eight files of a hundred and fifty.)
    Strings curves;
    for (i32 file = 0; file < 8; ++file) {
        std::string curve = R"({"coordinate":)" + (file == 0 ? "0.5" : "\"x:s" + std::to_string(file - 1) + "\"") +
                            R"(,"points":[{"location":0,"value":1,"derivative":1}]})";
        for (i32 i = 0; i < 150; ++i)
            curve = R"({"coordinate":0.5,"points":[{"location":0,"derivative":0,"value":)" + curve + "}]}";
        curves.push_back("x/worldgen/density_function/s" + std::to_string(file) + R"(.json={"type":"spline","spline":)" + curve +
                         "}");
    }
    world(R"("x:s7")", "more than a thousand functions one within the other", curves);
    curves.push_back(settings(R"("x:s5")"));
    for (const std::string& what : wrong(curves)) ADD_FAILURE() << what.substr(0, 200);
    // Each looks for the top of the one before, eight thousand blocks down: the third would look at it half a billion times.
    std::string search = R"({"type":"noise","noise":"surface","xz_scale":1,"y_scale":1})";
    for (i32 i = 0; i < 3; ++i)
        search =
            R"({"type":"find_top_surface","density":)" + search + R"(,"upper_bound":4000,"lower_bound":-4000,"cell_height":1})";
    world(search, "It takes longer to work out than a server has");
    world("0", "The material rule goes round in a circle",
          {R"(x/worldgen/material_rule/r.json={"type":"sequence","sequence":["x:r"]})"}, R"("x:r")");
    world("0", "The material condition goes round in a circle",
          {R"(x/worldgen/material_condition/c.json={"type":"not","invert":"x:c"})"},
          R"({"type":"condition","if_true":"x:c","then_run":{"type":"block","result_state":"stone"}})");
}

// ...and what a chunk of it takes, all together, has an end as well (worldgen/budget.hpp), and so has finding where it begins.
// What of it is dearest is named.
TEST_F(GenerationRefused, WhatTakesTooLong) {
    const std::string stone = R"({"type":"block","result_state":"stone"})";
    const auto all = [](const Strings& of) {
        std::string out;
        for (const std::string& one : of) out += (out.empty() ? "" : ",") + one;
        return "[" + out + "]";
    };
    const auto fine = [&](const Strings& files) {
        for (const std::string& what : wrong(files)) ADD_FAILURE() << what.substr(0, 400);
    };
    const auto too_long = [&](Strings files, const std::string& what, const std::string& of) {
        const std::string last = files.back();
        files.pop_back();
        expect(last, kSettings, what, files);
        expect(last, kSettings, of, files);
    };
    // A surface that asks sixty-four noises of each block of it; or one of them sixty-four times.
    const auto of_noises = [&](i32 noises) {
        Strings files, rules;
        for (i32 i = 0; i < 64; ++i) {
            if (i < noises)
                files.push_back("x/worldgen/noise/n" + std::to_string(i) + R"(.json={"base_octave":-32,"octave_count":32})");
            rules.push_back(R"({"type":"condition","if_true":{"type":"noise_threshold","noise":"x:n)" +
                            std::to_string(i % noises) + R"(","min_threshold":8,"max_threshold":9,"is_3d":true},"then_run":)" +
                            stone + "}");
        }
        files.push_back(settings("0", R"({"type":"sequence","sequence":)" + all(rules) + "}"));
        return files;
    };
    fine(of_noises(1));
    too_long(of_noises(64), "A chunk of it may take ", ", and a server has 1000 ms (material_rule)");
    // Rules that are cheap, but for how many they are: in one biome all of them - or each in another, of which a block is in one.
    const auto of_rules = [&](bool one_biome) {
        Strings rules;
        static constexpr const char* kBiomes[] = {"plains", "desert", "river", "ocean", "swamp", "taiga", "jungle", "savanna"};
        for (i32 i = 0; i < 4000; ++i)
            rules.push_back(R"({"type":"condition","if_true":{"type":"biome","biome_is":")" +
                            std::string(kBiomes[one_biome ? 0 : i % 8]) +
                            R"("},"then_run":{"type":"condition","if_true":{"type":"hole"},"then_run":)" + stone + "}}");
        return Strings{settings("0", R"({"type":"sequence","sequence":)" + all(rules) + "}")};
    };
    too_long(of_rules(true), "A chunk of it may take ", "(material_rule)");
    // Ore veins, twice as many with each file: what they are is kept of a whole chunk.
    Strings veins{
        R"(x/worldgen/material_rule/v0.json={"type":"ore_vein","density":0.5,"richness":0.5,"filler_gap":0,"raw_ore_chance":0,)"
        R"("ore_block":"stone","raw_ore_block":"stone","filler_block":"stone"})"};
    for (i32 i = 1; i <= 7; ++i) {
        const std::string last = "\"x:v" + std::to_string(i - 1) + "\"";
        veins.push_back("x/worldgen/material_rule/v" + std::to_string(i) + R"(.json={"type":"sequence","sequence":)" +
                        all({last, last}) + "}");
    }
    veins.push_back(settings("0", R"("x:v7")"));
    too_long(veins, "It has 128 ore veins, and there is room for 85", "(material_rule)");
    // A surface that is looked for from nobody knows where.
    const std::string noise = R"({"type":"noise","noise":"surface","xz_scale":1,"y_scale":1})";
    too_long({settings(R"({"type":"find_top_surface","density":{"type":"add","left":-100,"right":)" + noise +
                       R"(},"upper_bound":{"type":"reciprocal","input":{"type":"mul","left":0.001,"right":)" + noise +
                       R"(}},"lower_bound":-64,"cell_height":1})")},
             "It takes longer to work out than a server has", "(final_density)");
    // Where a world begins is looked for at nine hundred places: a function is asked once at each, however many points have it.
    Strings dear{R"(x/worldgen/noise/n.json={"base_octave":-32,"octave_count":32})",
                 R"(x/worldgen/density_function/d0.json={"type":"noise","noise":"x:n","xz_scale":1,"y_scale":1})"};
    for (i32 i = 1; i <= 10; ++i) {
        const std::string last = "\"x:d" + std::to_string(i - 1) + "\"";
        dear.push_back("x/worldgen/density_function/d" + std::to_string(i) + R"(.json={"type":"add","left":)" + last +
                       R"(,"right":{"type":"mul","left":1.5,"right":)" + last + "}}");
    }
    for (i32 i = 0; i < 8; ++i)
        dear.push_back("x/worldgen/density_function/s" + std::to_string(i) + R"(.json={"type":"add","left":)" +
                       std::to_string(i + 1) + R"(,"right":"x:d10"})");
    const auto of_points = [&](i32 points, i32 functions) {
        Strings files = dear, its;
        for (i32 i = 0; i < points; ++i)
            its.push_back("{\"x:s" + std::to_string(i % functions) + "\":" + std::to_string(i % 2) + "}");
        files.push_back(settings("0", stone, R"({"min_y":-64,"height":384})", R"("spawn_target":)" + all(its)));
        return files;
    };
    fine(of_points(400, 1));
    too_long(of_points(8, 8), "To find where it begins may take ", ", and a start has 5000 ms (spawn_target)");
}
