// SPDX-License-Identifier: GPL-3.0-or-later
// Worlds that nobody wrote: their functions are of whatever types there are, one within the other, and so are the rules of their
// surface, drawn by a source of random numbers. Each is made the quick ways and the plain one, which have to come to the same
// (worldgen/terrain.hpp, NoiseWorld::quick); that the plain one is vanilla's is the golden scripts' to say.
// GENERATION_WORLDS=2000 makes so many, GENERATION_SEED=7 others.
#include "../worldgen_twins.hpp"
#include "generation_worlds.hpp"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <random>
#include <span>
#include <utility>

using namespace generation_worlds;

namespace {

using Fields = std::initializer_list<std::pair<std::string_view, std::string>>;

std::string record(std::string_view type, Fields fields) {
    std::string out = "{\"type\":\"" + std::string(type) + "\"";
    for (const auto& [key, value] : fields) out += ",\"" + std::string(key) + "\":" + value;
    return out + "}";
}
std::string in_quotes(std::string_view its) { return "\"" + std::string(its) + "\""; }

class Maker {
  public:
    explicit Maker(u32 seed) : random_(seed) {}

    i32 whole(i32 from, i32 to) { return std::uniform_int_distribution<i32>(from, to)(random_); }
    bool once_in(i32 n) { return whole(1, n) == 1; }
    std::string number(double from, double to) {
        char text[32];
        std::snprintf(text, sizeof text, "%.4g", std::uniform_real_distribution<double>(from, to)(random_));
        return text;
    }
    template <usize N>
    std::string_view one_of(const std::string_view (&names)[N]) {
        return names[whole(0, static_cast<i32>(N) - 1)];
    }

    // The files that the worlds have in common: noises, and functions that others name.
    Strings files() {
        Strings out{
            R"(x/worldgen/noise/low.json={"base_octave":-6,"octave_count":3})",
            R"(x/worldgen/noise/high.json={"base_octave":-3,"octave_count":2,"amplitude_modifiers":[1,0.5],"normalize":false})",
            R"(x/worldgen/noise/loud.json={"base_octave":-5,"base_amplitude":4})"};
        for (named_ = 0; named_ < 8;) {
            const std::string its = function(3);
            if (its.starts_with('"')) continue;  // (a file is no name of another)
            out.push_back("x/worldgen/density_function/f" + std::to_string(named_++) + ".json=" + its);
        }
        return out;
    }

    // A function of no more than so many one within the other.
    std::string function(i32 deep) {
        static constexpr std::string_view kUnary[] = {"abs",    "square",  "cube", "half_negative", "quarter_negative",
                                                      "negate", "squeeze", "sign", "sqrt",          "reciprocal",
                                                      "log"};
        static constexpr std::string_view kRounded[] = {"floor", "ceil", "round", "truncate"};
        static constexpr std::string_view kBinary[] = {"add", "add", "sub", "mul", "mul", "min", "min", "max", "max", "div"};
        static constexpr std::string_view kPowers[] = {"2", "0.5", "3", "-1", "1.5"};
        if (deep <= 0 || once_in(6)) return leaf();
        const auto inner = [&] { return function(deep - 1); };
        if (once_in(30)) {
            // (Nought by nought, somewhere: a number at one corner of a cell and none at the next.)
            const std::string both = inner();
            return record("div", {{"left", both}, {"right", both}});
        }
        switch (whole(0, 19)) {
            case 0:
            case 1:
            case 2: return record(one_of(kUnary), {{"input", inner()}});
            case 3:
            case 4:
            case 5:
            case 6: return record(one_of(kBinary), {{"left", inner()}, {"right", inner()}});
            case 7:
                return record(one_of(kRounded), {{"input", inner()},
                                                 {"multiple", once_in(3)   ? inner()
                                                              : once_in(8) ? "0.0000000004"
                                                                           : "0.25"}});
            case 8:
                return record("pow", {{"base", once_in(3) ? number(0.1, 3) : inner()},
                                      {"exponent", once_in(3) ? inner() : std::string(one_of(kPowers))}});
            case 9: return record("spline", {{"spline", curve(deep - 1)}});
            case 10:
                return record("lerp", {{"alpha", record("clamp", {{"input", inner()}, {"min", "0"}, {"max", "1"}})},
                                       {"first", once_in(3) ? number(-1, 1) : inner()},
                                       {"second", once_in(3) ? number(-1, 1) : inner()}});
            case 11: return record("clamp", {{"input", inner()}, {"min", number(-1, 0)}, {"max", number(0, 1)}});
            case 12:
            case 13:
                return record("range_choice", {{"input", inner()},
                                               {"min_inclusive", number(-1, 0)},
                                               {"max_exclusive", number(0, 1)},
                                               {"when_in_range", inner()},
                                               {"when_out_of_range", inner()}});
            case 14:
                return record("interval_select", {{"input", inner()},
                                                  {"thresholds", "[" + number(-1, 0) + "," + number(0, 1) + "]"},
                                                  {"functions", "[" + inner() + "," + inner() + "," + inner() + "]"}});
            // (A cache answers by what was asked before it, and a world with one in its density goes the plain way: seldom,
            // then.)
            case 15: return record(once_in(4) ? "cache" : "blend_density", {{"input", inner()}});
            case 16:
                if (once_in(3)) {
                    const auto away = [&] {
                        return once_in(3) ? number(-20, 20) : record("mul", {{"left", number(-20, 20)}, {"right", inner()}});
                    };
                    return record("domain_warp", {{"input", inner()},
                                                  {"offset_x", once_in(4) ? "0" : away()},
                                                  {"offset_y", once_in(2) ? "0" : away()},
                                                  {"offset_z", away()}});
                }
                [[fallthrough]];
            case 17:
            case 18: return cells(inner());
            default:
                if (once_in(3)) return top_surface();
                return record(
                    "slice",
                    {{"axis", in_quotes(one_of(kAxes))}, {"coordinate", std::to_string(whole(-90, 90))}, {"input", inner()}});
        }
    }

