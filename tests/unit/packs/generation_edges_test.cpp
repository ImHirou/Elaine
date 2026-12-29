// SPDX-License-Identifier: GPL-3.0-or-later
// Worlds at the edge of what the quick ways may leave out: each of them once came out with another block than vanilla's, or
// never. They are made the quick ways and the plain one, which have to come to the same - or they are said to be none for the
// quick ways.
#include "../worldgen_twins.hpp"
#include "generation_worlds.hpp"
#include "worldgen/generator.hpp"

#include <chrono>
#include <cstdio>

using namespace generation_worlds;

namespace {

std::string number(double v) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", v);
    return text;
}
std::string noise(const std::string& name, double xz = 1, double y = 1) {
    return R"({"type":"noise","noise":")" + name + R"(","xz_scale":)" + number(xz) + R"(,"y_scale":)" + number(y) + "}";
}
std::string of_two(const char* type, const std::string& left, const std::string& right) {
    return std::string(R"({"type":")") + type + R"(","left":)" + left + R"(,"right":)" + right + "}";
}
std::string of_one(const char* type, const std::string& input) {
    return std::string(R"({"type":")") + type + R"(","input":)" + input + "}";
}
std::string clamped(const std::string& input, const char* min, const char* max) {
    return R"({"type":"clamp","input":)" + input + R"(,"min":)" + min + R"(,"max":)" + max + "}";
}
std::string cells(const std::string& input, i32 xz = 4, i32 y = 8) { return in_cells(input, xz, y); }
std::string choice(const std::string& input, const std::string& from, const std::string& to, const std::string& within,
                   const std::string& without) {
    return R"({"type":"range_choice","input":)" + input + R"(,"min_inclusive":)" + from + R"(,"max_exclusive":)" + to +
           R"(,"when_in_range":)" + within + R"(,"when_out_of_range":)" + without + "}";
}
std::string slice(const char* axis, i32 at, const std::string& input) {
    return std::string(R"({"type":"slice","axis":")") + axis + R"(","coordinate":)" + std::to_string(at) + R"(,"input":)" +
           input + "}";
}
std::string slope(i32 from, i32 to, double at_from, double at_to, const char* axis = "y") {
    return std::string(R"({"type":"gradient","axis":")") + axis + R"(","from_coordinate":)" + std::to_string(from) +
           R"(,"to_coordinate":)" + std::to_string(to) + R"(,"from_value":)" + number(at_from) + R"(,"to_value":)" +
           number(at_to) + "}";
}
const std::string kBeard = R"({"type":"beardifier"})", kStone = R"({"type":"block","result_state":"stone"})";

struct Settings {
    std::string density = "-1", level = "0", aquifers, rule = kStone, noise = R"({"min_y":-64,"height":384})";
    std::string source = kOverworldsBiomes;
    i32 sea = 63;

    std::string json() const {
        // (What no rule before it has made something of is stone: else it is air.)
        const std::string all = R"({"type":"sequence","sequence":[)" + rule + "," + kStone + "]}";
        return R"({"settings":{"noise":)" + noise + R"(,"default_fluid":"water","noise_router":{)" +
               R"("temperature":0,"vegetation":0,"continents":0,"erosion":0,"depth":0,"ridges":0,"chunk_surface_level":)" +
               level + R"(,"final_density":)" + density + R"(},"material_rule":)" + all + R"(,"spawn_target":[],"sea_level":)" +
               std::to_string(sea) + R"(,"disable_mob_generation":false,"legacy_random_source":false)" +
               (aquifers.empty() ? "" : R"(,"aquifers":)" + aquifers) + R"(},"biome_source":)" + source + "}";
    }
};
std::string aquifers(const std::string& barrier, const std::string& floodedness, const std::string& spread,
                     const std::string& level) {
    return R"({"barrier":)" + barrier + R"(,"fluid_level_floodedness":)" + floodedness + R"(,"fluid_level_spread":)" + spread +
           R"(,"lava":0,"exclusion":-1,"surface_level":)" + level + "}";
}
std::string vein(const std::string& filler, const std::string& density = cells(noise("ore_veininess"))) {
    return R"({"type":"ore_vein","density":)" + density + R"(,"richness":0.5,"filler_gap":)" + noise("ore_gap") +
           R"(,"ore_block":"iron_ore","raw_ore_block":"raw_iron_block","filler_block":")" + filler + R"(","raw_ore_chance":0.1})";
}
std::string in_turn(std::initializer_list<std::string> rules) {
    std::string all;
    for (const std::string& rule : rules) all += (all.empty() ? "" : ",") + rule;
    return R"({"type":"sequence","sequence":[)" + all + "]}";
}
std::string where(const std::string& condition, const std::string& block) {
    return R"({"type":"condition","if_true":)" + condition + R"(,"then_run":{"type":"block","result_state":")" + block + "\"}}";
}
const std::string kOverTheLevel = R"({"type":"above_preliminary_surface"})";
std::string below(i32 from, i32 to) {
    return R"({"type":"vertical_gradient","random_name":"x:g","true_at_and_below":{"absolute":)" + std::to_string(from) +
           R"(},"false_at_and_above":{"absolute":)" + std::to_string(to) + "}}";
}

struct Edge {
    const char* what;
    Settings its = {};
    bool quick = true;  // it may go the quick ways, and comes to the same; else it is said not to
    bool bent = false;  // with structures about
    u32 chunks = 4;
    i32 reach = 1000;
};

struct GenerationEdges : PackNumbers {
    void hold(const std::vector<Edge>& edges, i32 min_y = -64, i32 height = 384) {
        Worlds worlds(*this, {});
        std::vector<u32> presets;
        for (const Edge& e : edges) {
            std::string why;
            presets.push_back(worlds.add(e.its.json(), min_y, height, why));
            ASSERT_NE(presets.back(), ~0u) << e.what << ": " << why;
        }
        worlds.put();
        for (usize i = 0; i < edges.size(); ++i) {
            const Edge& e = edges[i];
            SCOPED_TRACE(e.what);
            const worldgen::NoiseWorld world(77, presets[i]), as_vanilla(77, presets[i], true);
            EXPECT_EQ(world.quick(), e.quick) << world.not_quick();
            if (!world.quick()) continue;
            worldgen_twins::Twins twins(world, as_vanilla);
            std::mt19937 random(9);
            for (u32 k = 0; k < e.chunks && !HasFailure(); ++k) {
                const i32 cx = worldgen_twins::between(random, -e.reach, e.reach),
                          cz = worldgen_twins::between(random, -e.reach, e.reach);
                twins.expect_same_chunk(random, cx, cz, e.bent);
                if (HasFailure()) ADD_FAILURE() << "in chunk " << cx << ", " << cz;
            }
            if (e.bent && !HasFailure()) twins.expect_same_square(random, -3, -3, height > 384 ? 2 : 4);
        }
    }
};

}  // namespace

// Under any sea that lies lower than -54 there is lava up to there: what is over the sea and over the ground may hold some.
TEST_F(GenerationEdges, LavaMayStandOverTheSea) {
    std::vector<Edge> edges;
    for (const i32 sea : {-60, -62, -64}) {
        Edge e{"a sea under -54"};
        e.its.sea = sea, e.its.level = "-90",
        e.its.aquifers = aquifers("0", noise("aquifer_fluid_level_floodedness"), "0", "-90");
        e.chunks = 8;
        edges.push_back(e);
    }
    hold(edges);
}

// What is laid in the depths in bulk is laid without a look at what it is: of blocks that are no stone nobody lays it so.
TEST_F(GenerationEdges, AVeinMayBeOfAnything) {
    std::vector<Edge> edges;
    for (const char* const filler : {"air", "water", "lava", "tuff"}) {
        Edge e{filler};
        e.its.density = cells(of_two("add", noise("cave_cheese"), slope(-64, 100, 1.0, -0.5))), e.its.level = "90";
        e.its.rule = in_turn({where(kOverTheLevel, "dirt"), where(below(0, 30), "deepslate"), vein(filler)});
        edges.push_back(e);
    }
    // (A cobweb is no floor of the ocean: of a column that is all depths the one heightmap has another height.)
    for (const bool by_vein : {true, false}) {
        Edge e{by_vein ? "a vein of cobwebs" : "a gradient of cobwebs"};
        e.its.density = cells(of_two("add", noise("cave_cheese"), slope(-64, 100, 1.0, -0.5))), e.its.level = "200";
        e.its.rule = in_turn({where(kOverTheLevel, "dirt"), where(below(0, 120), by_vein ? "deepslate" : "cobweb"),
                              vein(by_vein ? "cobweb" : "tuff")});
        edges.push_back(e);
    }
    hold(edges);
}

// A pillar of the eroded badlands stands over the top of the noise, where that ends under the world's: its veins are no cells.
TEST_F(GenerationEdges, APillarMayStandOverTheNoise) {
    std::vector<Edge> edges;
    for (const i32 top : {48, 96}) {
        Edge e{"pillars"};
        e.its.noise = R"({"min_y":-64,"height":)" + std::to_string(top + 64) + "}";
        e.its.source = R"({"type":"fixed","biome":"eroded_badlands"})";
        e.its.density = cells(of_two("add", noise("cave_cheese"), slope(-64, top + 20, 1.0, -0.8))), e.its.level = "120";
        e.its.rule = in_turn({where(kOverTheLevel, "terracotta"), vein("tuff")});
        e.chunks = 24;
        edges.push_back(e);
    }
    hold(edges);
}

// ...and a cave may be dug through it: where vanilla's aquifer has no answer over the noise (it ends the server) the block stays,
// up to the height that vanilla asks it no more, whichever way the chunk is made.
TEST_F(GenerationEdges, APillarOverTheNoiseIsDugAlike) {
    Edge e{"caves through pillars over the noise"};
    e.its.noise = R"({"min_y":-64,"height":128})";
    e.its.source = R"({"type":"fixed","biome":"eroded_badlands"})";
    e.its.density = cells(of_two("add", noise("cave_cheese"), slope(0, 90, 1.0, -0.5))), e.its.level = "35", e.its.sea = 61;
    e.its.aquifers =
        aquifers(noise("aquifer_barrier"), noise("aquifer_fluid_level_floodedness"), noise("aquifer_fluid_level_spread"), "35");
    e.its.rule = where(kOverTheLevel, "terracotta");
    e.chunks = 150;
    hold({e}, 0, 256);
}

// ...and its blocks are in none of the volumes that the veins were asked for: each is asked about by itself, and what a cache has
// of it then is what somebody else asked that cache for.
TEST_F(GenerationEdges, AVeinOfAPillarIsAskedAboutByItself) {
    put("one", {"x/worldgen/density_function/held.json=" + of_one("cache", cells(noise("ore_veininess")))});
    Worlds worlds(*this, {"one"});
    Settings its;
    its.source = R"({"type":"fixed","biome":"eroded_badlands"})";
    its.level = "60", its.rule = in_turn({where(kOverTheLevel, "terracotta"), vein("tuff", R"("x:held")")});
    std::string why;
    const std::string ground = cells(of_two("add", noise("cave_cheese"), slope(-64, 60, 1.0, -0.8)));
    its.density = ground;
    const u32 by_itself = worlds.add(its.json(), -64, 384, why);
    its.density = of_two("add", ground, of_two("mul", "0.001", R"("x:held")"));
    const u32 with_the_ground = worlds.add(its.json(), -64, 384, why);
    ASSERT_NE(with_the_ground, ~0u) << why;
    worlds.put();
    EXPECT_EQ(worldgen::NoiseWorld(7, by_itself).not_quick(), "");
    EXPECT_FALSE(worldgen::NoiseWorld(7, with_the_ground).quick());
}

// What structures add is a chunk's: no table of the world's heights has it, and no water that chunks share goes by it.
TEST_F(GenerationEdges, WhatStructuresAddIsAChunksOwn) {
    const std::string ground = cells(of_two("add", noise("cave_cheese"), slope(-64, 100, 0.3, -0.5)));
    Edge column{"a column of what they add"};
    column.its.density = of_two("add", ground, slice("x", 5, slice("z", 5, kBeard)));
    column.bent = true, column.reach = 0, column.chunks = 8;
    // (And added within cells, whose corners a chunk's neighbours have as well, with other structures about them: as
    // terralith's.)
    Edge corners{"what they add at the corners of cells"};
    corners.its.density = cells(of_two("add", of_two("add", noise("cave_cheese"), slope(-64, 100, 0.3, -0.5)), kBeard));
    corners.bent = true, corners.reach = 0;
    std::vector<Edge> edges{column, corners};
    for (u32 which = 0; which < 4; ++which) {
        Edge e{"aquifers by what they add", {}, false, true};
        const std::string bent = of_two("mul", "20", kBeard);
        e.its.density = ground, e.its.level = "90";
        e.its.aquifers =
            aquifers(which == 0 ? bent : "0", which == 1 ? bent : "0", which == 2 ? bent : "0", which == 3 ? bent : "90");
        edges.push_back(e);
    }
    hold(edges);
}

// Numbers that the rules of what a function can come to had wrong.
TEST_F(GenerationEdges, WhatRoundsIsLeftRoom) {
    std::vector<Edge> edges;
    // From one on a lerp is reckoned from the first of the two, and at one it is the other as it stands.
    Edge lerp{"a lerp from one on"};
    lerp.its.density = of_two("add", "-0.02",
                              R"({"type":"lerp","alpha":)" + slope(0, 384, 1, 1.00001) + R"(,"first":1000000,"second":)" +
                                  of_two("add", "0.03", cells(of_two("mul", "0.001", noise("cave_cheese")))) + "}");
    edges.push_back(lerp);
    // A nought by a nought, in a product that vanilla made of the division.
    for (const char* const by : {"0", "1e-39"}) {
        Edge e{"divided by next to nothing"};
        e.its.density = of_two("div", of_two("max", cells(noise("cave_cheese")), "0"), by);
        edges.push_back(e);
    }
    // Numbers of which the least step is no small part.
    for (const char* const tiny : {"1e-44", "3e-44", "2e-43", "1e-38"}) {
        Edge e{"next to nothing"};
        e.its.density = choice(cells(of_two("mul", tiny, clamped(noise("cave_cheese"), "0", "1"))), "0", "1", "1", "-1");
        edges.push_back(e);
    }
    // (Or numbers of which some are that small, here and there: a noise that is squared again and again.)
    for (const char* const scale : {"0.05", "0.08", "1"}) {
        std::string small = of_two("mul", scale, noise("cave_cheese"));
        for (i32 i = 0; i < 5; ++i) small = of_one("square", small);
        for (const auto& [xz, y] : {std::pair{4, 8}, {8, 4}}) {
            Edge e{"next to nothing here and there"};
            e.chunks = 2;
            e.its.density = choice(cells(small, xz, y), "0", "9", "1", "-1");
            edges.push_back(e);
        }
    }
    // A curve so steep that it runs over between two of its points, and two corners so far apart.
    for (const char* const steep : {"2e38", "-3e38", "1e39"}) {
        Edge e{"steep", {}, false};
        e.its.density =
            cells(of_two("add", "2",
                         clamped(R"({"type":"spline","spline":{"coordinate":)" + clamped(noise("cave_cheese"), "-1", "1") +
                                     R"(,"points":[{"location":-1,"value":0,"derivative":)" + steep +
                                     R"(},{"location":1,"value":0.5,"derivative":0}]}})",
                                 "-1", "1")));
        edges.push_back(e);
    }
    std::string big = of_two("mul", "3", of_one("sign", noise("cave_cheese")));
    for (i32 i = 0; i < 6; ++i) big = of_two("mul", "1000000", big);
    Edge far{"beyond the last number between two corners", {}, false};
    far.its.density = of_two("add", "2", clamped(cells(of_two("mul", "100", big)), "-1", "1"));
    edges.push_back(far);
    hold(edges);
}

// A cell from the bottom of the world to its top, as high as there are any: what its topmost blocks come to may round beyond the
// corner over them.
TEST_F(GenerationEdges, ACellMayBeAsHighAsTheWorld) {
    const double rise = 64 * 1.5002 * 1.1920928955078125e-7;
    const std::string flat = of_two("add", slope(0, 9, 0, 0, "x"), slope(0, 9, 0, 0, "z"));
    Edge e{"one cell"};
    e.its.noise = R"({"min_y":0,"height":64})";
    e.its.density = choice(cells(of_two("add", slope(0, 64, 1, 1 + rise), flat), 4, 64), "-1", number(1 + rise), "1", "-1");
    e.chunks = 1;
    hold({e}, 0, 64);
}

// The cells of a world are as small as the smallest that a function of it is interpolated in, and a larger one's hold some of
// those: a part of a cell is what fills that part of the whole one, each block of it by as many steps from its foot.
TEST_F(GenerationEdges, CellsMayLieWithinLargerOnes) {
    std::vector<Edge> edges;
    const auto part = [&](const char* of, double scale, i32 xz, i32 y) {
        return cells(of_two("mul", "0.37", noise(of, scale, 1.3 * scale)), xz, y);
    };
    static constexpr i32 kSizes[][2] = {{4, 4}, {4, 8}, {8, 4}, {8, 8}};
    for (u32 which = 0; which < 4; ++which) {
        Edge e{"cells within cells"};
        std::string all = slope(-64, 160, 0.7, -0.7);
        // (Each of the four sizes left out once: then the smallest there is is another.)
        for (u32 i = 0; i < 4; ++i)
            if (i != which)
                all = of_two("add", all, part(i % 2 ? "cave_cheese" : "cave_layer", 1.0 + i, kSizes[i][0], kSizes[i][1]));
        e.its.density = choice(all, "-0.1", "0.1", part("cave_entrance", 2, 8, 8), all);
        e.its.level = "90";
        e.its.rule = in_turn({where(kOverTheLevel, "dirt"), vein("tuff", of_two("add", "0.1", part("ore_veininess", 1, 4, 8)))});
        e.its.aquifers = aquifers(noise("aquifer_barrier"), noise("aquifer_fluid_level_floodedness"),
                                  noise("aquifer_fluid_level_spread"), "90");
        e.bent = which == 0, e.chunks = 2;
        edges.push_back(e);
    }
    // (What structures add at the corners of larger ones; and cells of a size that has no way of its own.)
    Edge bent = edges[0];
    bent.what = "larger cells that structures bend";
    bent.its.density =
        of_two("add", cells(of_two("add", of_two("add", noise("cave_cheese"), slope(-64, 100, 0.3, -0.5)), kBeard), 8, 8),
               part("cave_layer", 1, 4, 4));
    bent.reach = 0;
    edges.push_back(bent);
    Edge other = edges[0];
    other.what = "cells of sixteen blocks among them";
    other.its.density = of_two("add", part("cave_layer", 3, 16, 2), other.its.density);
    edges.push_back(other);
    hold(edges);
    Worlds worlds(*this, {});
    std::string why;
    const u32 preset = worlds.add(edges[1].its.json(), -64, 384, why), sampled = worlds.add(edges[5].its.json(), -64, 384, why);
    worlds.put();
    EXPECT_TRUE(worldgen::NoiseWorld(7, preset).cells().sampled.empty());
    EXPECT_EQ(worldgen::NoiseWorld(7, preset).cells().cell_xz, 4);
    EXPECT_FALSE(worldgen::NoiseWorld(7, sampled).cells().sampled.empty());
}

// Which sign a nought has is no matter, as long as nobody divides by it: such a world goes the plain way.
TEST_F(GenerationEdges, WhatIsDividedByMayBeNought) {
    const std::string part = clamped(cells(noise("cave_cheese")), "0", "1");
    std::vector<Edge> edges;
    for (const std::string& density : {of_one("reciprocal", of_two("add", of_two("mul", "-1", part), kBeard)),
                                       of_one("reciprocal", clamped(part, "-1", "-0.0")), of_two("div", "1", part),
                                       R"({"type":"pow","base":)" + part + R"(,"exponent":-1})"}) {
        Edge e{"divided by what may be nought", {}, false};
        e.its.density = density;
        edges.push_back(e);
    }
    hold(edges);
}

// A cache tells the places it was asked about apart by twelve bits of their height.
TEST_F(GenerationEdges, ACacheAskedFarOverTheWorldIsNobodysToCountOn) {
    const std::string held = of_one("cache", of_two("mul", "3", noise("cave_cheese")));
    Edge e{"asked at nought and at 4096", {}, false};
    e.its.level = "250", e.its.sea = 0;
    e.its.aquifers =
        aquifers(of_two("mul", "3", slice("y", 4096, held)), slice("y", 0, held), noise("aquifer_fluid_level_spread"), "250");
    hold({e});

    // (And a surface that is looked for in steps of as many: over a volume as at a place.)
    Settings steps;
    steps.level = R"({"type":"find_top_surface","density":)" + of_one("cache", slope(0, 4096, 1, -1)) +
                  R"(,"upper_bound":4096,"lower_bound":-64,"cell_height":4096})";
    Worlds worlds(*this, {});
    std::string why;
    const u32 preset = worlds.add(steps.json(), -64, 384, why);
    ASSERT_NE(preset, ~0u) << why;
    worlds.put();
    const worldgen::NoiseWorld world(7, preset);
    worldgen::Sampler over(world.noises()), at(world.noises());
    float levels[4];
    over.volume(world.preset().chunk_surface_level, levels, worldgen::Volume{2, 1, 2, 0, 0, 0});
    EXPECT_EQ(levels[0], at.value(world.preset().chunk_surface_level, 0, 0, 0));
}

// A curve asks for each of its coordinates once at a place, however many it has: over a volume it comes to the same.
TEST_F(GenerationEdges, ACurveMayHaveManyCoordinates) {
    for (const i32 many : {8, 9, 63, 64, 130}) {
        SCOPED_TRACE(many);
        std::string points;
        for (i32 i = 0; i < many; ++i)
            points += (i ? "," : "") + std::string(R"({"location":)") + number(-0.6 + 1.2 * i / many) +
                      R"(,"derivative":0,"value":{"coordinate":)" + noise("cave_cheese", 1 + 0.01 * i) +
                      R"(,"points":[{"location":-0.4,"value":)" + number(-0.01 * i) +
                      R"(,"derivative":0},{"location":0.4,"value":)" + number(0.02 * i) + R"(,"derivative":0.5}]}})";
        Settings its;
        its.density = R"({"type":"spline","spline":{"coordinate":)" + noise("cave_layer") + R"(,"points":[)" + points + "]}}";
        Worlds worlds(*this, {});
        std::string why;
        const u32 preset = worlds.add(its.json(), -64, 384, why);
        ASSERT_NE(preset, ~0u) << why;
        worlds.put();
        const worldgen::NoiseWorld world(7, preset);
        worldgen::Sampler over(world.noises()), at(world.noises());
        const worldgen::Volume v{6, 6, 6, -40, -60, 90, 7, 11, 5};
        std::vector<float> all(v.size());
        over.volume(world.preset().final_density, all.data(), v);
        for (i32 x = 0; x < v.size_x; ++x)
            for (i32 y = 0; y < v.size_y; ++y)
                for (i32 z = 0; z < v.size_z; ++z)
                    ASSERT_EQ(all[v.index(x, y, z)], at.value(world.preset().final_density, v.min_x + x * v.step_x,
                                                              v.min_y + y * v.step_y, v.min_z + z * v.step_z))
                        << x << " " << y << " " << z;
    }
}

namespace {

// A chunk's ground, by the one way or the other.
double seconds_of(const worldgen::NoiseWorld& of) {
    const auto begin = std::chrono::steady_clock::now();
    worldgen::Sampler sampler(of.noises());
    const auto terrain = std::make_unique<worldgen::Terrain>();
    terrain->begin(of, 3, 4);
    worldgen::NoiseChunk chunk(of, sampler, 3, 4);
    terrain_steps::noise_alone(of, chunk, *terrain, of.default_block());
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
}

}  // namespace

// Caches one in the other, each read twice by the next: what is found once is not gone through again.
TEST_F(GenerationEdges, AChainOfCachesIsGoneThroughOnce) {
    Strings files{"x/worldgen/density_function/d0.json=" + noise("cave_cheese")};
    for (i32 i = 1; i <= 24; ++i) {
        const std::string last = "\"x:d" + std::to_string(i - 1) + "\"";
        files.push_back("x/worldgen/density_function/d" + std::to_string(i) +
                        ".json=" + of_one("cache", of_two("add", last, of_two("mul", "-0.5", last))));
    }
    put("one", files);
    Worlds worlds(*this, {"one"});
    Settings its;
    its.density = cells(of_two("add", slope(-64, 200, 1, -1), "\"x:d24\""));
    std::string why;
    const u32 preset = worlds.add(its.json(), -64, 384, why);
    ASSERT_NE(preset, ~0u) << why;
    worlds.put();
    const worldgen::NoiseWorld world(7, preset), as_vanilla(7, preset, true);
    ASSERT_TRUE(world.quick()) << world.not_quick();
    // (Gone through anew by each that reads it the first of these takes a minute, where the second takes a twentieth of a
    // second.)
    const double plain = seconds_of(as_vanilla);
    EXPECT_LT(seconds_of(world), 20 * plain + 2);
}

// Choices one in the other, each by what the one before it comes to: they are not looked into again from each of them.
TEST_F(GenerationEdges, ChoicesOneInTheOtherAreNotTheSquareOfThem) {
    Strings files;
    std::string all = slope(-64, 200, 1, -1);
    for (i32 i = 0; i < 4; ++i) {
        std::string last = noise("cave_cheese", 1 + i);
        for (i32 k = 0; k < 45; ++k) {
            for (i32 each = 0; each < 20; ++each)
                last = choice(last, "-0.2", "0.3", noise("cave_layer", 1 + each * 0.1 + k, 1 + i), number(0.1 + each * 0.01));
            const std::string name = "e" + std::to_string(i) + "_" + std::to_string(k);
            files.push_back("x/worldgen/density_function/" + name + ".json=" + last);
            last = "\"x:" + name + "\"";
        }
        all = of_two("add", all, cells(last));
    }
    put("one", files);
    Worlds worlds(*this, {"one"});
    Settings its;
    its.density = all;
    std::string why;
    const u32 preset = worlds.add(its.json(), -64, 384, why);
    ASSERT_NE(preset, ~0u) << why;
    worlds.put();
    const worldgen::NoiseWorld world(7, preset), as_vanilla(7, preset, true);
    ASSERT_TRUE(world.quick()) << world.not_quick();
    // (Four times nine hundred: five seconds, where the plain way takes a fifth of one.)
    const double plain = seconds_of(as_vanilla);
    EXPECT_LT(seconds_of(world), 10 * plain + 1);
}

// A world may be ten times as high as the jar's, and its noise as high as that: a chunk of it is made in more pieces, and is the
// one that vanilla's way makes, from the lowest of its blocks to the highest and whoever makes it.
TEST_F(GenerationEdges, AWorldMayBeAsHighAsAny) {
    constexpr i32 kLowest = -2032, kHeight = 4064;
    constexpr u32 kSections = kHeight / 16;
    Edge high{"as high as any"};
    high.its.noise = R"({"min_y":-2032,"height":4064})";
    high.its.density =
        of_two("add", cells(of_two("add", noise("cave_cheese"), slope(kLowest, kLowest + kHeight - 1, 1.5, -1.5))), kBeard);
    high.its.level = "300";
    high.its.aquifers =
        aquifers(noise("aquifer_barrier"), noise("aquifer_fluid_level_floodedness"), noise("aquifer_fluid_level_spread"), "300");
    high.its.rule = in_turn({where(kOverTheLevel, "dirt"), where(below(-1800, -1700), "deepslate"), vein("tuff")});
    high.bent = true, high.chunks = 2;
    // (And one whose noise ends in the middle of it, with pillars over that.)
    Edge within = high;
    within.what = "a noise within a higher world";
    within.its.noise = R"({"min_y":-512,"height":1024})";
    within.its.source = R"({"type":"fixed","biome":"eroded_badlands"})", within.its.level = "600";
    hold({high, within}, kLowest, kHeight);

    Worlds worlds(*this, {});
    std::string why;
    const u32 preset = worlds.add(high.its.json(), kLowest, kHeight, why);
    ASSERT_NE(preset, ~0u) << why;
    worlds.put();
    using namespace worldgen;
    NoiseGenerator generator(77, {}, preset);
    ASSERT_TRUE(generator.world().quick()) << generator.world().not_quick();
    const NoiseWorld as_vanilla(77, preset, true);
    Sampler sampler(as_vanilla.noises()), climate(as_vanilla.noises()), uncached(as_vanilla.noises(), false);
    const auto terrain = std::make_unique<Terrain>();
    const auto grid = std::make_unique<BiomeGrid>();
    const auto mask = std::make_unique<CarvingMask>();
    for (const i32 cx : {3, -700}) {
        const std::unique_ptr<world::GenChunk> room(world::GenChunk::make(kSections));
        world::GenChunk& made = *room;
        generator.make_base(cx, 5, world::GenAround{}, made);
        ASSERT_EQ(made.sections_count, kSections);
        sampler.reset(), climate.reset(), uncached.reset();
        terrain->begin(as_vanilla, cx, 5);
        fill_biome_grid(climate, as_vanilla.generation(), cx, 5, kLowest, kSections, *grid, nullptr);
        NoiseChunk chunk(as_vanilla, sampler, cx, 5);
        mark_carved(as_vanilla, uncached, cx, 5, *mask);
        build_terrain(as_vanilla, chunk, *grid, mask.get(), *terrain);
        const ZoomedBiomes biome_of(*grid, as_vanilla.zoom_seed());
        u32 stone = 0, filled = 0;
        for (u32 si = 0; si < kSections; ++si) {
            u32 differ = 0, other_biome = 0;
            for (u32 i = 0; i < 4096; ++i) {
                const u16 block = terrain->blocks[si * 4096 + i];
                differ += made.sections[si].get(i) != block, stone += block == terrain->blocks[0], filled += block != world::kAir;
                other_biome += made.biome_at(si * 4096 + i) != biome_of.at(cx * 16 + static_cast<i32>(i & 15),
                                                                           kLowest + static_cast<i32>(si * 16 + (i >> 8)),
                                                                           5 * 16 + static_cast<i32>(i >> 4 & 15));
            }
            ASSERT_EQ(differ, 0u) << "section " << si << " of chunk " << cx;
            ASSERT_EQ(other_biome, 0u) << "section " << si << " of chunk " << cx;
        }
        EXPECT_GT(stone, 50'000u);  // (as the lowest of all, and what lies on that)
        EXPECT_GT(filled, stone);
        EXPECT_LT(filled, kSections * 4096 - 100'000u);
    }
}

// A chunk's carvers draw from one random, and what is left of a pair of gaussians outlives the seed that each begins with: it is
// the next one's that asks, among those the chunk hears of. So a canyon goes one way in this chunk and another in the chunk
// beside it, which has heard of others before - and in a square of chunks that are made at once each has the canyon it has by
// itself.
TEST_F(GenerationEdges, WhatACarverLeavesIsTheChunksOwn) {
    const std::string normal = R"({"type":"clamped_normal","mean":3.5,"deviation":2.5,"min":2.5,"max":13.5})",
                      floor = R"({"type":"clamped_normal","mean":-0.7,"deviation":0.2,"min":-1,"max":0})",
                      count = R"({"type":"clamped_normal","mean":1,"deviation":2,"min_inclusive":0,"max_inclusive":4})",
                      height = R"("y":{"type":"uniform","min_inclusive":{"absolute":-20},"max_inclusive":{"absolute":70}},)";
    const auto canyon = [&](double chance, const std::string& y_scale, const std::string& thickness, const std::string& length) {
        return R"({"type":"canyon",)" + height + R"("probability":)" + number(chance) + R"(,"vertical_rotation":0.1,"shape":{)" +
               R"("distance_factor":)" + length + R"(,"thickness":)" + thickness + R"(,"width_smoothness":2,"y_scale":)" +
               y_scale +
               R"(,"horizontal_radius_factor":1,"vertical_radius_default_factor":1,"vertical_radius_center_factor":0}})";
    };
    const auto cave = [&](double chance, const std::string& how_many, const std::string& thickness, const std::string& floor) {
        return R"({"type":"cave",)" + height + R"("probability":)" + number(chance) + R"(,"count":)" + how_many +
               R"(,"thickness":)" + thickness + R"(,"room_vertical_radius_multiplier":0.8,"horizontal_radius_multiplier":1.0,)" +
               R"("vertical_radius_multiplier":1.0,"floor_level":)" + floor + "}";
    };
    const std::string some_of =
        R"({"type":"weighted_list","distribution":[{"weight":1,"data":2},{"weight":2,"data":)" + count + "}]}";
    // (One now and then, as terralith's; one in every other chunk; those that draw one, two or as many as another number says;
    // and one that draws none, between two that do.)
    const std::vector<std::vector<std::string>> biomes = {
        {canyon(0.03, normal, "2", "1")},
        {canyon(0.5, "3", normal, "1")},
        {canyon(0.1, normal, normal, "1")},
        {cave(0.1, some_of, "2", "-0.7")},
        {cave(0.2, count, normal, floor), cave(0.3, "2", "1.5", "-0.7"), canyon(1, normal, "1", "0.5")},
        {cave(0.1, "2", "1.5", "-0.7"), canyon(0.02, "3", "2", "1")},
    };
    Strings files;
    for (usize b = 0; b < biomes.size(); ++b) {
        std::string names;
        for (usize i = 0; i < biomes[b].size(); ++i) {
            const std::string name = "c" + std::to_string(b) + std::to_string(i);
            files.push_back("x/worldgen/carver/" + name + ".json=" + biomes[b][i]);
            names += (i ? ",\"x:" : "\"x:") + name + "\"";
        }
        files.push_back("x/worldgen/biome/b" + std::to_string(b) +
                        R"(.json={"has_precipitation":true,"temperature":0.8,"downfall":0.4,"effects":{"water_color":4159204},)"
                        R"("features":[],"carvers":[)" +
                        names + "]}");
    }
    put("one", files);
    Worlds worlds(*this, {"one"});
    std::vector<u32> presets;
    for (usize b = 0; b < biomes.size(); ++b) {
        Settings its;
        its.source = R"({"type":"fixed","biome":"x:b)" + std::to_string(b) + "\"}";
        std::string why;
        presets.push_back(worlds.add(its.json(), -64, 384, why));
        ASSERT_NE(presets.back(), ~0u) << why;
    }
    worlds.put();
    using namespace worldgen;
    const auto alone = std::make_unique<CarvingMask>(), beside = std::make_unique<CarvingMask>();
    std::mt19937 random(5);
    CarverArea area;
    for (usize b = 0; b < biomes.size(); ++b) {
        const NoiseWorld world(20261123, presets[b]);
        Sampler uncached(world.noises(), false);
        u32 dug = 0, otherwise = 0;
        for (u32 round = 0; round < 16; ++round) {
            const i32 x0 = worldgen_twins::between(random, -9000, 9000), z0 = worldgen_twins::between(random, -9000, 9000);
            const i32 side = round % 4 == 3 ? 2 : 4;
            area.begin(world, uncached, x0, z0, side);
            for (i32 i = 0; i < side * side; ++i) {
                const i32 cx = x0 + i % side, cz = z0 + i / side;
                mark_carved(world, uncached, cx, cz, *alone);
                beside->begin(world);
                area.mark(cx, cz, *beside);
                ASSERT_EQ(alone->bits, beside->bits);
                otherwise += std::memcmp(alone->words, beside->words, (static_cast<usize>(alone->bits) + 63) / 64 * 8) != 0;
                dug += !alone->empty();
            }
        }
        EXPECT_EQ(otherwise, 0u) << "chunks that are dug otherwise in a square, of biome " << b;
        EXPECT_GT(dug, 20u) << "biome " << b;
    }
}

// What there is no way for by cells is sampled for each of them: a surface that is looked for in every one of them, where vanilla
// looks for it once. A world of that is made vanilla's way, and one of cells alone by its cells. Both are the world they were.
TEST_F(GenerationEdges, AWorldGoesTheWayThatIsTheQuickerForIt) {
    std::string ground = of_two("add", slope(-64, 320, 1, -1), noise("cave_cheese"));
    for (const double wide : {1.0, 1.3}) ground = of_two("add", ground, of_two("mul", "0.1", noise("cave_layer", wide)));
    const std::string top =
        R"({"type":"find_top_surface","upper_bound":320,"lower_bound":-64,"cell_height":4,"density":)" + ground + "}";
    Settings dear, plain;
    dear.density = R"({"type":"spline","spline":{"points":[{"location":-1,"value":-1,"derivative":0},)"
                   R"({"location":1,"value":0.5,"derivative":1}],"coordinate":)" +
                   of_two("add", of_two("mul", "0.01", top), cells(noise("cave_cheese"))) + "}}";
    plain.density = cells(ground);
    Worlds worlds(*this, {});
    std::string why;
    const u32 by_places = worlds.add(dear.json(), -64, 384, why), by_cells = worlds.add(plain.json(), -64, 384, why);
    ASSERT_NE(by_places, ~0u) << why;
    ASSERT_NE(by_cells, ~0u) << why;
    worlds.put();
    worldgen::NoiseGenerator slow(77, {}, by_places), untried(77, {}, by_places), quick(77, {}, by_cells);
    ASSERT_TRUE(slow.world().quick()) << slow.world().not_quick();
    slow.take_the_quicker_way(), quick.take_the_quicker_way();
    EXPECT_FALSE(slow.world().quick());
    EXPECT_TRUE(quick.world().quick());
    world::GenChunk here, there;
    slow.make_base(8, -3, world::GenAround{}, here), untried.make_base(8, -3, world::GenAround{}, there);
    for (u32 si = 0; si < here.sections_count; ++si)
        for (u32 i = 0; i < 4096; ++i) ASSERT_EQ(here.sections[si].get(i), there.sections[si].get(i)) << si << ", " << i;
}
