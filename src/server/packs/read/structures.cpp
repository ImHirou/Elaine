// SPDX-License-Identifier: GPL-3.0-or-later
// What a world of structures is made of: `worldgen/structure/` (Structure.DIRECT_CODEC), `structure_set/`, `template_pool/` and
// `processor_list/`. They name one another, so they are read together: the lists of processors, the pools that place templates by
// them, the structures that begin in a pool, the sets that say where one starts.
//
// Of the program's own a structure that a file has nothing new to say of has its rows as they are (append_rows): with no pack in
// the way this makes nothing. **The order is vanilla's** (Reading::each): a structure draws by its place among those of its step
// (ChunkGenerator.applyBiomeDecoration), a chunk tries the sets one after the other - and a pack's stand between the jar's.
#include <algorithm>
#include <array>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/log.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/pools.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/world_rows.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace server::packs {

namespace {

namespace st = proto::gen::worldgen::structure;
namespace sp = proto::gen::spawning;

constexpr std::string_view kStructure = "worldgen/structure", kSet = "worldgen/structure_set";
// StructureType, GenerationStep.Decoration, TerrainAdjustment, MobCategory, RandomSpreadType, FrequencyReductionMethod, and what
// the structures of some types have: each in its order.
constexpr std::string_view kTypes[] = {"buried_treasure", "desert_pyramid", "end_city",      "fortress",
                                       "igloo",           "jigsaw",         "jungle_temple", "mineshaft",
                                       "nether_fossil",   "ocean_monument", "ocean_ruin",    "ruined_portal",
                                       "shipwreck",       "stronghold",     "swamp_hut",     "woodland_mansion"};
static_assert(static_cast<u32>(st::Type::kWoodlandMansion) == std::size(kTypes) - 1);
constexpr std::string_view kSteps[] = {"raw_generation",        "lakes",
                                       "local_modifications",   "underground_structures",
                                       "surface_structures",    "strongholds",
                                       "underground_ores",      "underground_decoration",
                                       "fluid_springs",         "vegetal_decoration",
                                       "top_layer_modification"};
static_assert(std::size(st::jar::kStepFirst) == std::size(kSteps) + 1);
constexpr std::string_view kAdaptations[] = {"none", "bury", "beard_thin", "beard_box", "encapsulate"};
constexpr std::string_view kCategories[] = {
    "monster", "creature", "ambient", "axolotls", "underground_water_creature", "water_creature", "water_ambient", "misc"};
static_assert(std::size(kCategories) == sp::kCategories);
constexpr std::string_view kBoxes[] = {"piece", "full"};
constexpr std::string_view kMineshafts[] = {"normal", "mesa"};
constexpr std::string_view kWaters[] = {"warm", "cold"};
constexpr std::string_view kPortalPlaces[] = {"on_land_surface", "partly_buried", "on_ocean_floor",
                                              "in_mountain",     "underground",   "in_nether"};
constexpr std::string_view kSpreads[] = {"linear", "triangular"};
constexpr std::string_view kReductions[] = {"default", "legacy_type_1", "legacy_type_2", "legacy_type_3"};

// A set may keep away from one that keeps away from another: each asks the chunks of up to 33 by 33 about the next. So many
// questions for one chunk, and so many sets one behind the other, at the most. (Of the packs looked at one has two behind one.)
constexpr double kMostAsked = 200'000.0;
constexpr u32 kMostBehind = 16;

// What the pieces' own code asks of tags (tools/mcgen/gen_structures.py: PIECE_BIOMES, PIECE_SETS), and by which name it has
// them.
constexpr std::string_view kBiomes = "minecraft:worldgen/biome", kBlocks = "minecraft:block";
struct Asked {
    base::Rows<u64>* rows;  // of a biome a bit; of a block one a state
    std::string_view tag;
};
const Asked kAskedBiomes[] = {{&st::kMineshaftBlocking, "minecraft:mineshaft_blocking"},
                              {&st::kMoreFrequentDrowned, "minecraft:more_frequent_drowned_spawns"},
                              {&st::kCoralNautilus, "minecraft:spawns_coral_variant_zombie_nautilus"},
                              {&st::kMonumentSurrounding, "minecraft:required_ocean_monument_surrounding"},
                              {&st::kWaterOnMapOutlines, "minecraft:water_on_map_outlines"}};
const Asked kAskedBlocks[] = {{&st::kSetIce, "minecraft:ice"},
                              {&st::kSetFeaturesCannotReplace, "minecraft:features_cannot_replace"}};

// Whether a tag holds something else than the jar's.
bool is_another(const Reading& r, std::string_view registry, std::string_view tag) {
    if (!r.changed_tags) return false;
    const proto::Tags::Tag *const now = r.tags().find(registry, tag), *const jar = proto::Tags::of_the_jar().find(registry, tag);
    return !now || !jar || !std::ranges::equal(now->members, jar->members);
}
bool pieces_ask_another(const Reading& r) {
    return std::ranges::any_of(kAskedBiomes, [&](const Asked& a) { return is_another(r, kBiomes, a.tag); }) ||
           std::ranges::any_of(kAskedBlocks, [&](const Asked& a) { return is_another(r, kBlocks, a.tag); });
}

// How many of a kind come at a time, at the most: vanilla has no end of it, and goes on for as long.
constexpr i32 kMostAtATime = 1000;

std::string_view plain(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : std::string_view(); }

inline auto says(const st::OceanRuin& r) { return std::tie(r.cold, r.large_probability, r.cluster_probability); }
inline auto says(const st::FossilHeight& r) { return std::tie(r.min_anchor, r.min, r.max_anchor, r.max, r.height); }
inline auto says(const st::Portal& r) { return std::tie(r.first, r.count); }
inline auto says(const st::PortalSetup& r) {
    return std::tie(r.placement, r.air_pocket_probability, r.mossiness, r.overgrown, r.vines, r.can_be_cold,
                    r.replace_with_blackstone, r.weight);
}
inline auto says(const st::Entry& r) { return std::tie(r.structure, r.weight); }
inline auto says(const sp::Entry& r) { return std::tie(r.type, r.min, r.max, r.weight); }

// (Whether two rows say the same: append_rows.)
constexpr auto kSame = [](const auto& a, const auto& b) {
    if constexpr (std::is_same_v<std::remove_cvref_t<decltype(a)>, u16>)
        return a == b;
    else
        return says(a) == says(b);
};

template <class T>
std::vector<T> of_the_program(const base::Rows<T>& rows) {
    return {rows.begin(), rows.end()};
}

class Structures {
  public:
    Structures(const Reading& r, Once& out)
        : r_(r),
          out_(out),
          rows_(r, out),
          pools_(r, rows_, out),
          structures_(r.rows<st::Structure>(kStructure, st::jar::kStructures, kNoStructure)),
          boxes_(r.rows<u8>(kStructure, st::jar::kSpawnBoxes)),
          override_of_(r.rows<u16>(kStructure, sp::jar::kOverrideOf, sp::kNoOverride)),
          sets_(r.rows<st::Set>(kSet, st::jar::kSets, kNoSet)),
          ruins_(of_the_program(st::kOceanRuins)),
          heights_(of_the_program(st::kFossilHeights)),
          portals_(of_the_program(st::kPortals)),
          setups_(of_the_program(st::kPortalSetups)),
          entries_(of_the_program(st::kEntries)),
          spawns_(of_the_program(sp::kEntries)) {
        for (const auto& row : sp::kOverrides) std::copy(std::begin(row), std::end(row), overrides_.emplace_back().begin());
    }

