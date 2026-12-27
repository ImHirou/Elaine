// SPDX-License-Identifier: GPL-3.0-or-later
// The carvers (worldgen/carver: net.minecraft.world.level.levelgen.carver.WorldCarver and its two kinds, 26.3) out of the files:
// rows of proto::gen::worldgen::kCarvers, for whoever names one - a biome, by a carver's name or with one that it has written out
// (read/world.hpp). What they draw by - how high, how many - are rows that they share with features and structures (WorldRows).
#pragma once

#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

class CarverRows {
  public:
    // Every file there is; what is wrong with one is a problem. An entry of the registry has the row of its number.
    CarverRows(const Reading& r, Once& out);

    // WorldCarver.DIRECT_CODEC: a carver that stands where one is named, in a row of its own behind the registry's.
    // Numbers::kNone, and `its` has what is wrong.
    u32 written_out(Record& its);

    void put(base::LiveRows& rows);

  private:
    bool carver(Record& its, proto::gen::worldgen::Carver& out);

    const Reading& r_;
    Once& out_;
    std::vector<proto::gen::worldgen::Carver> rows_;
};

// Those of this reading, made when they are first asked for.
CarverRows& carver_rows_of(const Reading& r, Once& out);

}  // namespace server::packs
