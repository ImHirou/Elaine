// SPDX-License-Identifier: GPL-3.0-or-later
// `dimension/` (RegistryDataLoader.DIMENSION_REGISTRIES: LevelStem.CODEC): the dimensions that data packs bring, and what they
// put in the place of the world's own - WorldDimensions.bake: "baseDimensions.getOptional(key).or(() -> dimensions.get(key))", a
// pack's ahead of what the world was made with. What a dimension is made by - noise, layers, every state there is - is
// ChunkGenerators'; what a world of noise is made of is read elsewhere (read/generation.hpp).
//
// A world is made of all this: with a mistake in any the server does not start.
#include "server/packs/read/dimensions.hpp"

#include <yyjson.h>

#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/world.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

namespace {

namespace dim = proto::gen::dimension;
namespace reg = proto::gen::reg;
namespace wg = proto::gen::worldgen;

constexpr std::string_view kDimension = "dimension", kType = "dimension_type", kBiome = "worldgen/biome",
                           kPlaced = "worldgen/placed_feature", kSet = "worldgen/structure_set";
constexpr u32 kOwn = static_cast<u32>(std::size(kOwnDimensions));
constexpr i32 kYSize = (1 << 12) - 32;  // DimensionType.Y_SIZE

std::string from_to(const dim::Type& type) {
    return "from " + std::to_string(type.min_y) + " to " + std::to_string(type.min_y + type.height);
}

}  // namespace

std::span<const DimensionRow> dimensions_of(const Once& made) {
    return made.dimensions ? std::span<const DimensionRow>(made.dimensions->rows) : std::span<const DimensionRow>(kOwnDimensions);
}

void read_flat_settings(const Reading& r, Once& made, Record& in, world::FlatSettings& out) {
    i64 all = 0;
    in.each("layers", [&](Record& layer) {  // FlatLayerInfo.CODEC
        const i32 height = layer.whole("height", 0, kYSize);
        const u32 block = layer.entry("block", "block");
        if (!layer.good()) return;
        if (!r.files.may().keep(sizeof out.layers[0])) return void(layer.no(r.files.may().why()));
        out.layers.push_back({world::block_info(block).default_state, static_cast<u32>(height)});
        all += height;
    });
    const bool lakes = in.flag_always("lakes", false);
    out.features = in.flag_always("features", false);
    // "RegistryOps.retrieveElement": of these three each has to be there, whether it is used or not.
    if (in.good() && !reg::worldgen_biome::has(reg::worldgen_biome::kPlains))
        return void(in.no("Can't access registry element: minecraft:plains"));
    for (const std::string_view lake : {"minecraft:lake_lava_underground", "minecraft:lake_lava_surface"}) {
        const u32 number = r.numbers.find(kPlaced, lake);
        if (in.good() && number == Numbers::kNone) return void(in.no("Can't access registry element: " + std::string(lake)));
        if (!in.good() || !lakes) continue;
        std::string why;
        const u32 row = row_of_placed_feature(r, made, number, why);
        if (row == Numbers::kNone) return void(in.no(std::move(why)));
        out.lakes.push_back(static_cast<u16>(row));
    }
    // validateHeight
    if (in.good() && all > kYSize) return void(in.no("Sum of layer heights is > " + std::to_string(kYSize)));
    if (!in.good()) return;
    // "lenientOptionalFieldOf", both: one that is wrong is as if it were not there. Of the sets of structures then all there are
    // are meant (FlatLevelSource.createState), of the biome plains, and that is said.
    std::string wrong;
    if (in.has("structure_overrides")) {
        Record sets(r, in.itself().json, in.itself().tag, wrong);
        const std::vector<u32> its = sets.entries("structure_overrides", kSet);
        if (sets.good()) out.own_sets = true, out.sets.assign(its.begin(), its.end());
    }
    Record biome(r, in.itself().json, in.itself().tag, wrong = {});
    if (std::string id; biome.has("biome") && !Record::is_id(biome.look("biome").json, id)) {
        // (One that is written out has no name, and a chunk of it could not be kept.)
        return void(in.no("biome: Not the name of one: one that is written out where it is named cannot be told to a client"));
    }
    out.biome = static_cast<u16>(biome.entry("biome", kBiome));
    if (!biome.good()) {
        LOG_ERROR("Unknown biome, defaulting to plains (%s)", wrong.c_str());
        out.biome = static_cast<u16>(reg::worldgen_biome::kPlains);
    }
}

// ---------------------------------------------------------------------------- one of them

const dim::Type& Stems::type_of(u32 type) const { return so_far(out_, dim::kTypes)[type]; }

