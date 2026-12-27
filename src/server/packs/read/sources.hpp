// SPDX-License-Identifier: GPL-3.0-or-later
// Where a world of noise has its biomes from (net.minecraft.world.level.biome.BiomeSource and its four kinds, 26.3), out of the
// files: a dimension's `biome_source`. Every kind there is has rows: the boxes of a climate, the tiles of a checkerboard.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/record.hpp"
#include "worldgen/climate_tree.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

class BiomeSources {
  public:
    explicit BiomeSources(const Reading& r);

    // Whether a pack says anything of the lists that a source may name (worldgen/multi_noise_biome_source_parameter_list).
    static bool wanted(const Reading& r);
    // Every one of those lists. What is wrong with a file is a problem.
    void read_all();

    // BiomeSource.CODEC, of a field: what it says is put into `preset`, and which biomes there can be at all, as a set and in
    // their order: worlds place the features of those, and of no other. False, and `in` has what is wrong.
    bool source(Record& in, std::string_view key, proto::gen::worldgen::Preset& preset);
    // ...one that is of a single biome (FixedBiomeSource).
    void fixed(u16 biome, proto::gen::worldgen::Preset& preset);
    // A source that is of the jar's own - a preset has it already -, by its list as the files have it now.
    bool of_the_list(std::string_view name, proto::gen::worldgen::Preset& preset, std::string& why);

    // Those a preset has by now, in their order.
    std::span<const u16> biomes_of(const proto::gen::worldgen::Preset& preset) const {
        return std::span(biomes_).subspan(preset.first_biome, preset.biome_count);
    }

    void put(base::LiveRows& rows);

  private:
    void read_list(Record& its);
    bool climate(Record& in, yyjson_val* biomes, proto::gen::worldgen::Preset& preset);
    void possible(std::span<const u16> biomes, proto::gen::worldgen::Preset& preset);
    void of_the_jar(u32 preset_of, proto::gen::worldgen::Preset& preset);

    const Reading& r_;
    base::LiveRows held_;  // the sets of biomes that presets point to
    std::vector<proto::gen::worldgen::ClimateNode> nodes_;
    std::vector<u16> squares_, biomes_;  // kBiomeSquares and kPresetBiomes
    std::vector<i32> lists_;             // by the entry's number: a preset of the jar's whose list it is; -1: none
    i32 list_ = -1;                      // ...of the one that is read
};

}  // namespace server::packs