    // Settings: ground that is worth the name, for the most part, and rules on it. `high`: more of it than the jar's worlds have
    // room for.
    std::string settings(bool high = false) {
        const std::string slope = gradient("y", -64, 200, 1.5, -1.5);
        const auto bounded = [&](i32 deep) {
            return record("clamp", {{"input", function(deep)}, {"min", number(-1, 0)}, {"max", number(0, 1)}});
        };
        std::string density = record("add", {{"left", slope}, {"right", bounded(4)}});
        if (once_in(2)) density = cells(density);
        if (once_in(3)) density = record("min", {{"left", density}, {"right", cells(function(3))}});
        if (once_in(3))
            density = record("range_choice", {{"input", function(2)},
                                              {"min_inclusive", number(-1, 0)},
                                              {"max_exclusive", number(0, 1)},
                                              {"when_in_range", density},
                                              {"when_out_of_range", record("max", {{"left", slope}, {"right", bounded(2)}})}});
        if (once_in(3)) density = record("add", {{"left", density}, {"right", R"({"type":"beardifier"})"}});
        if (once_in(8)) density = function(5);
        const i32 min_y = 16 * (high ? whole(-127, -20) : whole(-5, 1));
        const i32 height = 16 * (high ? whole(25, (2032 - min_y) / 16) : whole(3, 24));  // (NoiseSettings.guardY)
        static constexpr std::string_view kBlocks[] = {"stone", "netherrack", "end_stone", "oak_log"},
                                          kFluids[] = {"water", "water", "lava", "air"};
        std::string out = R"({"noise":{"min_y":)" + std::to_string(min_y) + ",\"height\":" + std::to_string(height) +
                          "},\"default_fluid\":" + in_quotes(one_of(kFluids)) + ",\"noise_router\":{";
        for (const char* const name : {"temperature", "vegetation", "continents", "erosion", "depth", "ridges"})
            out += in_quotes(name) + ":" + (once_in(2) ? noise() : function(2)) + ",";
        out += "\"chunk_surface_level\":" +
               (once_in(2)
                    ? top_surface()
                    : record("add", {{"left", number(20, 90)}, {"right", record("mul", {{"left", "10"}, {"right", noise()}})}})) +
               ",\"final_density\":" + density + "},\"material_rule\":" + ground(kBlocks) +
               ",\"spawn_target\":[],\"sea_level\":" + std::to_string(whole(-40, 120)) +
               ",\"disable_mob_generation\":false,\"legacy_random_source\":" + (once_in(4) ? "true" : "false");
        if (once_in(2)) {
            out += ",\"aquifers\":{";
            for (const char* const name : {"barrier", "fluid_level_floodedness", "fluid_level_spread", "lava", "exclusion"})
                out += in_quotes(name) + ":" + (once_in(3) ? function(2) : noise()) + ",";
            out += "\"surface_level\":" + (once_in(2) ? number(20, 90) : top_surface()) + "}";
        }
        return out + "}";
    }