    void read() {
        pieces_tags();
        rows_.read_processor_lists();
        pools_.read();
        const Numbers::Of& structures = r_.numbers.of(kStructure);
        const Numbers::Of& sets = r_.numbers.of(kSet);
        // (Of one that a filter took, and nobody has another of, the row stays - constants name it -, and it never starts.)
        std::vector<bool> there(structures_.size());
        std::vector<u16> in_order;
        r_.each(kStructure, [&](const Element& e, std::string& why) {
            const u32 n = structures.find(e.id);
            Record in(r_, e, why);
            if (n >= structures_.size()) return in.no("there are more structures than there may be of all packs");
            there[n] = true;
            in_order.push_back(static_cast<u16>(n));
            structure(in, n, e.id, e.own);
            return in.good();
        });
        for (usize n = 0; n < there.size(); ++n)
            if (!there[n]) structures_[n].ported = false, structures_[n].biomes = {};
        by_step(in_order);
        std::vector<u16> order;
        r_.each(kSet, [&](const Element& e, std::string& why) {
            const u32 n = sets.find(e.id);
            Record in(r_, e, why);
            if (n >= sets_.size()) return in.no("there are more structure sets than there may be of all packs");
            order.push_back(static_cast<u16>(n));
            set(in, n, e.id);
            return in.good();
        });
        keep_away();
        rows_.done(), pools_.done();
        out_.rows.take(st::kSetOrder, std::move(order));
        out_.rows.take(st::kStructures, std::move(structures_));
        out_.rows.take(st::kSpawnBoxes, std::move(boxes_));
        out_.rows.take(sp::kOverrideOf, std::move(override_of_));
        out_.rows.take(st::kSets, std::move(sets_));
        out_.rows.take(st::kOceanRuins, std::move(ruins_));
        out_.rows.take(st::kFossilHeights, std::move(heights_));
        out_.rows.take(st::kPortals, std::move(portals_));
        out_.rows.take(st::kPortalSetups, std::move(setups_));
        out_.rows.take(st::kEntries, std::move(entries_));
        out_.rows.take(sp::kEntries, std::move(spawns_));
        out_.rows.take(sp::kOverrides, std::move(overrides_));
    }

