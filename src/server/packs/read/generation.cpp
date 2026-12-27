// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/generation.hpp"

#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <utility>

#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "worldgen/bounds.hpp"
#include "worldgen/cost.hpp"

namespace server::packs {

namespace wg = proto::gen::worldgen;

namespace {

constexpr std::string_view kSettings = "worldgen/noise_settings";
constexpr std::string_view kKinds[] = {kSettings, "worldgen/noise", "worldgen/density_function", "worldgen/material_rule",
                                       "worldgen/material_condition"};
constexpr i32 kLeastY = -2032, kMostY = 2031, kTallest = 4064;  // DimensionType.MIN_Y, MAX_Y, Y_SIZE

// The jar's own worlds: the preset, and the settings it goes by.
constexpr std::string_view kOfTheJar[wg::preset::kCount] = {"minecraft:overworld", "minecraft:nether", "minecraft:end"};

}  // namespace

bool read_climate_span(const Reading& r, Record& in, yyjson_val* json, i64& min, i64& max) {
    if (!in.good()) return false;
    float from = 0.0f, to = 0.0f;
    const auto end = [&](yyjson_val* v, float& out) {
        out = yyjson_is_num(v) ? static_cast<float>(yyjson_get_num(v)) : 3.0f;
        if (!(out >= -2.0f && out <= 2.0f)) in.no("Not a number, or one outside of range [-2.0:2.0]");
    };
    if (yyjson_is_num(json)) {
        end(json, from), to = from;
    } else if (yyjson_is_arr(json)) {
        if (yyjson_arr_size(json) != 2) return in.no("Input is not a list of 2 elements");
        end(yyjson_arr_get(json, 0), from), end(yyjson_arr_get(json, 1), to);
    } else {
        std::string why;
        Record its(r, json, nbt::Tag{}, why);
        from = its.number("min", -2.0f, 2.0f), to = its.number("max", -2.0f, 2.0f);
        if (!its.good()) return in.no(std::move(why));
    }
    if (in.good() && from > to)
        return in.no("Cannon construct interval, min > max (" + std::to_string(from) + " > " + std::to_string(to) + ")");
    // Climate.quantizeCoord: "(long) (coord * 10000.0f)"
    min = static_cast<i64>(from * 10000.0f), max = static_cast<i64>(to * 10000.0f);
    return in.good();
}

bool Generators::wanted(const Reading& r) {
    return BiomeSources::wanted(r) || std::ranges::any_of(kKinds, [&](std::string_view kind) { return r.wants(kind); });
}

Generators& Generators::of(const Reading& r, Once& out) {
    if (!out.generators) out.generators = std::make_shared<Generators>(r, out.rows);
    return *out.generators;
}

Generators::Generators(const Reading& r, base::LiveRows& hold)
    : sources(r),
      presets(std::begin(wg::jar::kPresets), std::end(wg::jar::kPresets)),
      r_(r),
      noises_(read_noises(r, hold)),
      function_files_(r, functions_),
      rules_(r, function_files_),
      program_(worldgen::ProgramRows::of_the_jar()),
      material_(MaterialRows::of_the_jar()),
      spawn_points_(std::begin(wg::jar::kSpawnPoints), std::end(wg::jar::kSpawnPoints)),
      spawn_parameters_(std::begin(wg::jar::kSpawnParameters), std::end(wg::jar::kSpawnParameters)) {
    sources.read_all();
    function_files_.read_all();
    rules_.read_all();
    const Numbers::Of& entries = r.numbers.of(kSettings);
    named_.assign(entries.count(), kNone);
    r.each(kSettings, [&](const Element& e, std::string& why) {
        Record its(r, e.json, nbt::Tag{}, why);
        const u32 made = its.good() ? written_out(its) : kNone;
        if (made != kNone) named_[entries.find(e.id)] = made;
        return made != kNone;
    });
}

u32 Generators::settings(Record& in, std::string_view key) {
    if (!in.good()) return kNone;
    yyjson_val* const json = in.look(key).json;
    if (!json) return in.no("No key " + std::string(key)), kNone;
    if (std::string name; Record::is_id(json, name)) {
        const u32 entry = r_.numbers.find(kSettings, name), its = entry == Numbers::kNone ? kNone : settings_of(entry);
        if (its == kNone) in.no("Failed to get element " + name + " from registry minecraft:" + std::string(kSettings));
        return its;
    }
    std::string why;
    Record its(r_, json, nbt::Tag{}, why);
    const u32 made = its.good() ? written_out(its) : kNone;
    if (made == kNone) in.no(std::move(why));
    return made;
}

u32 Generators::written_out(Record& its) {
    Settings out;
    const auto within = [&](std::string_view key, auto&& fn) {
        if (!its.good()) return;
        yyjson_val* const json = its.look(key).json;
        if (!json) return void(its.no("No key " + std::string(key)));
        std::string why;
        Record inner(r_, json, nbt::Tag{}, why);
        if (inner.good()) fn(inner);
        if (!inner.good()) its.no(why + " (" + std::string(key) + ")");
    };
    within("noise", [&](Record& noise) {
        out.min_y = noise.whole("min_y", kLeastY, kMostY), out.height = noise.whole("height", 0, kTallest);
        // NoiseSettings.guardY
        if (out.min_y + out.height > kMostY + 1) noise.no("min_y + height cannot be higher than: " + std::to_string(kMostY + 1));
        if (out.height % 16 != 0) noise.no("height has to be a multiple of 16");
        if (out.min_y % 16 != 0) noise.no("min_y has to be a multiple of 16");
    });
    out.default_block = read_block_state(its, "default_block"), out.default_fluid = read_block_state(its, "default_fluid");
    within("noise_router", [&](Record& router) {
        static constexpr std::string_view kNames[] = {"temperature", "vegetation", "continents",          "erosion",
                                                      "depth",       "ridges",     "chunk_surface_level", "final_density"};
        for (usize i = 0; i < std::size(kNames); ++i) out.router[i] = function_files_.function(router, kNames[i]);
    });
    out.rule = rules_.rule(its, "material_rule");
    for (const Record::Both& point : its.good() ? its.elements("spawn_target") : std::vector<Record::Both>()) {
        // SpawnTargetPoint: a map by the name of a function. (Of two that are called the same the last: what a map keeps.)
        if (!yyjson_is_obj(point.json)) {
            its.no("Not a JSON object (spawn_target)");
            break;
        }
        std::vector<Parameter>& of = out.spawn.emplace_back();
        usize i, n;
        yyjson_val *name, *value;
        yyjson_obj_foreach(point.json, i, n, name, value) {
            if (!its.good() || !r_.files.may().step(200) || !r_.files.may().keep(sizeof(Parameter))) break;
            std::string full;
            if (!Record::is_id(name, full)) its.no("Not a valid resource location: " + std::string(text_of(name)));
            Parameter p{function_files_.named(its, full), 0, 0};
            if (!read_climate_span(r_, its, value, p.min, p.max)) break;
            const auto same = std::ranges::find(of, p.function, &Parameter::function);
            if (same != of.end())
                *same = p;
            else
                of.push_back(p);
        }
    }
    out.sea_level = its.whole("sea_level"), out.mob_generation = !its.flag("disable_mob_generation");
    if (its.good() && its.has("aquifers")) {
        out.aquifers = true;
        within("aquifers", [&](Record& aquifer) {
            static constexpr std::string_view kNames[] = {
                "barrier", "fluid_level_floodedness", "fluid_level_spread", "lava", "exclusion", "surface_level"};
            for (usize i = 0; i < std::size(kNames); ++i) out.aquifer[i] = function_files_.function(aquifer, kNames[i]);
        });
    }
    out.legacy_random = its.flag("legacy_random_source");
    // (What stands on a player's screen of the functions here: read, for a file in which one is wrong is wrong; and nobody asks.)
    for (const Record::Both& one :
         its.good() && its.has("debug_functions") ? its.elements("debug_functions") : std::vector<Record::Both>()) {
        std::string why;
        Record entry(r_, one.json, nbt::Tag{}, why);
        entry.text("label"), function_files_.function(entry, "function");
        if (!entry.good()) its.no(std::move(why));
    }
    if (!its.good()) return kNone;
    settings_.push_back(std::move(out));
    return static_cast<u32>(settings_.size() - 1);
}

bool Generators::preset(u32 number, i32 level_min_y, i32 level_height, wg::Preset& out, std::string& why) {
    const Settings& its = settings_[number];
    out.level_min_y = level_min_y, out.level_height = level_height;
    // NoiseSettings.clampToHeightAccessor: what of the noise lies in the level.
    out.min_y = std::max(its.min_y, level_min_y), out.noise_under = out.min_y - its.min_y;
    out.height = std::max(std::min(its.min_y + its.height, level_min_y + level_height) - out.min_y, 0);
    // WorldGenerationContext: "Math.max(heightAccessor.getMinY(), generator.getMinY())", "Math.min(heightAccessor.getHeight(),
    // generator.getGenDepth())" - which is not what clampToHeightAccessor says where the noise begins above the level's bottom.
    out.gen_depth = std::min(its.height, level_height);
    out.sea_level = its.sea_level, out.default_block = its.default_block, out.default_fluid = its.default_fluid;
    out.legacy_random = its.legacy_random, out.aquifers = its.aquifers, out.mob_generation = its.mob_generation;
    worldgen::Compiler compiler(functions_, noises_.ranges, program_);
    const auto sampler = [&](u32 function, u16& to, std::string_view what) {
        const u32 node = compiler.sampler(function, why);
        if (node == worldgen::Compiler::kNone) return why += " (" + std::string(what) + ")", false;
        to = static_cast<u16>(node);
        return true;
    };
    u16* const router[] = {&out.temperature, &out.vegetation, &out.continents,          &out.erosion,
                           &out.depth,       &out.ridges,     &out.chunk_surface_level, &out.final_density};
    static constexpr std::string_view kRouter[] = {"temperature", "vegetation", "continents",          "erosion",
                                                   "depth",       "ridges",     "chunk_surface_level", "final_density"};
    for (usize i = 0; i < std::size(router); ++i)
        if (!sampler(its.router[i], *router[i], kRouter[i])) return false;
    out.aquifer = {};
    u16* const aquifer[] = {&out.aquifer.barrier, &out.aquifer.floodedness, &out.aquifer.spread,
                            &out.aquifer.lava,    &out.aquifer.exclusion,   &out.aquifer.surface_level};
    for (usize i = 0; its.aquifers && i < std::size(aquifer); ++i)
        if (!sampler(its.aquifer[i], *aquifer[i], "aquifers")) return false;
    out.spawn = {static_cast<u32>(spawn_points_.size()), static_cast<u32>(its.spawn.size()),
                 static_cast<u32>(spawn_parameters_.size())};
    for (const std::vector<Parameter>& point : its.spawn) {
        if (point.size() > 0xFFFF) return why = "A point of the spawn target has more than 65535 parameters", false;
        spawn_points_.push_back(static_cast<u16>(point.size()));
        for (const Parameter& p : point) {
            u16 node;
            if (!sampler(p.function, node, "spawn_target")) return false;
            spawn_parameters_.push_back({node, p.min, p.max});
        }
    }
    RuleReader::World world{{out.min_y, out.gen_depth, its.sea_level}, compiler, material_};
    out.first_vein = static_cast<u16>(material_.veins.size());
    const usize rules = material_.rules.size();
    if (!rules_.compile(its.rule, world, out.material_root, why)) return why += " (material_rule)", false;
    // (A block may be asked all of them one after the other, and a chunk has a hundred thousand.)
    constexpr usize kMostRules = 10'000;
    if (material_.rules.size() - rules > kMostRules)
        return why = "The rule of its surface is made of more than ten thousand (material_rule)", false;
    out.veins = static_cast<u16>(material_.veins.size() - out.first_vein);
    out.caches = static_cast<u16>(compiler.caches());
    constexpr u32 kSet = wg::kBlendedMinLimit + wg::kBlendedMaxLimit + wg::kBlendedMain;
    if (compiler.first_set() + compiler.sets() * kSet > 0xFFFF)
        return why = "There are too many kinds of old_blended_noise", false;
    out.blended_layers = static_cast<u16>(compiler.first_set()), out.blended_sets = static_cast<u16>(compiler.sets());
    out.nether_noises = static_cast<u8>(compiler.nether_noises() | world.nether << 1);
    for (u32 i = 0; compiler.nether_noises() && i < 2; ++i)
        if (!noises_.nether_wrong[i].empty()) return why = noises_.nether_wrong[i], false;
    return affordable(out, why);
}

bool Generators::affordable(const wg::Preset& p, std::string& why) const {
    const worldgen::Program program{program_.nodes, program_.select, program_.coordinates, program_.splines, program_.points};
    // What each noise comes to at the most, and what it is made of.
    std::vector<float> most, blended, amplitudes;
    std::vector<u32> layers;
    for (const wg::Noise& n : noises_.noises) {
        amplitudes.clear();
        for (u32 i = 0; i < n.layers; ++i) amplitudes.push_back(noises_.layers[n.first_layer + i].amplitude);
        most.push_back(worldgen::Bounds::most_of(amplitudes, false)), layers.push_back(n.layers);
    }
    const wg::BlendedLayer* layer = program_.blended.data() + p.blended_layers;
    for (u32 set = 0; set < p.blended_sets; ++set)
        for (const u32 count : {wg::kBlendedMinLimit, wg::kBlendedMaxLimit, wg::kBlendedMain}) {
            amplitudes.clear();
            for (u32 i = 0; i < count; ++i) amplitudes.push_back((layer++)->amplitude);
            blended.push_back(worldgen::Bounds::most_of(amplitudes, true));
        }
    const worldgen::Bounds bounds(program, std::move(most), std::move(blended));
    worldgen::Costs costs(program, bounds, layers, p.caches);
    // Over a chunk, and at one place - in the middle of the world and at two of its ends, for a cell that is wider than a chunk
    // lies about it as it may.
    constexpr i32 kPlaces[][2] = {{0, 0}, {29'999'952, -29'999'952}, {-30'000'000, 29'999'984}};
    const auto over = [&](u32 node, i32 height) {
        for (const auto& [x, z] : kPlaces)
            if (!costs.over(node, {16, height, 16, x, p.min_y, z}, why)) return false;
        return true;
    };
    const auto at = [&](u32 node) {
        for (const auto& [x, z] : kPlaces)
            if (!costs.at(node, x + 1, p.min_y + 3, z + 1, why)) return false;
        return true;
    };
    const i32 height = std::max(p.height, 16);
    const auto say = [&](std::string_view what) { return why += " (" + std::string(what) + ")", false; };
    if (!over(p.final_density, height)) return say("final_density");
    for (const u32 node : {p.temperature, p.vegetation, p.continents, p.erosion, p.depth, p.ridges})
        if (!over(node, height) || !at(node)) return say("noise_router");
    if (!over(p.chunk_surface_level, 1) || !at(p.chunk_surface_level)) return say("chunk_surface_level");
    if (p.aquifers) {
        if (!over(p.aquifer.surface_level, 1)) return say("aquifers");
        for (const u32 node : {p.aquifer.barrier, p.aquifer.floodedness, p.aquifer.spread, p.aquifer.lava, p.aquifer.exclusion,
                               p.aquifer.surface_level})
            if (!at(node)) return say("aquifers");
    }
    // (Of the veins vanilla samples every one over every chunk, whether anybody comes to ask or not.)
    u64 of_veins = 0;
    for (u32 i = 0; i < p.veins; ++i) {
        const wg::OreVein& v = material_.veins[p.first_vein + i];
        for (const u32 node : {v.density, v.richness}) {
            if (!over(node, height)) return say("material_rule");
            of_veins += costs.last();
        }
        if (!at(v.filler_gap)) return say("material_rule");
        if (of_veins > worldgen::Costs::kMostOfAChunk)
            return why = "Its ore veins take longer to work out than a server has", say("material_rule");
    }
    for (usize i = p.spawn.parameter; i < spawn_parameters_.size(); ++i)
        if (!at(spawn_parameters_[i].node)) return say("spawn_target");
    return true;
}

void Generators::put(base::LiveRows& rows) {
    sources.put(rows);
    rows.take(wg::kNoises, std::move(noises_.noises));
    rows.take(wg::kNoiseLayers, std::move(noises_.layers));
    rows.take(wg::kNodes, std::move(program_.nodes));
    rows.take(wg::kSelect, std::move(program_.select));
    rows.take(wg::kSelectThresholds, std::move(program_.thresholds));
    rows.take(wg::kSplineCoordinates, std::move(program_.coordinates));
    rows.take(wg::kSplines, std::move(program_.splines));
    rows.take(wg::kSplinePoints, std::move(program_.points));
    rows.take(wg::kBlendedLayers, std::move(program_.blended));
    rows.take(wg::kMaterialRules, std::move(material_.rules));
    rows.take(wg::kRuleChildren, std::move(material_.children));
    rows.take(wg::kMaterialConditions, std::move(material_.conditions));
    rows.take(wg::kConditionBiomes, std::move(material_.biomes));
    rows.take(wg::kOreVeins, std::move(material_.veins));
    rows.take(wg::kRandomNames, std::move(material_.names));
    const std::span<const std::string> names = rows.hold(std::move(material_.name_text));
    rows.take(wg::kRandomNameText, std::vector<std::string_view>(names.begin(), names.end()));
    rows.take(wg::kSpawnPoints, std::move(spawn_points_));
    rows.take(wg::kSpawnParameters, std::move(spawn_parameters_));
    rows.take(wg::kPresets, std::move(presets));
}

bool Generators::in_another_level(u32 at, i32 min_y, i32 height, std::string& why) {
    const u32 settings = settings_of(r_.numbers.of(kSettings).find(kOfTheJar[at]));
    // (That there is none was said where the three were read, or is no matter: read_generation.)
    return settings == kNone || preset(settings, min_y, height, presets[at], why);
}

void read_generation(const Reading& r, Once& out) {
    // (Behind a `/reload` the worlds are what they were: nothing is generated otherwise in the middle of one.)
    if (out.again || !Generators::wanted(r)) return;
    Generators& made = Generators::of(r, out);
    const Numbers::Of& entries = r.numbers.of(kSettings);
    for (usize i = 0; i < std::size(kOfTheJar) && !r.files.may().over(); ++i) {
        const wg::Preset& own = wg::jar::kPresets[i];
        const u32 settings = made.settings_of(entries.find(kOfTheJar[i]));
        std::string why;
        const auto wrong = [&](std::string what) {
            r.problems.wrong(kSettings, std::string(own.dimension) + ": " + std::move(what));
        };
        if (settings == Generators::kNone) {
            // (A file in which something is wrong was said to be so; one that a filter took away leaves its world without any.)
            if (r.problems.none()) wrong("there is no " + std::string(kOfTheJar[i]) + ", which it is made by");
            continue;
        }
        if (!made.preset(settings, own.level_min_y, own.level_height, made.presets[i], why))
            wrong(std::string(kOfTheJar[i]) + ": " + why);
        // The world preset "normal" has the lists of biomes by their names, the end its own source.
        if (own.biome_source == wg::BiomeSource::kMultiNoise && !made.sources.of_the_list(kOfTheJar[i], made.presets[i], why))
            wrong(why);
    }
}

}  // namespace server::packs
