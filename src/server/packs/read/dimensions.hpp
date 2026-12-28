// SPDX-License-Identifier: GPL-3.0-or-later
// A dimension as files say it - LevelStem.CODEC: what it is (a dimension type) and what makes its chunks (ChunkGenerator.CODEC)
// -, for whoever has one: a data pack's `dimension/`, a preset of the worlds a server may be made with.
#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/dimensions.hpp"
#include "server/packs/once.hpp"
#include "server/packs/record.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

// The dimensions of a run as they were read (Once::dimensions): the program's three first, with what a pack has put in the place
// of any, then those that packs add, by their numbers.
struct ReadDimensions {
    std::vector<DimensionRow> rows;
    std::vector<std::unique_ptr<const world::FlatSettings>> flat;  // DimensionRow::flat, by the same place
};
// ...or, where no pack says anything of them, the program's three.
std::span<const DimensionRow> dimensions_of(const Once& made);

class Stems {
  public:
    // `into`: as many rows as there are to be. `kept`: not so, and they are looked at alone: nobody makes a dimension of them.
    Stems(const Reading& r, Once& out, ReadDimensions& into, bool kept = true) : r_(r), out_(out), into_(into), kept_(kept) {}

    // The dimension of the number `at`, which is called so, into its row. One of the three has the preset of its number, any
    // other one more. False, and the record has what is wrong. `settings`: it is one of layers that `generator-settings` has
    // described (read_flat_settings).
    bool read(Record& in, u32 at, std::string_view name, bool settings = false);
    // One of the three of which no pack has a file: it is what it was, but for its type, which one may have said anew. False,
    // with `why`: nothing can be of that.
    bool stays(u32 at, std::string& why) const;

  private:
    void noise(Record& generator, u32 at, DimensionRow& row);
    void without_noise(u32 at, DimensionRow& row);
    void has_preset(u32 at, DimensionRow& row, const proto::gen::worldgen::Preset& preset);
    const proto::gen::dimension::Type& type_of(u32 type) const;

    const Reading& r_;
    Once& out_;
    ReadDimensions& into_;
    const bool kept_;
};

// FlatLevelGeneratorSettings.CODEC, of the record that is one. `settings`: it is what `generator-settings` says, of which vanilla
// takes what there is of it - "resultOrPartial(LOGGER::error)" -: a layer that is none is left out, layers that are too high all
// together are as high as they may be, and a flag that is none is not set; the log says so. Without a list of layers it is
// nothing.
void read_flat_settings(const Reading& r, Once& made, Record& in, world::FlatSettings& out, bool settings = false);

}  // namespace server::packs