  private:
    static constexpr std::string_view kAxes[] = {"x", "y", "z"};
    static constexpr std::string_view kNoises[] = {"x:low", "x:low", "x:high", "x:loud", "surface", "cave_entrance"};

    std::string gradient(std::string_view axis, i32 from, i32 to, double at_from, double at_to) {
        return record("gradient", {{"axis", in_quotes(axis)},
                                   {"from_coordinate", std::to_string(from)},
                                   {"to_coordinate", std::to_string(to)},
                                   {"from_value", std::to_string(at_from)},
                                   {"to_value", std::to_string(at_to)}});
    }
    std::string noise() {
        const std::string y = once_in(3) ? "0" : number(0.1, 2);
        if (!once_in(5))
            return record("noise", {{"noise", in_quotes(one_of(kNoises))}, {"xz_scale", number(0.1, 2)}, {"y_scale", y}});
        const auto shift = [&] { return once_in(3) ? "0" : record("shift_a", {{"noise", in_quotes(one_of(kNoises))}}); };
        return record("noise", {{"noise", in_quotes(one_of(kNoises))},
                                {"xz_scale", number(0.1, 2)},
                                {"y_scale", y},
                                {"shift_x", shift()},
                                {"shift_y", once_in(2) ? shift() : "0"},
                                {"shift_z", shift()}});
    }
    std::string leaf() {
        static constexpr std::string_view kTilings[] = {"clamp_to_edge", "repeat", "mirrored_repeat"};
        static constexpr std::string_view kMetrics[] = {"euclidean", "euclidean_squared", "manhattan", "chebyshev"};
        static constexpr std::string_view kShifts[] = {"shift_a", "shift_b", "shift"};
        switch (whole(0, 14)) {
            case 0:
            case 1: return number(-2, 2);
            case 2:
            case 3: {
                // (Two places may be further apart than an int is wide.)
                if (once_in(12)) return gradient("y", INT32_MIN, once_in(2) ? INT32_MAX : 60, 1.0, -1.0);
                if (once_in(8))
                    return record("gradient", {{"axis", in_quotes("y")},
                                               {"tiling", in_quotes(one_of(kTilings))},
                                               {"from_coordinate", R"({"above_bottom":)" + std::to_string(whole(0, 30)) + "}"},
                                               {"to_coordinate", R"({"below_top":)" + std::to_string(whole(0, 30)) + "}"},
                                               {"from_value", number(-2, 2)},
                                               {"to_value", number(-2, 2)}});
                const i32 from = whole(-100, 200);
                return record("gradient", {{"axis", in_quotes(once_in(3) ? one_of(kAxes) : "y")},
                                           {"tiling", in_quotes(one_of(kTilings))},
                                           {"from_coordinate", std::to_string(from)},
                                           {"to_coordinate", std::to_string(from + (once_in(2) ? 1 : -1) * whole(1, 150))},
                                           {"from_value", number(-2, 2)},
                                           {"to_value", number(-2, 2)}});
            }
            case 4:
                return record("mul",
                              {{"left", "0.01"},
                               {"right", record("distance_to_point", {{"point", "[" + std::to_string(whole(-99, 99)) + ",60," +
                                                                                    std::to_string(whole(-99, 99)) + "]"},
                                                                      {"metric", in_quotes(one_of(kMetrics))}})}});
            case 5: return record(one_of(kShifts), {{"noise", in_quotes(one_of(kNoises))}});
            case 6:
                if (once_in(3)) return R"({"type":"end_outer_islands"})";
                if (once_in(3)) return R"({"type":"beardifier"})";
                return once_in(2) ? R"({"type":"blend_alpha"})" : R"({"type":"blend_offset"})";
            case 7:
                return R"({"type":"old_blended_noise","xz_scale":)" + number(0.1, 1) + R"(,"y_scale":)" + number(0.1, 1) +
                       R"(,"xz_factor":80,"y_factor":160,"smear_scale_multiplier":)" + number(1, 8) + "}";
            case 8:
            case 9:
                if (named_ > 0) return in_quotes("x:f" + std::to_string(whole(0, named_ - 1)));
                [[fallthrough]];
            default: return noise();
        }
    }
    std::string curve(i32 deep) {
        std::string points;
        double at = -1.0;
        for (i32 i = whole(1, 4); i > 0; --i) {
            const std::string value = deep > 0 && once_in(4) ? curve(deep - 1) : number(-1, 1);
            points += (points.empty() ? "{\"location\":" : ",{\"location\":") + std::to_string(at) + ",\"value\":" + value +
                      ",\"derivative\":" + (once_in(2) ? "0" : number(-2, 2)) + "}";
            at += 0.1 + 0.1 * whole(0, 6);
        }
        return "{\"coordinate\":" + function(std::min(deep, 1)) + ",\"points\":[" + points + "]}";
    }
    // Interpolated: in cells that a chunk is made by, and now and then in others.
    std::string cells(const std::string& input) {
        static constexpr i32 kSizes[][2] = {{4, 8}, {4, 8},   {4, 8}, {4, 8}, {8, 4}, {4, 4},
                                            {8, 8}, {16, 16}, {3, 5}, {2, 6}, {5, 4}};
        const i32* const its = kSizes[whole(0, static_cast<i32>(std::size(kSizes)) - 1)];
        if (!once_in(5)) return in_cells(input, its[0], its[1]);
        // Any way along each axis.
        static constexpr std::string_view kModes[] = {"nearest_neighbor", "interpolate_linear", "interpolate_cosine",
                                                      "interpolate_cubic", "b_spline_cubic"};
        const auto axis = [&](i32 most) {
            return "{\"mode\":" + in_quotes(one_of(kModes)) + ",\"cell_size\":" + std::to_string(whole(1, most)) + "}";
        };
        return record("upscale", {{"input", input}, {"x", axis(9)}, {"y", axis(16)}, {"z", axis(9)}});
    }
    std::string top_surface() {
        const std::string ground = record("add", {{"left", gradient("y", -64, 200, 1.5, -1.5)},
                                                  {"right", record("mul", {{"left", "0.3"}, {"right", noise()}})}});
        return record("find_top_surface",
                      {{"density", once_in(3) ? cells(ground) : ground},
                       {"upper_bound", once_in(2) ? "200" : record("add", {{"left", "150"}, {"right", noise()}})},
                       {"lower_bound", std::to_string(whole(-64, 0))},
                       {"cell_height", std::to_string(whole(3, 9))}});
    }