  private:
    // By the tags the server started with, as all that is generated.
    void pieces_tags() {
        for (const Asked& a : kAskedBiomes) {
            if (!is_another(r_, kBiomes, a.tag)) continue;
            std::vector<u64> words(1);  // (no table is without a row)
            if (const proto::Tags::Tag* const now = r_.tags().find(kBiomes, a.tag))
                for (const u16 biome : now->members) {
                    if (biome >> 6 >= words.size()) words.resize((biome >> 6) + 1);
                    words[biome >> 6] |= u64{1} << (biome & 63);
                }
            out_.rows.take(*a.rows, std::move(words));
        }
        for (const Asked& a : kAskedBlocks) {
            if (!is_another(r_, kBlocks, a.tag)) continue;
            WorldRows::States states(ft::kStateSetBytes);
            if (const proto::Tags::Tag* const now = r_.tags().find(kBlocks, a.tag))
                for (const u16 block : now->members) WorldRows::add_block(states, block);
            std::vector<u64> words(a.rows->size());
            for (usize i = 0; i < states.size(); ++i) words[i / 8] |= u64{states[i]} << i % 8 * 8;
            out_.rows.take(*a.rows, std::move(words));
        }
    }

    static constexpr st::Structure kNoStructure{{}, st::Type::kJigsaw, 0, 0, st::Adaptation::kNone, false, {}, 0};
    static constexpr st::Set kNoSet{
        {}, st::Placed::kSpread, 1, 0, st::Spread::kLinear, 0, 1.0f, st::Reduction::kDefault, -1, 0, {0, 0, 0}, 0, {}, 0, 0};

    template <class T>
    u16 append(Record& in, std::vector<T>& to, std::span<const T> rows) {
        return append_rows(in, r_.files.may(), to, rows, kSame);
    }
    template <class T>
    u16 append(Record& in, std::vector<T>& to, const T& row) {
        return append(in, to, std::span<const T>(&row, 1));
    }
    std::string_view named(std::string_view own, std::string_view id) {
        if (!own.empty()) return own;
        const std::span<const char> name = out_.rows.hold(std::vector<char>(id.begin(), id.end()));
        return {name.data(), name.size()};
    }
    // RegistryCodecs.holderSet(Registries.BIOME): as many words as its last biome needs. `was`: where it says the same, that.
    base::BitView biomes(Record& in, std::string_view key, base::BitView was) {
        std::vector<u64> words;
        for (const u32 b : in.entries(key, "worldgen/biome")) {
            if (b >> 6 >= words.size()) words.resize((b >> 6) + 1);
            words[b >> 6] |= u64{1} << (b & 63);
        }
        if (!r_.files.may().keep(words.size() * sizeof(u64))) return in.no("there is more of it than is kept"), base::BitView();
        const bool same = std::equal(words.begin(), words.end(), was.words, was.words + was.count);
        if (same || !in.good()) return was;
        const std::span<const u64> its = out_.rows.hold(std::move(words));
        return {its.data(), static_cast<u32>(its.size())};
    }

