// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/carvers.hpp"

#include <iterator>
#include <string>
#include <string_view>
#include <utility>

#include "server/packs/float_provider.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/world.hpp"
#include "server/packs/read/world_rows.hpp"

namespace server::packs {

namespace wg = proto::gen::worldgen;

namespace {

constexpr std::string_view kCarver = "worldgen/carver";
constexpr usize kMostRows = 0xFFFF;  // (a biome names a row with sixteen bits)
constexpr u64 kSteps = 2000;         // of one, to the allowance
// What a carver may be told to do: vanilla has no end to it but the numbers' own. Every one that begins within eight chunks is
// followed for every chunk, and a hundred and twelve steps is what a cave's tunnel is long.
constexpr i32 kMostCaves = 256;    // that begin in a chunk at once (the jar's: fifteen)
constexpr float kMostSize = 1e4f;  // how wide and how high anything is, and what it is taken by
constexpr float kMostLength = 64;  // how many times a hundred and twelve blocks a canyon is long (the jar's: one)

wg::FloatProvider float_of(Record& in, std::string_view key, float least = -kMostSize, float most = kMostSize) {
    static constexpr wg::FloatKind kKinds[] = {wg::FloatKind::kConstant, wg::FloatKind::kUniform, wg::FloatKind::kClampedNormal,
                                               wg::FloatKind::kTrapezoid};  // FloatProvider::Kind
    const FloatProvider its = read_float_provider(in, key, least, most);
    return {kKinds[its.kind], its.v[0], its.v[1], its.v[2], its.v[3]};
}

}  // namespace

bool CarverRows::carver(Record& its, wg::Carver& out) {
    if (!r_.files.may().step(kSteps) || !r_.files.may().keep(sizeof(wg::Carver))) return its.no(r_.files.may().why());
    constexpr wg::FloatProvider kNothing{wg::FloatKind::kConstant, 0.0f, 0.0f, 0.0f, 0.0f};
    out = {};
    out.room_vertical_radius_multiplier = out.horizontal_radius_multiplier = out.vertical_radius_multiplier = kNothing;
    out.start_vertical_radius_multiplier = out.floor_level = out.vertical_rotation = out.distance_factor = kNothing;
    out.horizontal_radius_factor = out.y_scale = kNothing, out.width_smoothness = 1;
    const std::string type = its.id("type");
    if (!its.good()) return false;
    out.canyon = type == "minecraft:canyon";
    if (!out.canyon && type != "minecraft:cave")
        return its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/carver_type]: " + type);
    WorldRows& shared = world_rows_of(r_, out_);
    out.probability = its.number("probability", 0.0f, 1.0f);
    if (its.good() && !its.has("y")) its.no("No key y");
    if (its.good()) {
        const auto height = shared.height(its, its.look("y"));
        if (its.good()) out.y = shared.keep(its, height);
    }
    if (out.canyon) {
        out.vertical_rotation = float_of(its, "vertical_rotation");
        its.within("shape", [&](Record& shape) {
            out.distance_factor = float_of(shape, "distance_factor", -kMostSize, kMostLength);
            out.thickness = float_of(shape, "thickness");
            out.width_smoothness = shape.whole("width_smoothness", 1);
            out.horizontal_radius_factor = float_of(shape, "horizontal_radius_factor");
            out.vertical_radius_default_factor = shape.number("vertical_radius_default_factor", -kMostSize, kMostSize);
            out.vertical_radius_center_factor = shape.number("vertical_radius_center_factor", -kMostSize, kMostSize);
            out.y_scale = float_of(shape, "y_scale");
        });
        return its.good();
    }
    std::string why;
    out.count = shared.number(its, "count", why, 0, kMostCaves);
    out.thickness = float_of(its, "thickness", 0.0f);
    out.weird_thickness_bias = its.flag_or("weird_thickness_bias", false);
    out.room_vertical_radius_multiplier = float_of(its, "room_vertical_radius_multiplier");
    out.horizontal_radius_multiplier = float_of(its, "horizontal_radius_multiplier");
    out.vertical_radius_multiplier = float_of(its, "vertical_radius_multiplier");
    if (its.has("start_vertical_radius_multiplier"))
        out.start_vertical_radius_multiplier = float_of(its, "start_vertical_radius_multiplier");
    else
        out.start_vertical_radius_multiplier.a = 1.0f;
    out.floor_level = float_of(its, "floor_level", -1.0f, 1.0f);
    return its.good();
}

CarverRows::CarverRows(const Reading& r, Once& out)
    : r_(r), out_(out), rows_(r.rows(kCarver, std::span<const wg::Carver>(wg::jar::kCarvers))) {
    const Numbers::Of& entries = r.numbers.of(kCarver);
    r.each(kCarver, [&](const Element& e, std::string& why) {
        Record its(r, e.json, nbt::Tag{}, why);
        wg::Carver row;
        if (!its.good() || !carver(its, row)) return false;
        if (const u32 number = entries.find(e.id); number < rows_.size()) rows_[number] = row;
        return true;
    });
}

u32 CarverRows::written_out(Record& its) {
    wg::Carver row;
    if (!its.good() || !carver(its, row)) return Numbers::kNone;
    if (rows_.size() >= kMostRows) return its.no("There are more than 65535 carvers"), Numbers::kNone;
    rows_.push_back(row);
    return static_cast<u32>(rows_.size() - 1);
}

void CarverRows::put(base::LiveRows& rows) { rows.take(wg::kCarvers, std::move(rows_)); }

CarverRows& carver_rows_of(const Reading& r, Once& out) {
    if (!out.carvers) out.carvers = std::make_shared<CarverRows>(r, out);
    return *out.carvers;
}

void read_carvers(const Reading& r, Once& out) {
    if (r.wants(kCarver)) carver_rows_of(r, out);
}

u32 row_of_carver(const Reading&, Once&, u32 number, std::string&) { return number; }
u32 written_out_carver(const Reading& r, Record& its, Once& made) { return carver_rows_of(r, made).written_out(its); }

}  // namespace server::packs