    std::string block() {
        static constexpr std::string_view kStates[] = {"dirt",  "grass_block", "sand",      "gravel", "stone",
                                                       "water", "air",         "deepslate", "ice",    "bedrock"};
        return record("block", {{"result_state", in_quotes(one_of(kStates))}});
    }
    std::string rule(i32 deep) {
        if (deep <= 0 || once_in(8)) return block();
        switch (whole(0, 7)) {
            case 0:
            case 1:
            case 2: {
                std::string all;
                for (i32 i = whole(1, 4); i > 0; --i) all += (all.empty() ? "" : ",") + rule(deep - 1);
                return record("sequence", {{"sequence", "[" + all + "]"}});
            }
            case 3:
                if (once_in(2)) return R"({"type":"bandlands"})";
                return record("ore_vein", {{"density", cells(function(2))},
                                           {"richness", once_in(2) ? number(0, 1) : function(1)},
                                           {"filler_gap", noise()},
                                           {"ore_block", in_quotes("iron_ore")},
                                           {"raw_ore_block", in_quotes("raw_iron_block")},
                                           {"filler_block", in_quotes("tuff")},
                                           {"raw_ore_chance", number(0, 1)}});
            default: return record("condition", {{"if_true", condition()}, {"then_run", rule(deep - 1)}});
        }
    }
    // ...and what the ground is besides: one block, for the most part. (Else some of it is air.)
    std::string ground(std::span<const std::string_view> blocks) {
        const std::string its = rule(4);
        if (once_in(8)) return its;
        const std::string all = record("block", {{"result_state", in_quotes(blocks[static_cast<usize>(whole(0, 3))])}});
        return record("sequence", {{"sequence", "[" + its + "," + all + "]"}});
    }
    std::string anchor() {
        static constexpr std::string_view kFrom[] = {"absolute", "above_bottom", "below_top", "relative_to_sea_level"};
        const std::string_view from = one_of(kFrom);
        const i32 at = from == "above_bottom" || from == "below_top" ? whole(0, 90) : whole(-50, 90);
        return "{" + in_quotes(from) + ":" + std::to_string(at) + "}";
    }
    std::string condition() {
        const auto flag = [&] { return std::string(once_in(2) ? "true" : "false"); };
        const auto shallow = [&] { return std::to_string(whole(-3, 3)); };
        switch (whole(0, 13)) {
            case 0: return record("not", {{"invert", condition()}});
            case 1: return R"({"type":"steep"})";
            case 2: return R"({"type":"hole"})";
            case 3: return R"({"type":"temperature"})";
            case 4: return R"({"type":"above_preliminary_surface"})";
            case 5:
                return R"({"type":"biome","biome_is":["plains","ocean","desert","river","badlands","eroded_badlands","frozen_ocean"]})";
            case 6:
                return record("noise_threshold", {{"noise", in_quotes(one_of(kNoises))},
                                                  {"min_threshold", number(-0.5, 0)},
                                                  {"max_threshold", number(0, 0.5)},
                                                  {"is_3d", flag()}});
            case 7: {
                const i32 low = whole(-60, 60);
                return record("vertical_gradient",
                              {{"random_name", in_quotes(once_in(2) ? "x:some" : "deepslate")},
                               {"true_at_and_below", "{\"absolute\":" + std::to_string(low) + "}"},
                               {"false_at_and_above", "{\"absolute\":" + std::to_string(low + whole(1, 12)) + "}"}});
            }
            case 8:
                return record("y_above",
                              {{"anchor", anchor()}, {"surface_depth_multiplier", shallow()}, {"add_stone_depth", flag()}});
            case 9:
                return record("water",
                              {{"offset", shallow()}, {"surface_depth_multiplier", shallow()}, {"add_stone_depth", flag()}});
            default:
                return record("stone_depth", {{"offset", shallow()},
                                              {"add_surface_depth", flag()},
                                              {"secondary_depth_range", once_in(2) ? "0" : std::to_string(whole(1, 9))},
                                              {"surface_type", in_quotes(once_in(3) ? "ceiling" : "floor")}});
        }
    }