    // Structure.DIRECT_CODEC: Structure.StructureSettings, and what its type has.
    void structure(Record& in, u32 n, std::string_view id, bool own) {
        st::Structure row = structures_[n];
        row.name = named(row.name, id);
        const std::string type = in.id("type");
        const auto kind = std::ranges::find(kTypes, plain(type));
        if (kind == std::end(kTypes))
            return void(
                in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/structure_type]: " + type));
        row.type = static_cast<st::Type>(kind - std::begin(kTypes));
        row.biomes = biomes(in, "biomes", row.biomes);
        row.step = static_cast<u8>(in.one_of("step", kSteps));
        row.adaptation = static_cast<st::Adaptation>(in.one_of_or("terrain_adaptation", kAdaptations, 0));
        spawn_overrides(in, n);
        std::string lacks;
        row.param = param(in, row, lacks);
        if (!in.good()) return;
        row.ported = lacks.empty();
        if (!lacks.empty())
            LOG_WARN("The structure %.*s does not start: it needs %s, which this server does not read yet",
                     static_cast<int>(id.size()), id.data(), lacks.c_str());
        // Whoever asks whether somebody is in one asks the boxes a chunk keeps: of the program's those are kept that something of
        // the program's asks about.
        if (!own) boxes_[n] |= st::kAskedPieces;
        structures_[n] = row;
    }

    u16 param(Record& in, const st::Structure& row, std::string& lacks) {
        switch (row.type) {
            case st::Type::kJigsaw: return pools_.structure(in, row.adaptation != st::Adaptation::kNone, lacks);
            case st::Type::kMineshaft: return static_cast<u16>(in.one_of("mineshaft_type", kMineshafts));
            case st::Type::kShipwreck: return in.flag("is_beached");
            case st::Type::kOceanRuin: {
                st::OceanRuin made{};
                made.cold = in.one_of("biome_temp", kWaters) == 1;
                made.large_probability = in.number("large_probability", 0.0f, 1.0f);
                made.cluster_probability = in.number("cluster_probability", 0.0f, 1.0f);
                return in.good() ? append(in, ruins_, made) : u16{0};
            }
            case st::Type::kRuinedPortal: {
                std::vector<st::PortalSetup> all;
                in.each("setups", [&](Record& its) {
                    st::PortalSetup setup{};
                    setup.placement = static_cast<st::PortalPlacement>(its.one_of("placement", kPortalPlaces));
                    setup.air_pocket_probability = its.number("air_pocket_probability", 0.0f, 1.0f);
                    setup.mossiness = its.number("mossiness", 0.0f, 1.0f);
                    setup.overgrown = its.flag("overgrown"), setup.vines = its.flag("vines");
                    setup.can_be_cold = its.flag("can_be_cold");
                    setup.replace_with_blackstone = its.flag("replace_with_blackstone");
                    setup.weight = its.number("weight", kAboveNought);
                    all.push_back(setup);
                });
                if (in.good() && all.empty()) in.no("List must have contents: setups");
                if (!in.good()) return 0;
                const u16 first = append(in, setups_, std::span<const st::PortalSetup>(all));
                return append(in, portals_, st::Portal{first, static_cast<u16>(all.size())});
            }
            case st::Type::kNetherFossil: {
                const Record::Both at = in.look("height");
                if (!at.json) return in.no("No key height"), 0;
                const ft::Height of = rows_.height(in, at);
                if (!in.good()) return 0;
                st::FossilHeight made{};
                if (of.op == ft::HeightOp::kUniform)
                    made = {static_cast<u8>(of.min_anchor), of.min, static_cast<u8>(of.max_anchor), of.max, 0};
                else
                    made.height = static_cast<u16>(rows_.keep(in, of) + 1u);
                return append(in, heights_, made);
            }
            default: return 0;
        }
    }