// How high terrain may be here, so far. (docs/data-packs-design.md, W7: this goes when the generator's own memory is as tall.)
bool Stems::made_so_high(u32 type, std::string& why) const {
    if (!kept_) return true;
    const dim::Type& its = type_of(type);
    if (its.height <= wg::kMaxLevelHeight) return true;
    why = "A dimension of terrain that lies " + from_to(its) + ": this server makes terrain of " +
          std::to_string(wg::kMaxLevelHeight) + " blocks from the bottom to the top at the most, so far";
    return false;
}

// (What makes its chunks is the world's to say, and whatever that is asks the preset of the dimension's number for its heights:
// NoiseSettings.clampToHeightAccessor, which may leave out of the settings what lay in the world as it was.)
bool Stems::stays(u32 at, std::string& why) const {
    const u32 type = kOwnDimensions[at].type;
    if (reg::dimension_type::has(type)) {
        const dim::Type& its = type_of(type);
        const wg::Preset& own = wg::jar::kPresets[at];
        if (its.min_y == own.level_min_y && its.height == own.level_height) return true;
        return made_so_high(type, why) && Generators::of(r_, out_).in_another_level(at, its.min_y, its.height, why);
    }
    // (A filter has taken it: a world that is made of nothing.)
    why = "Unbound values in registry ResourceKey[minecraft:root / minecraft:dimension_type]: [" +
          std::string(reg::dimension_type::kNames[type]) + "]";
    return false;
}

void Stems::has_preset(u32 at, DimensionRow& row, const wg::Preset& preset) {
    if (!kept_) return;
    std::vector<wg::Preset>& all = Generators::of(r_, out_).presets;
    if (at >= wg::preset::kCount) all.push_back(preset);
    row.preset = static_cast<u16>(at < wg::preset::kCount ? at : all.size() - 1);
    all[row.preset] = preset;
}

// NoiseBasedChunkGenerator.CODEC.
void Stems::noise(Record& generator, u32 at, DimensionRow& row) {
    Generators& made = Generators::of(r_, out_);
    wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
    preset.name = preset.dimension = row.name;
    const u32 settings = made.settings(generator, "settings");
    if (settings == Generators::kNone || !made.sources.source(generator, "biome_source", preset)) return;
    const dim::Type& type = type_of(row.type);
    if (std::string why; !made_so_high(row.type, why)) return void(generator.no(std::move(why)));
    if (std::string why; !made.preset(settings, type.min_y, type.height, preset, why)) return void(generator.no(std::move(why)));
    row.generator = DimensionRow::kNoise;
    row.sea_level = preset.sea_level;
    has_preset(at, row, preset);
}

// A preset without a noise of its own: what grows and stands there asks a world of noise for its heights, its sea and its one
// biome (NoiseGenerator::Plain; a tree that grows in the living world: blocks/trees.cpp). The functions are the overworld's, and
// nobody asks them.
void Stems::without_noise(u32 at, DimensionRow& row) {
    wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
    preset.name = preset.dimension = row.name;
    const dim::Type& type = type_of(row.type);
    const i32 top = std::min(preset.min_y + preset.height, type.min_y + type.height);
    preset.level_min_y = type.min_y, preset.level_height = type.height;
    // ("Math.max(heightAccessor.getMinY(), generator.getMinY())", and that is nought of either, wherever their world begins: a
    // height that is counted from the bottom is counted from there. FlatLevelSource, DebugLevelSource: getMinY, getGenDepth.)
    preset.min_y = std::max(0, type.min_y);
    preset.height = std::max(top - preset.min_y, 0), preset.gen_depth = std::min(preset.gen_depth, type.height);
    preset.sea_level = row.sea_level;
    preset.mob_generation = false;  // (their spawnOriginalMobs is empty)
    Generators::of(r_, out_).sources.fixed(row.biome, preset);
    has_preset(at, row, preset);
}