    std::mt19937 random_;
    i32 named_ = 0;
};

// A world of one function: how dense it is, and where its ground lies.
std::string of_density(const std::string& density, const std::string& level) {
    return R"({"settings":{"noise":{"min_y":0,"height":48},"default_fluid":"water","noise_router":)"
           R"({"temperature":)" +
           level + R"(,"vegetation":0,"continents":0,"erosion":0,"depth":0,"ridges":0,"chunk_surface_level":)" + level +
           R"(,"final_density":)" + density +
           R"(},"material_rule":{"type":"block","result_state":"stone"},"spawn_target":[],"sea_level":0,)"
           R"("disable_mob_generation":false,"legacy_random_source":false},"biome_source":)" +
           kOverworldsBiomes + "}";
}

u32 asked_for(const char* name, u32 otherwise) {
    const char* const text = std::getenv(name);
    return text ? static_cast<u32>(std::strtoul(text, nullptr, 10)) : otherwise;
}

}  // namespace

TEST_F(PackNumbers, AWorldOfWhateverFunctionsIsTheSameMadeQuickly) {
    constexpr u32 kAtOnce = 24;  // of one reading of the files
    // (Now and then one that is higher than the jar's.)
    constexpr i32 kLevels[][2] = {{-64, 384}, {-64, 384}, {0, 256}, {-96, 320}, {-512, 1024}, {-2032, 4064}};
    const u32 wanted = asked_for("GENERATION_WORLDS", kAtOnce), seed = asked_for("GENERATION_SEED", 1);
    u32 made = 0, quick = 0;
    std::map<std::string, u32> refused, plain;
    for (u32 round = 0; round * kAtOnce < wanted; ++round) {
        Maker maker(seed * 1000 + round);
        put("one", maker.files());
        Worlds worlds(*this, {"one"});
        struct Asked {
            std::string settings;
            u32 preset;
        };
        std::vector<Asked> asked;
        for (u32 i = 0; i < kAtOnce; ++i) {
            const bool high = maker.once_in(12);
            const std::string settings = maker.settings(high);
            const i32* const level = kLevels[high ? maker.whole(4, 5) : maker.whole(0, 3)];
            std::string why;
            const u32 preset =
                worlds.add("{\"settings\":" + settings + ",\"biome_source\":" + kOverworldsBiomes + "}", level[0], level[1], why);
            if (preset == ~0u)
                ++refused[why];
            else
                asked.push_back({settings, preset});
        }
        worlds.put();
        std::mt19937 random(seed + round);
        for (const Asked& of : asked) {
            SCOPED_TRACE("round " + std::to_string(round) + ": " + of.settings);
            const i64 its_seed = static_cast<i64>(random());
            const worldgen::NoiseWorld world(its_seed, of.preset), as_vanilla(its_seed, of.preset, true);
            ++made;
            if (!world.quick()) {
                ++plain[std::string(world.not_quick())];
                continue;
            }
            ++quick;
            worldgen_twins::Twins twins(world, as_vanilla);
            for (u32 i = 0; i < 2; ++i) {
                const i32 reach = i ? 1'800'000 : 100;
                const i32 cx = worldgen_twins::between(random, -reach, reach),
                          cz = worldgen_twins::between(random, -reach, reach);
                ASSERT_NO_FATAL_FAILURE(twins.expect_same_chunk(random, cx, cz, i == 0)) << "chunk " << cx << ", " << cz;
            }
            // (...and of some a few that are made together, as the server makes them.)
            if (quick % 3 != 1) continue;
            const i32 cx = worldgen_twins::between(random, -9000, 9000), cz = worldgen_twins::between(random, -9000, 9000);
            ASSERT_NO_FATAL_FAILURE(twins.expect_same_square(random, cx, cz, 2)) << "the square at " << cx << ", " << cz;
        }
    }
    const auto listed = [](const std::map<std::string, u32>& of) {
        std::string out;
        for (const auto& [what, times] : of) out += "\n  " + std::to_string(times) + " " + what;
        return out;
    };
    EXPECT_GE(made * 2, wanted) << "refused:" << listed(refused);
    // (Most ask something that divides, or warps, or keeps what it was asked before: those go the plain way.)
    EXPECT_GE(quick * 10, made) << "not quick:" << listed(plain);
    if (std::getenv("GENERATION_WORLDS"))
        std::printf("%u worlds made, %u quickly; refused:%s\nnot quick:%s\n", made, quick, listed(refused).c_str(),
                    listed(plain).c_str());
}

