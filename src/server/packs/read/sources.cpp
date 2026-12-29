// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/sources.hpp"

#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <utility>

#include "base/bits.hpp"
#include "server/packs/read/generation.hpp"

namespace server::packs {

namespace wg = proto::gen::worldgen;

namespace {

constexpr std::string_view kLists = "worldgen/multi_noise_biome_source_parameter_list", kBiomes = "worldgen/biome";
constexpr usize kMostSquares = 0xFFFF;

}  // namespace

bool BiomeSources::wanted(const Reading& r) { return r.wants(kLists); }

BiomeSources::BiomeSources(const Reading& r)
    : r_(r),
      nodes_(std::begin(wg::jar::kClimate), std::end(wg::jar::kClimate)),
      squares_(std::begin(wg::jar::kBiomeSquares), std::end(wg::jar::kBiomeSquares)),
      biomes_(std::begin(wg::jar::kPresetBiomes), std::end(wg::jar::kPresetBiomes)) {}

// MultiNoiseBiomeSourceParameterList.DIRECT_CODEC: the name of a list that is code, and there are two (Preset.BY_NAME).
void BiomeSources::read_list(Record& its) {
    const std::string preset = its.id("preset");
    list_ = preset == "minecraft:overworld" ? static_cast<i32>(wg::preset::kOverworld)
            : preset == "minecraft:nether"  ? static_cast<i32>(wg::preset::kNether)
                                            : -1;
    if (its.good() && list_ < 0) its.no("Unknown preset: " + preset);
}

void BiomeSources::read_all() {
    const Numbers::Of& entries = r_.numbers.of(kLists);
    lists_.assign(entries.count(), -1);
    r_.each(kLists, [&](const Element& e, std::string& why) {
        Record its(r_, e.json, nbt::Tag{}, why);
        if (its.good()) read_list(its);
        if (!its.good()) return false;
        lists_[entries.find(e.id)] = list_;
        return true;
    });
}

// What a source can come to, each where it is named first: possibleBiomes is "collectPossibleBiomes().distinct()", put into a
// set that keeps that order. (Which of two biomes stands first is which of their features comes first, and by that what every
// feature is seeded with: worldgen::FeatureOrder.)
void BiomeSources::possible(std::span<const u16> all, wg::Preset& preset) {
    base::Bits has;
    preset.first_biome = static_cast<u32>(biomes_.size());
    for (const u16 biome : all)
        if (!has.has(biome)) has.set(biome), biomes_.push_back(biome);
    preset.biome_count = static_cast<u16>(biomes_.size() - preset.first_biome);
    const base::BitView set = has;
    preset.biomes = {held_.hold(std::vector<u64>(set.words, set.words + set.count)).data(), set.count};
}

void BiomeSources::of_the_jar(u32 of, wg::Preset& preset) {
    const wg::Preset& its = wg::jar::kPresets[of];
    preset.biome_source = wg::BiomeSource::kMultiNoise, preset.climate_root = its.climate_root;
    preset.biomes = its.biomes, preset.first_biome = its.first_biome, preset.biome_count = its.biome_count;
}

bool BiomeSources::of_the_list(std::string_view name, wg::Preset& preset, std::string& why) {
    const u32 entry = r_.numbers.find(kLists, name);
    if (entry >= lists_.size() || lists_[entry] < 0)
        return why = "There is no " + std::string(name) + " among the lists of biomes by climate", false;
    of_the_jar(static_cast<u32>(lists_[entry]), preset);
    return true;
}

// Climate.ParameterList.codec(Biome.CODEC.fieldOf("biome")), of the elements of `biomes`.
bool BiomeSources::climate(Record& in, yyjson_val* json, wg::Preset& preset) {
    if (!yyjson_is_arr(json)) return in.no("Not a json array (biomes)");
    if (yyjson_arr_size(json) == 0) return in.no("List must have contents (biomes)");
    static constexpr std::string_view kParameters[] = {"temperature", "humidity", "continentalness",
                                                       "erosion",     "depth",    "weirdness"};
    std::vector<worldgen::ClimatePoint> points;
    std::vector<u16> biomes;
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(json, i, n, one) {
        if (!r_.files.may().step(2000) || !r_.files.may().keep(4 * sizeof(worldgen::ClimatePoint)))
            return in.no(r_.files.may().why());
        std::string why;
        Record its(r_, one, nbt::Tag{}, why);
        worldgen::ClimatePoint point{};
        point.biome = static_cast<u16>(its.entry("biome", kBiomes));
        if (yyjson_val* const parameters = its.good() ? its.look("parameters").json : nullptr) {
            std::string wrong;
            Record of(r_, parameters, nbt::Tag{}, wrong);
            for (usize k = 0; k < std::size(kParameters) && of.good(); ++k) {
                yyjson_val* const span = of.look(kParameters[k]).json;
                if (!span)
                    of.no("No key " + std::string(kParameters[k]));
                else
                    read_climate_span(r_, of, span, point.min[k], point.max[k]);
            }
            // "(long) (offset * 10000.0f)"
            point.min[6] = point.max[6] = static_cast<i64>(of.number("offset", 0.0f, 1.0f) * 10000.0f);
            if (!of.good()) its.no(std::move(wrong));
        } else {
            its.no("No key parameters");
        }
        if (!its.good()) return in.no(std::move(why));
        points.push_back(point);
        biomes.push_back(point.biome);
    }
    // Climate.ParameterList.validate: no two biomes at one place, as far as they have an offset in common.
    if (!r_.files.may().step(points.size() * points.size())) return in.no(r_.files.may().why());
    for (usize a = 0; a < points.size(); ++a)
        for (usize b = a + 1; b < points.size(); ++b) {
            const worldgen::ClimatePoint &its = points[a], &other = points[b];
            if (its.biome == other.biome || its.min[6] != other.min[6]) continue;
            bool apart = false;
            for (usize k = 0; k < std::size(kParameters) && !apart; ++k)
                apart = (its.min[k] != other.min[k] || its.max[k] != other.max[k]) &&
                        std::max(its.min[k], other.min[k]) >= std::min(its.max[k], other.max[k]);
            if (!apart)
                return in.no("Two biomes have the same climate: the entries " + std::to_string(a) + " and " + std::to_string(b) +
                             " (biomes)");
        }
    std::string why;
    const u32 root = worldgen::append_climate_tree(points, nodes_, why);
    if (root == ~0u) return in.no(std::move(why));
    preset.biome_source = wg::BiomeSource::kMultiNoise, preset.climate_root = static_cast<u16>(root);
    possible(biomes, preset);
    return true;
}

void BiomeSources::fixed(u16 biome, wg::Preset& preset) {
    preset.biome_source = wg::BiomeSource::kFixed, preset.first_square = static_cast<u32>(squares_.size()), preset.squares = 1;
    squares_.push_back(biome);
    possible(std::span(squares_).last(1), preset);
}

bool BiomeSources::source(Record& in, std::string_view key, wg::Preset& preset) {
    if (!in.good()) return false;
    yyjson_val* const json = in.look(key).json;
    if (!json) return in.no("No key " + std::string(key));
    std::string why;
    Record its(r_, json, nbt::Tag{}, why);
    const std::string type = its.id("type");
    if (!its.good()) {
        // (it is said below)
    } else if (type == "minecraft:fixed") {
        // (Biome.CODEC takes one that is written out, too - which no chunk could be kept with, for it has no name.)
        const u32 biome = its.entry("biome", kBiomes);
        if (its.good()) fixed(static_cast<u16>(biome), preset);
    } else if (type == "minecraft:checkerboard") {
        const std::vector<u32> biomes = its.entries("biomes", kBiomes);
        const i32 scale = its.whole_or("scale", 2, 0, 62);
        if (its.good() && biomes.empty()) its.no("A checkerboard of no biomes: / by zero");
        if (its.good() && (biomes.size() > kMostSquares || squares_.size() + biomes.size() > (1u << 24)))
            its.no("A checkerboard of more than 65535 biomes");
        if (its.good()) {
            preset.biome_source = wg::BiomeSource::kCheckerboard, preset.first_square = static_cast<u32>(squares_.size());
            preset.squares = static_cast<u16>(biomes.size());
            preset.square_shift = static_cast<u8>((scale + 2) & 31);  // ("quartX >> bitShift", of an int: its low five bits)
            for (const u32 biome : biomes) squares_.push_back(static_cast<u16>(biome));
            possible(std::span(squares_).last(biomes.size()), preset);
        }
    } else if (type == "minecraft:the_end") {
        preset.biome_source = wg::BiomeSource::kTheEnd;
        std::vector<u16> biomes;
        for (const std::string_view name : {"minecraft:the_end", "minecraft:end_highlands", "minecraft:end_midlands",
                                            "minecraft:small_end_islands", "minecraft:end_barrens"}) {
            const u32 biome = r_.numbers.find(kBiomes, name);
            if (biome == Numbers::kNone) its.no("Can't access registry element: " + std::string(name));
            biomes.push_back(static_cast<u16>(biome));
        }
        if (its.good()) possible(biomes, preset);
    } else if (type == "minecraft:multi_noise") {
        // "Codec.mapEither(DIRECT_CODEC, PRESET_CODEC)": a list that can be read, or else the name of one.
        yyjson_val* const biomes = its.look("biomes").json;
        yyjson_val* const list = its.look("preset").json;
        std::string wrong;
        Record direct(r_, json, nbt::Tag{}, wrong);
        if (biomes && climate(direct, biomes, preset)) {
            // (done)
        } else if (!list) {
            its.no(biomes ? std::move(wrong) : std::string("No key biomes; No key preset"));
        } else if (std::string name; Record::is_id(list, name)) {
            std::string none;
            if (!of_the_list(name, preset, none))
                its.no("Failed to get element " + name + " from registry minecraft:" + std::string(kLists));
        } else {
            std::string of_list;
            Record written(r_, list, nbt::Tag{}, of_list);
            if (written.good()) read_list(written);
            if (written.good())
                of_the_jar(static_cast<u32>(list_), preset);
            else
                its.no(std::move(of_list));
        }
    } else {
        its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/biome_source]: " + type);
    }
    if (!its.good()) return in.no(std::move(why));
    return true;
}

void BiomeSources::put(base::LiveRows& rows) {
    rows.take(wg::kClimate, std::move(nodes_));
    rows.take(wg::kBiomeSquares, std::move(squares_));
    rows.take(wg::kPresetBiomes, std::move(biomes_));
    rows.take_all(std::move(held_));
}

}  // namespace server::packs
