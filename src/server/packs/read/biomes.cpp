// SPDX-License-Identifier: GPL-3.0-or-later
// `worldgen/biome/*.json` (Biome.DIRECT_CODEC): what a biome is to world generation - its climate, its carvers, its features by
// step (worldgen/biomes.hpp) - and to the game: what spawns there and what it costs, and what it says of the attributes that the
// game asks by place. A client is told the rest: its colours, its fog, its music (NETWORK_CODEC: neither features nor carvers,
// and of the attributes those that are its own).
//
// Which biome stands where is a biome source's to say, and is not read here; nor is what is asked of a biome by its tags.
//
// **Two lists go on without an element that is none**, and vanilla's log says so: carvers, and a step's features
// ("promotePartial(Util.prefix("Features: ", LOGGER::error))"). A step that is none is none of the biome's, and those behind it
// move up. A name that there is nothing of is none of that: a registry with a name in it that nothing is bound to does not load.
#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "base/log.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "proto/tags.hpp"
#include "server/packs/attributes.hpp"
#include "server/packs/json.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/spawns.hpp"
#include "server/packs/read/world.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_WORLDGEN_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server::packs {

namespace {

namespace env = proto::gen::environment;
namespace sp = proto::gen::spawning;
namespace wg = proto::gen::worldgen;
namespace ft = wg::feature;

constexpr std::string_view kBiome = "worldgen/biome", kPlacedFeature = "worldgen/placed_feature", kCarver = "worldgen/carver";
constexpr std::string_view kTemperatures[] = {"none", "frozen"}, kGrassColours[] = {"none", "dark_forest", "swamp"};
// (Vanilla has no end to them. A decoration goes through as many as the longest list has, in every chunk.)
constexpr usize kMostSteps = 255;
constexpr u32 kMostSaid = 20;         // of what is left out of one biome, in the log
constexpr float kUsualChance = 0.1f;  // MobSpawnSettings.DEFAULT_CREATURE_WORLD_GEN_SPAWN_PROBABILITY

// Rows that several entries may have in common: runs of one table, by what stands in them. One that is there already is that one.
template <class T>
class Runs {
  public:
    Runs(std::vector<T> rows, Allowance& may) : rows_(std::move(rows)), may_(may) {}
    u32 of(const std::vector<T>& run) {
        const auto [at, is_new] = known_.try_emplace(run, static_cast<u32>(rows_.size()));
        if (is_new && may_.keep(run.size() * 2 * sizeof(T) + kNode)) rows_.insert(rows_.end(), run.begin(), run.end());
        return at->second;
    }
    std::vector<T> take() { return std::move(rows_); }

  private:
    static constexpr usize kNode = 64;  // of the map
    std::vector<T> rows_;
    std::map<std::vector<T>, u32> known_;
    Allowance& may_;
};

// A registry whose entries are rows of a table, as a biome names them: RegistryCodecs.holderSet(registry, codec, always_a_list).
struct Rows {
    std::string_view registry, called;  // ("Features": what vanilla's log calls them)
    u32 (*row_of)(const Reading&, Once&, u32 number, std::string& why);
    u32 (*written_out)(const Reading&, Record&, Once&);
    bool always_a_list;
};

enum class Came : u8 { kRight, kNone, kUnbound };  // kNone: it is no such set, and nothing of it is

// `at`: "#" and a tag's name, the name of an entry, one written out, or a list of the last two. What is wrong with an element is
// told, and the others are there.
Came set_of(const Reading& r, const Record::Both& at, const Rows& of, Once& made,
            const std::function<void(const std::string&)>& left_out, std::vector<u16>& out, std::string& why) {
    Allowance& may = r.files.may();
    const auto entry = [&](u32 number, std::string& wrong) {
        const u32 row = of.row_of(r, made, number, wrong);
        if (row > UINT16_MAX) return Came::kUnbound;
        return out.push_back(static_cast<u16>(row)), Came::kRight;
    };
    const auto one = [&](yyjson_val* json, nbt::Tag tag, std::string& wrong) {
        std::string full;
        if (Record::is_id(json, full)) {
            const u32 number = r.numbers.find(of.registry, full);
            if (number == Numbers::kNone) {
                wrong = "Failed to get element " + full + " from registry minecraft:" + std::string(of.registry);
                return Came::kUnbound;
            }
            return entry(number, wrong);
        }
        Record its(r, json, tag, wrong);
        const u32 row = its.good() ? of.written_out(r, its, made) : Numbers::kNone;
        if (its.good() && row <= UINT16_MAX) return out.push_back(static_cast<u16>(row)), Came::kRight;
        if (its.good()) wrong = "There are more of them than there is room for";
        return its.unbound() ? Came::kUnbound : Came::kNone;
    };
    if (yyjson_is_arr(at.json)) {
        std::vector<nbt::Tag> tags;
        if (at.tag.type == nbt::kList)
            for (const nbt::Tag t : at.tag.elements()) tags.push_back(t);
        if (!may.step(yyjson_arr_size(at.json))) return why = may.why(), Came::kNone;
        usize i, n, k = 0;
        yyjson_val* json;
        yyjson_arr_foreach(at.json, i, n, json) {
            std::string wrong;
            const Came came = one(json, yyjson_is_null(json) || k >= tags.size() ? nbt::Tag{} : tags[k++], wrong);
            if (came == Came::kUnbound) return why = std::move(wrong), came;
            if (came == Came::kNone) left_out(std::string(of.called) + ": " + wrong);
        }
        return Came::kRight;
    }
    if (const std::string_view name = text_of(at.json); yyjson_is_str(at.json) && name.starts_with('#')) {
        proto::Identifier id;
        if (!proto::parse_identifier(name.substr(1), id)) return why = "Not a tag id: " + std::string(name), Came::kNone;
        const std::string registry = "minecraft:" + std::string(of.registry),
                          full = std::string(id.ns) + ":" + std::string(id.path);
        const proto::Tags::Tag* const tag = r.tags().find(registry, full);
        if (!tag) return why = "Missing tag: '" + full + "' in '" + registry + "'", Came::kUnbound;
        if (!may.step(tag->members.size())) return why = may.why(), Came::kNone;
        for (const u32 number : tag->members)
            if (entry(number, why) != Came::kRight) return Came::kUnbound;
        return Came::kRight;
    }
    if (of.always_a_list) return why = "Not a json array", Came::kNone;
    return one(at.json, at.tag, why);
}

}  // namespace