// What comes of whatever functions lies within what was said of them (worldgen/bounds.hpp), and is one number whoever asks for it
// where that was said: the quick ways leave out what by a bound cannot matter, and ask where they please.
TEST_F(PackNumbers, WhateverFunctionsComeToIsWithinWhatWasSaidOfThem) {
    constexpr u32 kAtOnce = 40;
    // (Of which it was said wrong once: two places further apart than an int is wide; a right side that is no number, where over
    // a volume the left one stays; more multiples than an int has; a surface that is looked for from below the world; what
    // rounding does from one on, to numbers next to nothing, and to two so far apart that there is none between them; a curve
    // that runs over on its way. And a curve within another of the same coordinate, which is none now and then.)
    std::string vast = R"({"type":"sign","input":{"type":"noise","noise":"cave_cheese","xz_scale":1,"y_scale":1}})";
    for (const char* const by : {"3", "100", "1000000", "1000000", "1000000", "1000000", "1000000", "1000000"})
        vast = std::string(R"({"type":"mul","left":)") + by + R"(,"right":)" + vast + "}";
    const std::string kOdd[] = {
        R"({"type":"gradient","axis":"y","from_coordinate":-2147483648,"to_coordinate":2147483647,"from_value":1,"to_value":-1})",
        R"({"type":"max","left":{"type":"noise","noise":"surface","xz_scale":1,"y_scale":1},"right":{"type":"sqrt","input":)"
        R"({"type":"noise","noise":"cave_entrance","xz_scale":1,"y_scale":1}}})",
        R"({"type":"min","left":{"type":"noise","noise":"surface","xz_scale":1,"y_scale":1},"right":{"type":"negate","input":)"
        R"({"type":"sqrt","input":{"type":"noise","noise":"cave_entrance","xz_scale":1,"y_scale":1}}}})",
        R"({"type":"round","multiple":0.0000000004,"input":)"
        R"({"type":"gradient","axis":"y","from_coordinate":-64,"to_coordinate":320,"from_value":0.9,"to_value":1}})",
        R"({"type":"find_top_surface","density":1,"upper_bound":{"type":"mul","left":-1000000,"right":1000000},"lower_bound":-64,)"
        R"("cell_height":2})",
        R"({"type":"lerp","alpha":{"type":"gradient","axis":"y","from_coordinate":200,"to_coordinate":320,"from_value":1,)"
        R"("to_value":1.00001},"first":1000000,"second":{"type":"add","left":0.02,"right":)"
        R"({"type":"mul","left":0.001,"right":{"type":"noise","noise":"surface","xz_scale":1,"y_scale":1}}}})",
        in_cells(R"({"type":"mul","left":7e-45,"right":{"type":"clamp","min":0,"max":1,"input":{"type":"sign","input":)"
                 R"({"type":"noise","noise":"cave_cheese","xz_scale":0,"y_scale":9}}}})"),
        in_cells(vast),
        R"({"type":"spline","spline":{"coordinate":{"type":"clamp","min":-1,"max":1,)"
        R"("input":{"type":"noise","noise":"cave_cheese","xz_scale":1,"y_scale":1}},)"
        R"("points":[{"location":-1,"value":0,"derivative":2e38},{"location":1,"value":0.5,"derivative":0}]}})",
        R"({"type":"spline","spline":{"coordinate":"x:none","points":[{"location":-1,"value":0.5,"derivative":1},)"
        R"({"location":0,"derivative":0,"value":{"coordinate":"x:none","points":[{"location":0,"value":1,"derivative":1}]}}]}})"};
    const u32 wanted = asked_for("GENERATION_FUNCTIONS", kAtOnce), seed = asked_for("GENERATION_SEED", 1);
    u32 made = 0, asked = 0, said[4] = {};
    for (u32 round = 0; round * kAtOnce < wanted; ++round) {
        Maker maker(seed * 7000 + round);
        Strings files = maker.files();
        files.push_back(R"(x/worldgen/density_function/none.json={"type":"log","input":)"
                        R"({"type":"noise","noise":"surface","xz_scale":1,"y_scale":1}})");
        put("one", files);
        Worlds worlds(*this, {"one"});
        std::vector<std::pair<std::string, u32>> all;
        for (u32 i = 0; i < kAtOnce; ++i) {
            const std::string density = i < std::size(kOdd) ? kOdd[i] : maker.function(4);
            std::string why;
            if (const u32 preset = worlds.add(of_density(density, density), 0, 64, why); preset != ~0u)
                all.emplace_back(density, preset);
        }
        worlds.put();
        const worldgen::Program program = worldgen::Program::in_place();
        std::mt19937 random(seed + round);
        const auto in = [&](i32 from, i32 to) { return worldgen_twins::between(random, from, to); };
        for (const auto& [density, preset] : all) {
            SCOPED_TRACE("round " + std::to_string(round) + ": " + density);
            ++made;
            const worldgen::NoiseWorld world(static_cast<i64>(random()), preset);
            const worldgen::Bounds& bounds = world.noises().bounds();
            std::vector<bool> known(wg::kNodes.size());
            std::vector<u32> nodes;
            const auto reach = [&](auto&& self, u32 node) -> void {
                if (known[node]) return;
                known[node] = true;
                worldgen::each_part(program, node, [&](u32 part) { self(self, part); });
                // (A surface that is looked for is a layer: it is asked for through the slice over it.)
                if (wg::kNodes[node].op != wg::Op::kFindTopSurface) nodes.push_back(node);
            };
            reach(reach, world.preset().final_density);
            worldgen::Sampler fresh(world.noises()), used(world.noises()), alone(world.noises(), false);
            const auto bits = [](float v) { return std::isnan(v) ? 0x7FC00000u : std::bit_cast<u32>(v == 0.0f ? 0.0f : v); };
            const bool odd = std::ranges::find(kOdd, density) != std::end(kOdd);  // (whose places are few)
            for (const u32 node : nodes)
                for (u32 k = 0; k < (odd ? 200 : 8); ++k) {
                    const i32 far = k % 2 ? 29'999'000 : 100;
                    const worldgen::Volume v{in(1, 3),      in(1, 9),      in(1, 3),      in(-far, far), in(-64, 319),
                                             in(-far, far), 1 << in(0, 2), 1 << in(0, 3), 1 << in(0, 2)};
                    std::vector<float> first(v.size()), then(v.size());
                    fresh.reset(), fresh.volume(node, first.data(), v), used.volume(node, then.data(), v);
                    const i32 ix = in(0, v.size_x - 1), iy = in(0, v.size_y - 1), iz = in(0, v.size_z - 1);
                    const i32 x = v.block_x(ix), y = v.block_y(iy), z = v.block_z(iz);
                    const float of_volume = first[v.index(ix, iy, iz)], again = then[v.index(ix, iy, iz)];
                    const float value = alone.value(node, x, y, z), later = used.value(node, x, y, z);
                    const worldgen::Bound& bound = bounds[node];
                    const std::string which = "node " + std::to_string(node) + " of op " +
                                              std::to_string(static_cast<int>(wg::kNodes[node].op)) + " at " + std::to_string(x) +
                                              ", " + std::to_string(y) + ", " + std::to_string(z);
                    for (const float of : {of_volume, value})
                        ASSERT_TRUE(std::isnan(of) ? bound.nan : bound.may_be(of))
                            << which << " comes to " << of << ", which was said to lie in " << bound.least << " .. " << bound.most
                            << (bound.nan ? " or to be none" : "");
                    if (bounds.same_either_way(node)) {
                        ASSERT_EQ(bits(of_volume), bits(value)) << which << ": a volume, a value";
                    }
                    if (bounds.steady(node)) {
                        ASSERT_EQ(bits(of_volume), bits(again)) << which << ": of a volume asked for later";
                    }
                    if (bounds.level(node)) {
                        ASSERT_EQ(bits(value), bits(alone.value(node, x, y + 40, z))) << which << ": at another height";
                        for (i32 up = 0; up < v.size_y; ++up)
                            ASSERT_EQ(bits(of_volume), bits(first[v.index(ix, up, iz)])) << which << ": over the height";
                    }
                    if (bounds.steady_by_value(node)) {
                        ASSERT_EQ(bits(value), bits(later)) << which << ": of a place asked for later";
                    }
                    ++asked, said[0] += bound.plain(), said[1] += bounds.same_either_way(node), said[2] += bounds.steady(node),
                        said[3] += bounds.steady_by_value(node);
                }
        }
    }
    EXPECT_GE(made * 2, wanted);
    for (const u32 of : said) EXPECT_GE(of * 5, asked);  // (else it would say little)
    if (std::getenv("GENERATION_FUNCTIONS"))
        std::printf("%u functions, asked %u times; plain %u, the same either way %u, steady %u and by value %u\n", made, asked,
                    said[0], said[1], said[2], said[3]);
}