bool Stems::read(Record& in, u32 at, std::string_view name) {
    DimensionRow row = kOwnDimensions[at < kOwn ? at : kOverworldDimension];
    row.name = name;
    // DimensionType.CODEC takes one that is written out here as well. No client can be told which that is
    // (DimensionType.STREAM_CODEC: "ByteBufCodecs.holderRegistry"), and a vanilla server throws out whoever comes there.
    if (std::string id; in.has("type") && !Record::is_id(in.look("type").json, id))
        return in.no("type: Not the name of a dimension type: one that is written out here cannot be told to a client");
    row.type = in.entry("type", kType);
    if (!in.good()) return false;
    in.within("generator", [&](Record& its) {  // ChunkGenerator.CODEC, ChunkGenerators.bootstrap
        const std::string type = its.id("type");
        if (!its.good()) return;
        if (type == "minecraft:noise") return noise(its, at, row);
        if (type == "minecraft:flat") {  // FlatLevelSource.CODEC
            auto flat = std::make_unique<world::FlatSettings>();
            its.within("settings", [&](Record& settings) { read_flat_settings(r_, out_, settings, *flat); });
            if (!its.good()) return;
            row.generator = DimensionRow::kFlat, row.biome = flat->biome, row.sea_level = -63;
            row.flat = flat.get();
            into_.flat[at] = std::move(flat);
        } else if (type == "minecraft:debug") {
            // (Level.isDebug is the whole world's, and goes by the overworld's generator: nothing is put there, nothing ticks,
            // everybody watches. That is not here.)
            if (at == kOverworldDimension && kept_)
                return void(its.no("This server has no world whose overworld is minecraft:debug"));
            if (!reg::worldgen_biome::has(reg::worldgen_biome::kPlains))
                return void(its.no("Can't access registry element: minecraft:plains"));
            row.generator = DimensionRow::kDebug, row.sea_level = 63;
            row.biome = static_cast<u16>(reg::worldgen_biome::kPlains);
        } else {
            return void(
                its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/chunk_generator]: " + type));
        }
        without_noise(at, row);
    });
    if (!in.good()) return false;
    into_.rows[at] = row;
    return true;
}

// ---------------------------------------------------------------------------- all of them

void read_dimensions(const Reading& r, Once& out) {
    // (Behind a `/reload` the dimensions are what they were.)
    if (out.again || (!r.wants(kDimension) && !r.wants(kType))) return;
    const Numbers::Of& numbers = r.numbers.of(kDimension);
    auto made = std::make_shared<ReadDimensions>();
    made->rows.assign(std::begin(kOwnDimensions), std::end(kOwnDimensions));
    made->rows.resize(numbers.count(), kOwnDimensions[kOverworldDimension]);
    made->flat.resize(made->rows.size());
    Stems stems(r, out, *made);
    std::vector<u8> said(made->rows.size());
    r.each(kDimension, [&](const Element& e, std::string& why) {
        const u32 at = numbers.find(e.id);
        said[at] = 1;
        Record in(r, e, why);
        return stems.read(in, at, numbers.name(at));
    });
    for (u32 at = 0; at < kOwn; ++at)
        if (std::string why; !said[at] && !stems.stays(at, why))
            r.problems.wrong(kType, std::string(kOwnDimensions[at].name) + ": " + why);
    out.dimensions = std::move(made);
}

// ---------------------------------------------------------------------------- what a world may be made of

// `worldgen/world_preset` (WorldPreset.DIRECT_CODEC) and `worldgen/flat_level_generator_preset` (FlatLevelGeneratorPreset's,
// which a client's screen for a new world shows). A world that is new is made of the one that `level-type` names, and reads its
// dimensions as its own from then on (start.cpp); of the others nothing is kept. But they are read: with a mistake in one vanilla
// does not start.
void read_world_presets(const Reading& r, Once& out) {
    constexpr std::string_view kPreset = "worldgen/world_preset", kFlatPreset = "worldgen/flat_level_generator_preset";
    if (out.again) return;
    ReadDimensions looked_at;
    looked_at.rows.assign(kOwn + 1, kOwnDimensions[kOverworldDimension]), looked_at.flat.resize(kOwn + 1);
    Stems stems(r, out, looked_at, false);
    if (r.wants(kPreset))
        r.each(kPreset, [&](const Element& e, std::string& why) {
            Record in(r, e, why);
            bool overworld = false;
            for (const auto& [key, stem] : in.members("dimensions")) {
                proto::Identifier id;
                if (!proto::parse_identifier(key, id))
                    return in.no("dimensions: Not a valid resource location: " + std::string(key));
                const std::string name = std::string(id.ns) + ":" + std::string(id.path);
                const auto own = std::ranges::find(kOwnDimensions, std::string_view(name), &DimensionRow::name);
                const u32 at = static_cast<u32>(own - std::begin(kOwnDimensions));
                overworld |= at == kOverworldDimension;
                in.record_of(stem, [&](Record& its) { stems.read(its, at, name); });
                if (!in.good()) return in.no("dimensions." + name);
            }
            return in.good() && (overworld || in.no("Missing overworld dimension"));
        });
    if (r.wants(kFlatPreset))
        r.each(kFlatPreset, [&](const Element& e, std::string& why) {
            Record in(r, e, why);
            in.entry("display", "item");
            in.within("settings", [&](Record& its) {
                world::FlatSettings settings;
                read_flat_settings(r, out, its, settings);
            });
            return in.good();
        });
}

}  // namespace server::packs