    // Codec.simpleMap(MobCategory.CODEC, StructureSpawnOverride.CODEC, ...)
    void spawn_overrides(Record& in, u32 n) {
        std::array<sp::Override, sp::kCategories> row{};
        bool any = false;
        u8 kinds = 0;
        if (!in.has("spawn_overrides")) return void(in.no("No key spawn_overrides"));
        in.within("spawn_overrides", [&](Record& all) {
            for (u32 c = 0; c < sp::kCategories; ++c) {
                if (!all.has(kCategories[c])) continue;
                any = true;
                all.within(kCategories[c], [&](Record& its) {
                    const bool full = its.one_of("bounding_box", kBoxes) == 1;
                    kinds |= full ? st::kSpawnWhole : st::kSpawnPieces;
                    row[c].box = full ? sp::kWholeBox : sp::kPieceBox;
                    row[c].list = spawners(its);
                });
            }
        });
        if (!in.good()) return;
        boxes_[n] = static_cast<u8>((boxes_[n] & ~(st::kSpawnPieces | st::kSpawnWhole)) | kinds);
        if (n == sp::kFortress) boxes_[n] |= st::kSpawnWhole;  // (NaturalSpawner.isInNetherFortressBounds asks that one's)
        const u16 was = override_of_[n];
        if (!any) return void(override_of_[n] = sp::kNoOverride);
        const auto same = [&](const std::array<sp::Override, sp::kCategories>& other) {
            return std::equal(row.begin(), row.end(), other.begin(), [&](const sp::Override& a, const sp::Override& b) {
                // (By what stands in the lists, wherever they lie.)
                return a.box == b.box && a.list.count == b.list.count &&
                       std::equal(spawns_.begin() + a.list.first, spawns_.begin() + a.list.first + a.list.count,
                                  spawns_.begin() + b.list.first, kSame);
            });
        };
        if (was != sp::kNoOverride && same(overrides_[was])) return;
        if (overrides_.size() >= sp::kNoOverride || !r_.files.may().keep(sizeof row))
            return void(in.no("there are more structures with mobs of their own than there may be of all packs"));
        override_of_[n] = static_cast<u16>(overrides_.size());
        overrides_.push_back(row);
    }

    // WeightedList.codec(MobSpawnSettings.SpawnerData.CODEC), whose fields stand beside the weight.
    sp::List spawners(Record& in) {
        std::vector<sp::Entry> all;
        i64 total = 0;
        in.each("spawns", [&](Record& its) {
            sp::Entry made{};
            made.type = static_cast<u16>(its.entry("type", "entity_type"));
            made.weight = its.whole("weight", 0);
            std::string why;
            IntProvider count;
            if (!read_int_provider(r_, its, "count", why, count)) return void(its.no(why));
            if (count.kind != IntProvider::kConstant && count.kind != IntProvider::kUniform)
                return void(its.no("this server knows how many come at a time as a number, or as one drawn evenly between two"));
            if (count.min < 0 || count.max > kMostAtATime)
                return void(its.no("so many at a time are more than this server makes: " + std::to_string(count.max)));
            made.min = static_cast<u16>(count.min), made.max = static_cast<u16>(count.max);
            total += made.weight;
            if (total > INT32_MAX) its.no("Sum of weights must be <= 2147483647");
            all.push_back(made);
        });
        if (!in.good()) return {};
        return {append(in, spawns_, std::span<const sp::Entry>(all)), static_cast<u16>(all.size()), static_cast<u32>(total)};
    }

    // ChunkGenerator.applyBiomeDecoration: "structuresRegistry.stream().collect(groupingBy(structure ->
    // structure.step().ordinal()))"
    void by_step(const std::vector<u16>& in_order) {
        std::vector<u16> first(std::size(kSteps) + 1), all;
        for (u32 step = 0; step < std::size(kSteps); ++step) {
            first[step] = static_cast<u16>(all.size());
            for (const u16 n : in_order)
                if (structures_[n].step == step)
                    structures_[n].index = static_cast<u16>(all.size() - first[step]), all.push_back(n);
        }
        first.back() = static_cast<u16>(all.size());
        out_.rows.take(st::kStepFirst, std::move(first));
        out_.rows.take(st::kStepStructures, std::move(all));
    }