// As deep as may be (worldgen::Functions::kMostDeep): the stack of a thread has to hold it, whichever way it is asked and whoever
// goes through it as the server starts.
TEST_F(PackNumbers, AFunctionAsDeepAsMayBeIsMade) {
    constexpr i32 kFiles = 90, kEach = 10;  // (and one more for each name)
    Strings files;
    std::string last = R"({"type":"noise","noise":"surface","xz_scale":1,"y_scale":1})";
    for (i32 file = 0; file < kFiles; ++file) {
        for (i32 i = 0; i < kEach; ++i) {
            const std::string noise =
                R"({"type":"noise","noise":"cave_entrance","xz_scale":)" + std::to_string(1 + i) + R"(,"y_scale":1})";
            switch (i % 5) {
                case 0: last = record("add", {{"left", last}, {"right", noise}}); break;
                case 1: last = record("mul", {{"left", noise}, {"right", last}}); break;
                case 2:
                    last = record("range_choice", {{"input", noise},
                                                   {"min_inclusive", "0"},
                                                   {"max_exclusive", "9"},
                                                   {"when_in_range", last},
                                                   {"when_out_of_range", "0.1"}});
                    break;
                case 3: last = record("max", {{"left", noise}, {"right", last}}); break;
                default: last = record("cache", {{"input", last}}); break;
            }
        }
        files.push_back("x/worldgen/density_function/d" + std::to_string(file) + ".json=" + last);
        last = in_quotes("x:d" + std::to_string(file));
    }
    put("one", files);
    Worlds worlds(*this, {"one"});
    std::vector<u32> presets;
    for (const bool by_cells : {false, true}) {
        const std::string density = by_cells ? in_cells(last) : last;
        std::string why;
        presets.push_back(worlds.add(of_density(density, last), 0, 48, why));
        ASSERT_NE(presets.back(), ~0u) << why;
    }
    worlds.put();
    for (const u32 preset : presets) {
        const worldgen::NoiseWorld world(5, preset), as_vanilla(5, preset, true);
        worldgen_twins::Twins twins(world, as_vanilla);
        std::mt19937 random(3);
        ASSERT_NO_FATAL_FAILURE(twins.expect_same_chunk(random, 7, -9, false));
        worldgen::Sampler uncached(world.noises(), false);
        EXPECT_EQ(std::isnan(uncached.value(world.preset().final_density, 40, 20, -30)), false);
    }
}
