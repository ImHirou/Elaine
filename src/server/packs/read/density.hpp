// SPDX-License-Identifier: GPL-3.0-or-later
// Density functions out of the files (net.minecraft.world.level.levelgen.densityfunction: DensityFunction.CODEC and the codec of
// every type, 26.4) into worldgen::Functions, whose compiler makes the rows of the density program of them
// (worldgen/compile.hpp).
#pragma once

#include <string>
#include <string_view>

#include "server/packs/record.hpp"
#include "worldgen/functions.hpp"

namespace server::packs {

class FunctionReader {
  public:
    static constexpr u32 kNone = worldgen::Function::kNone;

    FunctionReader(const Reading& r, worldgen::Functions& to) : r_(r), to_(to) {}

    // Every file of worldgen/density_function, each the entry it is (Functions::define). One that is none is a problem.
    void read_all();

    // DensityFunction.CODEC, of a field and of what stands somewhere else: a number, an entry's name, or one that is written out.
    // kNone, and `in` has what is wrong.
    u32 function(Record& in, std::string_view key);
    u32 function(Record& in, yyjson_val* its);
    u32 function_or(Record& in, std::string_view key, u32 otherwise) { return in.has(key) ? function(in, key) : otherwise; }
    // DensityFunction.REFERENCE_CODEC: an entry's name and nothing else.
    u32 named(Record& in, std::string_view name);

  private:
    u32 written_out(Record& its);
    u32 curve(Record& in, yyjson_val* its, float& constant);
    u32 noise(Record& its);
    i32 end(Record& its, std::string_view key, u32& anchors);

    const Reading& r_;
    worldgen::Functions& to_;
    std::string why_;  // of what stands within: it is said by whoever it stands in
};

}  // namespace server::packs
