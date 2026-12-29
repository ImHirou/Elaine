// SPDX-License-Identifier: GPL-3.0-or-later
// What worlds of noise are made by (worldgen/noise_settings: net.minecraft.world.level.levelgen.NoiseGeneratorSettings, 26.3),
// out of the files: the settings with all that they name - the noises, the density functions, the material rules -, and for each
// world that goes by one of them a preset, the row a worldgen::NoiseWorld is made of, compiled as that world's RandomState
// compiles it.
//
// Every kind of these files is read whole where a pack has touched any of them (wanted), and every preset is made anew: one
// function that is another now may be in all of them.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/read/density.hpp"
#include "server/packs/read/noises.hpp"
#include "server/packs/read/rules.hpp"
#include "server/packs/read/sources.hpp"
#include "server/packs/reading.hpp"
#include "worldgen/compile.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

struct Once;

class Generators {
  public:
    static constexpr u32 kNone = ~0u;

    // Whether a pack says anything of what a world of noise is made by.
    static bool wanted(const Reading& r);
    // Those of a reading: read when the first asks for them, by whichever reader that is, and there till the last is done.
    // **Whoever has a world of its own - a dimension of a pack's - makes a preset by them and adds it** (preset, sources,
    // presets).
    static Generators& of(const Reading& r, Once& out);
    // Reads all there is. What is wrong with a file is a problem.
    Generators(const Reading& r, base::LiveRows& hold);

    // NoiseGeneratorSettings.CODEC, of a field of whatever goes by them (a dimension's `generator.settings`): an entry's name, or
    // some that are written out. A number for preset(); kNone, and `in` has what is wrong.
    u32 settings(Record& in, std::string_view key);
    // ...of an entry, by its number. kNone: there is none that could be read.
    u32 settings_of(u32 entry) const { return entry < named_.size() ? named_[entry] : kNone; }

    // A preset of some settings in a level of these heights (LevelHeightAccessor). `out` is a preset with what is not the
    // settings' to say - its name, its dimension, its biomes and their source, its carvers -, and is given all the rest. False,
    // with `why`: vanilla ends in an exception as the world is made or with its first chunk, or it is more than is done.
    bool preset(u32 settings, i32 level_min_y, i32 level_height, proto::gen::worldgen::Preset& out, std::string& why);

    // DensityFunction.REFERENCE_CODEC, of a field of a CornerConstraint (pools.cpp): the function's place among those that any
    // preset is to have for them. To be asked ahead of the first preset. 0, and `in` has what is wrong.
    u16 corner(Record& in, std::string_view key);
    bool has_corners() const { return !corners_.empty(); }

    // One of the three once more, as it is in a level of other heights - of which a pack's dimension type says that. False, with
    // `why`, as above.
    bool in_another_level(u32 at, i32 min_y, i32 height, std::string& why);

    // Where a world has its biomes from, which is not the settings' to say: into the same preset.
    BiomeSources sources;
    // The rows of proto::gen::worldgen::kPresets: the jar's three worlds, made anew of the files as they are now, and what is
    // added.
    std::vector<proto::gen::worldgen::Preset> presets;

    // All the rows in the place of the program's: when no more is asked for (read_kinds).
    void put(base::LiveRows& rows);

  private:
    struct Parameter {  // SpawnTargetPoint: a function of the climate, and where its value should lie
        u32 function;
        i64 min, max;
    };
    struct Settings {
        i32 min_y = 0, height = 0, sea_level = 0;
        u16 default_fluid = 0;
        bool legacy_random = false, mob_generation = true, aquifers = false;
        u32 router[8] = {};   // in the order of NoiseRouter
        u32 aquifer[6] = {};  // in that of proto::gen::worldgen::Aquifers
        u32 rule = kNone;
        std::vector<std::vector<Parameter>> spawn;
    };
    u32 written_out(Record& its);
    // Whether a server can ask for all that a preset asks for, as often as it does: a world that costs too much is refused
    // (worldgen/budget.hpp). What a chunk of it takes is said in the preset.
    bool affordable(proto::gen::worldgen::Preset& preset, std::string& why);

    const Reading& r_;
    NoiseRows noises_;
    worldgen::Functions functions_;
    FunctionReader function_files_;
    RuleReader rules_;
    std::vector<Settings> settings_;
    std::vector<u32> named_;  // by the entry's number
    // The rows of all presets, one behind the other, the jar's first.
    worldgen::ProgramRows program_;
    MaterialRows material_;
    std::vector<u16> spawn_points_;
    std::vector<proto::gen::worldgen::SpawnParameter> spawn_parameters_;
    std::vector<u32> corners_;  // the functions of the constraints
    std::vector<proto::gen::worldgen::CornerNode> corner_nodes_;
};

// Climate.Parameter.CODEC, of a field: a number from -2 to 2, two of them or {min, max}, each as the climate counts
// (Climate.quantizeCoord). False, and `in` has what is wrong.
bool read_climate_span(const Reading& r, Record& in, yyjson_val* its, i64& min, i64& max);

}  // namespace server::packs