void read_biomes(const Reading& r, Once& out) {
    // (What a biome is made of may be another's word as well: its rows say where that stands now.)
    if (!r.wants(kBiome) && !r.wants(kPlacedFeature) && !r.wants(kCarver)) return;
    Allowance& may = r.files.may();
    const Numbers::Of& biomes = r.numbers.of(kBiome);

    // By a biome's number: the jar's as they are, and what one is that a pack adds and that is wrong - a plain without anything.
    auto climate = r.rows<wg::BiomeTemperature>(kBiome, wg::jar::kBiomeTemperature, {0.8f, 0, 1});
    auto steps_of = r.rows<ft::BiomeSteps>(kBiome, ft::jar::kBiomeSteps);
    auto carvers_of = r.rows<wg::BiomeCarvers>(kBiome, wg::jar::kBiomeCarvers);
    auto chance = r.rows<float>(kBiome, sp::jar::kCreatureChance, kUsualChance);
    auto says = r.rows<unsigned>(kBiome, env::jar::kSays, env::kSaysNothing);
    auto costs_of = r.rows<sp::Costs>(kBiome, sp::jar::kCostsOf);
    std::vector<std::array<sp::List, sp::kCategories>> spawns_of(biomes.count());
    for (usize b = 0; b < std::size(sp::jar::kSpawns); ++b) std::ranges::copy(sp::jar::kSpawns[b], spawns_of[b].begin());

    std::vector<ft::StepList> lists(std::begin(ft::jar::kStepLists), std::end(ft::jar::kStepLists));
    std::vector<sp::Cost> costs(std::begin(sp::jar::kCosts), std::end(sp::jar::kCosts));
    Runs<u16> steps({std::begin(ft::jar::kStepRows), std::end(ft::jar::kStepRows)}, may);
    Runs<u16> carvers({std::begin(wg::jar::kBiomeCarverRows), std::end(wg::jar::kBiomeCarverRows)}, may);
    SpawnLists& spawns = spawn_lists_of(out);

    r.each(kBiome, [&](const Element& e, std::string& why) {
        const u32 at = biomes.find(e.id);
        u32 said = 0;
        const auto left_out = [&](const std::string& what) {
            if (++said > kMostSaid) return;
            LOG_ERROR("%s of %s: %s: it is left out%s", std::string(e.id).c_str(), r.files.pack_of(e.file).id.c_str(),
                      what.c_str(), said == kMostSaid ? ", and so is whatever else is none in it" : "");
        };
        Record biome(r, e, why);
        climate[at].has_precipitation = biome.flag("has_precipitation");
        climate[at].temperature = biome.number("temperature");
        climate[at].frozen = biome.one_of_or("temperature_modifier", kTemperatures, 0) == 1;
        biome.number("downfall");
        const AttributeMap its = read_attributes(r, biome, "attributes", AttributesOf::kABiome, left_out);
        biome.within("effects", [](Record& effects) {
            read_rgb(effects, "water_color");
            for (const std::string_view colour : {"foliage_color", "dry_foliage_color", "grass_color"})
                if (effects.has(colour)) read_rgb(effects, colour);
            effects.one_of_or("grass_color_modifier", kGrassColours, 0);
        });

        // BiomeGenerationSettings. (`look`: no client is told of it.)
        std::string wrong;
        std::vector<u16> all;
        const Record::Both cut = biome.look("carvers"), grows = biome.look("features");
        if (!biome.has("carvers")) return biome.no("No key carvers");
        const Rows of_carvers{kCarver, "Carver", &row_of_carver, &written_out_carver, false};
        if (set_of(r, cut, of_carvers, out, left_out, all, wrong) != Came::kRight) return biome.no("carvers: " + wrong);
        if (all.size() > UINT16_MAX) return biome.no("carvers: There are more of them than there is room for");
        carvers_of[at] = {carvers.of(all), static_cast<u16>(all.size())};

        if (!biome.has("features")) return biome.no("No key features");
        if (!yyjson_is_arr(grows.json)) return biome.no("features: Not a json array");
        const Rows of_features{kPlacedFeature, "Features", &row_of_placed_feature, &written_out_placed_feature, true};
        std::vector<nbt::Tag> tags;
        if (grows.tag.type == nbt::kList)
            for (const nbt::Tag t : grows.tag.elements()) tags.push_back(t);
        std::vector<ft::StepList> its_lists;
        usize i, n, k = 0;
        yyjson_val* step;
        yyjson_arr_foreach(grows.json, i, n, step) {
            all.clear(), wrong.clear();
            const nbt::Tag tag = yyjson_is_null(step) || k >= tags.size() ? nbt::Tag{} : tags[k++];
            const Came came = set_of(r, {step, tag}, of_features, out, left_out, all, wrong);
            if (came == Came::kUnbound || may.over()) return biome.no("features: " + wrong);
            if (came == Came::kNone) {
                left_out("Features: " + wrong);
                continue;
            }
            if (all.size() > UINT16_MAX || its_lists.size() == kMostSteps)
                return biome.no("features: There are more of them than there is room for");
            // Biome.validateRegistry: what would be placed further off than a chunk is no feature to have.
            for (const u16 row : all)
                if (const auto [least, most] = features_of(r, out).domain(row); least < -16 || most > 31)
                    return biome.no("features: Placement(s) cover too large domain in XZ plane, must be at most [-16, 31]");
            its_lists.push_back({steps.of(all), static_cast<u16>(all.size())});
        }
        if (!may.keep(its_lists.size() * sizeof(ft::StepList))) return biome.no(may.why());
        steps_of[at] = {static_cast<u32>(lists.size()), static_cast<u16>(its_lists.size())};
        lists.insert(lists.end(), its_lists.begin(), its_lists.end());
        if (!biome.good()) return false;

        // What the game asks. (Behind the dimension's own word, which no type of ours has: EnvironmentAttributeSystem.)
        spawns_of[at] = {}, costs_of[at] = {};
        if (const AttributeWord* const w = its.find(env::attribute::kGameplayNaturalMobSpawns); w && w->spawns) {
            for (u32 c = 0; c < sp::kCategories; ++c) spawns_of[at][c] = spawns.of(w->spawns->of[c], may);
            if (!may.keep(w->spawns->costs.size() * sizeof(sp::Cost))) return biome.no(may.why());
            costs_of[at] = {static_cast<u32>(costs.size()), static_cast<u32>(w->spawns->costs.size())};
            for (const MobSpawns::Cost& c : w->spawns->costs) costs.push_back({static_cast<u16>(c.type), c.charge, c.budget});
        }
        const AttributeWord* const likely = its.find(env::attribute::kGameplayCreatureWorldGenSpawnProbability);
        chance[at] = likely ? likely->of_number(kUsualChance) : kUsualChance;
        says[at] = env::kSaysNothing;
        for (u32 asked = 0; asked < std::size(env::kAsked); ++asked)
            if (const AttributeWord* const w = its.find(env::kAsked[asked]))
                says[at] = (says[at] & ~(3u << (2 * asked))) | static_cast<u32>(w->of_flag(false)) << (2 * asked) |
                           static_cast<u32>(w->of_flag(true)) << (2 * asked + 1);
        return true;
    });

    out.rows.take(wg::kBiomeTemperature, std::move(climate));
    out.rows.take(wg::kBiomeCarvers, std::move(carvers_of)), out.rows.take(wg::kBiomeCarverRows, carvers.take());
    out.rows.take(ft::kBiomeSteps, std::move(steps_of)), out.rows.take(ft::kStepLists, std::move(lists));
    out.rows.take(ft::kStepRows, steps.take());
    out.rows.take(sp::kSpawns, std::move(spawns_of)), out.rows.take(sp::kCostsOf, std::move(costs_of));
    out.rows.take(sp::kCosts, std::move(costs)), out.rows.take(sp::kCreatureChance, std::move(chance));
    out.rows.take(env::kSays, std::move(says));
}

}  // namespace server::packs