    // StructureSet.DIRECT_CODEC, with its placement (StructurePlacement.CODEC).
    void set(Record& in, u32 n, std::string_view id) {
        st::Set row = kNoSet;
        const base::BitView was = sets_[n].preferred;
        row.name = named(sets_[n].name, id);
        std::vector<st::Entry> all;
        i64 total = 0;
        in.each("structures", [&](Record& its) {
            // (Structure.CODEC takes one that is written out here as well: of that vanilla cannot say what it is called where its
            // chunk is saved, and stops.)
            const u32 which = its.holder("structure", kStructure, [](Record& inner) {
                inner.no("a structure that is written out in a set has no name to be saved by");
            });
            const i32 weight = its.whole("weight", 1);
            if (!its.good()) return;
            total += weight;
            if (weight > 0xFFFF || total > INT32_MAX) return void(its.no("this server knows no weight above 65535"));
            all.push_back({static_cast<u16>(which), static_cast<u16>(weight)});
        });
        in.within("placement", [&](Record& its) { placement(its, row, was); });
        if (!in.good()) return;
        row.first = append(in, entries_, std::span<const st::Entry>(all));
        row.entries = static_cast<u16>(all.size());
        sets_[n] = row;
    }
    void placement(Record& in, st::Set& row, base::BitView was) {
        const std::string type = in.id("type");
        const std::string_view kind = plain(type);
        if (kind == "dimension_origin") return void(row.placed = st::Placed::kOrigin);
        if (kind != "random_spread" && kind != "concentric_rings")
            return void(
                in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/structure_placement]: " + type));
        // AbstractSpreadingStructurePlacement.placementCodec
        if (in.has("locate_offset")) {
            const std::vector<Record::Both> offset = in.elements("locate_offset");
            if (offset.size() != 3) in.no("Input is not a list of 3 ints");
            for (usize a = 0; a < 3 && in.good(); ++a) {
                if (!Record::is_number(offset[a].json)) return void(in.no("Not a number in locate_offset"));
                row.locate[a] = Record::int_of(offset[a].json);
                if (row.locate[a] < -16 || row.locate[a] > 16) in.no("Position out of range, expected at most 16");
            }
        }
        row.reduction = static_cast<st::Reduction>(in.one_of_or("frequency_reduction_method", kReductions, 0));
        row.frequency = in.number_or("frequency", 1.0f, 0.0f, 1.0f);
        row.salt = in.whole("salt", 0);
        in.within_if_there("exclusion_zone", [&](Record& its) {
            const u32 other = its.entry("other_set", kSet);
            row.exclusion_chunks = its.whole("chunk_count", 1, 16);
            if (other > INT16_MAX) return void(its.no("this server keeps no set away from one of so high a number"));
            row.exclusion_set = static_cast<i16>(other);
        });
        if (kind == "random_spread") {
            row.spacing = in.whole("spacing", 0, 4096), row.separation = in.whole("separation", 0, 4096);
            row.spread = static_cast<st::Spread>(in.one_of_or("spread_type", kSpreads, 0));
            if (in.good() && row.spacing <= row.separation) in.no("Spacing has to be larger than separation");
        } else {
            row.placed = st::Placed::kRings;
            row.spacing = in.whole("distance", 0, 1023), row.separation = in.whole("spread", 0, 1023);
            row.count = in.whole("count", 1, 4095);
            row.preferred = biomes(in, "preferred_biomes", was);
        }
    }

    // Which set keeps away from which has to come to an end, and soon: vanilla asks one after the other
    // (hasStructureChunkInRange), and where that leads back to the first for ever.
    void keep_away() {
        for (const st::Set& set : sets_) {
            double asked = 0.0, each = 1.0;  // questions in all; chunks that ask the next set
            u32 behind = 0;
            for (const st::Set* at = &set; at->exclusion_set >= 0; at = &sets_[static_cast<usize>(at->exclusion_set)]) {
                const double wide = 2.0 * at->exclusion_chunks + 1.0;
                each *= wide * wide;
                asked += each;
                // (Of those only where a start of that set may be asks on.)
                const st::Set& next = sets_[static_cast<usize>(at->exclusion_set)];
                if (next.placed == st::Placed::kSpread) each /= static_cast<double>(next.spacing) * next.spacing;
                if (++behind <= kMostBehind && asked <= kMostAsked) continue;
                r_.problems.wrong(
                    kSet, "The set " + std::string(set.name) + " keeps away from " + std::string(next.name) +
                              ", which keeps away from another, and so on: that is more than this server asks for a chunk");
                return;
            }
        }
    }

    const Reading& r_;
    Once& out_;
    WorldRows rows_;
    Pools pools_;
    std::vector<st::Structure> structures_;
    std::vector<u8> boxes_;
    std::vector<u16> override_of_;
    std::vector<st::Set> sets_;
    std::vector<st::OceanRuin> ruins_;
    std::vector<st::FossilHeight> heights_;
    std::vector<st::Portal> portals_;
    std::vector<st::PortalSetup> setups_;
    std::vector<st::Entry> entries_;
    std::vector<sp::Entry> spawns_;
    std::vector<std::array<sp::Override, sp::kCategories>> overrides_;
};

}  // namespace

void read_structures(const Reading& r, Once& out) {
    if (!r.wants("worldgen/processor_list") && !r.wants("worldgen/template_pool") && !r.wants(kStructure) && !r.wants(kSet) &&
        !pieces_ask_another(r))
        return;
    Structures(r, out).read();
}

}  // namespace server::packs
