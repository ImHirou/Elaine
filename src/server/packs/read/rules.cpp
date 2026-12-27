// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/rules.hpp"

#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <utility>

#include "server/save/tag_values.hpp"
#include "worldgen/random.hpp"

namespace server::packs {

namespace wg = proto::gen::worldgen;
using wg::ConditionOp;
using wg::RuleOp;

namespace {

constexpr std::string_view kRules = "worldgen/material_rule", kConditions = "worldgen/material_condition",
                           kNoises = "worldgen/noise";
constexpr u32 kMostRows = 0xFFFF;  // (a row is a u16 wherever another names it)
constexpr u32 kMostDeep = 1000;    // rules within rules, through whatever is named: one that names itself is beyond any number
constexpr u64 kSteps = 200, kBytes = 400;
constexpr i32 kLeastY = -2032, kMostY = 2031;  // DimensionType.MIN_Y, MAX_Y

template <class T, u32 N>
std::vector<T> own(const T (&rows)[N]) {
    return {std::begin(rows), std::end(rows)};
}

}  // namespace

i32 GeneratedHeights::y(Anchor a) const {
    switch (a.from) {
        case Anchor::kAbsolute: return a.at;
        case Anchor::kAboveBottom: return min_y + a.at;
        case Anchor::kBelowTop: return height - 1 + min_y - a.at;
        case Anchor::kSeaLevel: return java_add(sea_level, a.at);  // (Codec.INT: a sea may lie anywhere)
    }
    return 0;
}

Anchor read_anchor(const Reading& r, Record& in, std::string_view key) {
    Anchor out;
    if (!in.good()) return out;
    yyjson_val* const json = in.look(key).json;
    if (!json) return in.no("No key " + std::string(key)), out;
    // "Codec.xor(absolute, Codec.xor(above_bottom, Codec.xor(below_top, relative_to_sea_level)))": of two that both are read
    // there is none, and of two of which one is no number of these there is the other.
    static constexpr std::string_view kFrom[] = {"absolute", "above_bottom", "below_top", "relative_to_sea_level"};
    i32 which = -1;
    for (i32 i = static_cast<i32>(std::size(kFrom)) - 1; i >= 0; --i) {
        std::string unsaid;
        Record one(r, json, nbt::Tag{}, unsaid);
        const i32 at = one.good() && one.has(kFrom[i]) ? one.whole(kFrom[i], kLeastY, kMostY) : 0;
        if (!one.good() || !one.has(kFrom[i])) continue;
        which = which < 0 ? i : -1;
        if (which >= 0) out = {static_cast<Anchor::From>(i), at};
    }
    if (which < 0)
        in.no("Not one of absolute, above_bottom, below_top, relative_to_sea_level, from -2032 to 2031 (" + std::string(key) +
              ")");
    return out;
}

u16 read_block_state(Record& in, std::string_view key) {
    if (!in.good()) return 0;
    yyjson_val* const json = in.look(key).json;
    if (!json) return in.no("No key " + std::string(key)), u16{0};
    base::ByteBuf bytes;
    nbt::Doc tag;
    std::string why;
    world::BlockState state = 0;
    if (!to_tag(json, bytes, why) || tag.parse({bytes.data, bytes.len}) != nbt::Error::kNone ||
        !block_state_of(tag.root(), state))
        return in.no("No block state: " + std::string(yyjson_is_str(json) ? text_of(json) : "it names no block there is") + " (" +
                     std::string(key) + ")"),
               u16{0};
    return static_cast<u16>(state);
}

MaterialRows MaterialRows::of_the_jar() {
    MaterialRows out{own(wg::jar::kMaterialRules),
                     own(wg::jar::kRuleChildren),
                     own(wg::jar::kMaterialConditions),
                     own(wg::jar::kConditionBiomes),
                     own(wg::jar::kOreVeins),
                     own(wg::jar::kRandomNames),
                     {}};
    for (const std::string_view name : wg::jar::kRandomNameText) out.name_text.emplace_back(name);
    return out;
}

// ---------------------------------------------------------------------------- read

bool RuleReader::charge(Record& in) {
    if (!in.good()) return false;
    if (r_.files.may().step(kSteps) && r_.files.may().keep(kBytes)) return true;
    return in.no(r_.files.may().why());
}

void RuleReader::read_all() {
    const auto all = [&](std::string_view folder, std::vector<u32>& named, auto&& written_out) {
        const Numbers::Of& entries = r_.numbers.of(folder);
        named.assign(entries.count(), kNone);
        r_.each(folder, [&](const Element& e, std::string& why) {
            Record its(r_, e.json, nbt::Tag{}, why);
            if (!charge(its)) return false;
            const u32 made = written_out(its);
            if (made != kNone) named[entries.find(e.id)] = made;
            return made != kNone;
        });
    };
    all(kConditions, named_conditions_, [&](Record& its) { return condition_written_out(its); });
    all(kRules, named_rules_, [&](Record& its) { return rule_written_out(its); });
}

u32 RuleReader::rule(Record& in, std::string_view key) {
    if (!in.good()) return kNone;
    yyjson_val* const its = in.look(key).json;
    if (!its) return in.no("No key " + std::string(key)), kNone;
    return rule_at(in, its);
}

u32 RuleReader::rule_at(Record& in, yyjson_val* json) {
    if (!charge(in)) return kNone;
    if (std::string name; Record::is_id(json, name)) {
        Rule its;
        its.kind = Kind::kNamed, its.a = r_.numbers.find(kRules, name);
        if (its.a == Numbers::kNone)
            return in.no("Failed to get element " + name + " from registry minecraft:" + std::string(kRules)), kNone;
        rules_.push_back(std::move(its));
        return static_cast<u32>(rules_.size() - 1);
    }
    std::string why;
    Record its(r_, json, nbt::Tag{}, why);
    const u32 made = its.good() ? rule_written_out(its) : kNone;
    if (made == kNone) in.no(std::move(why));
    return made;
}

u32 RuleReader::rule_written_out(Record& its) {
    const std::string type = its.id("type");
    if (!its.good()) return kNone;
    Rule out;
    if (type == "minecraft:sequence") {
        out.kind = Kind::kSequence;
        for (const Record::Both& one : its.elements("sequence")) {
            if (!its.good()) break;
            out.rules.push_back(rule_at(its, one.json));
        }
    } else if (type == "minecraft:condition") {
        out.kind = Kind::kCondition;
        out.a = condition(its, "if_true"), out.b = rule(its, "then_run");
    } else if (type == "minecraft:block") {
        out.kind = Kind::kBlock, out.state = read_block_state(its, "result_state");
    } else if (type == "minecraft:bandlands") {
        out.kind = Kind::kBandlands;
    } else if (type == "minecraft:ore_vein") {
        out.kind = Kind::kOreVein;
        out.vein.ore = read_block_state(its, "ore_block"), out.vein.raw_ore = read_block_state(its, "raw_ore_block");
        out.vein.filler = read_block_state(its, "filler_block"),
        out.vein.raw_ore_chance = its.number("raw_ore_chance", 0.0f, 1.0f);
        out.density = functions_.function(its, "density"), out.richness = functions_.function(its, "richness");
        out.gap = functions_.function(its, "filler_gap");
    } else {
        its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/material_rule_type]: " + type);
    }
    if (!its.good()) return kNone;
    rules_.push_back(std::move(out));
    return static_cast<u32>(rules_.size() - 1);
}

u32 RuleReader::condition(Record& in, std::string_view key) {
    if (!charge(in)) return kNone;
    yyjson_val* const json = in.look(key).json;
    if (!json) return in.no("No key " + std::string(key)), kNone;
    if (std::string name; Record::is_id(json, name)) {
        Condition its;
        its.named = true, its.a = r_.numbers.find(kConditions, name);
        if (its.a == Numbers::kNone)
            return in.no("Failed to get element " + name + " from registry minecraft:" + std::string(kConditions)), kNone;
        conditions_.push_back(std::move(its));
        return static_cast<u32>(conditions_.size() - 1);
    }
    std::string why;
    Record its(r_, json, nbt::Tag{}, why);
    const u32 made = its.good() ? condition_written_out(its) : kNone;
    if (made == kNone) in.no(std::move(why));
    return made;
}

u32 RuleReader::condition_written_out(Record& its) {
    static constexpr std::pair<std::string_view, ConditionOp> kTypes[] = {
        {"minecraft:biome", ConditionOp::kBiome},
        {"minecraft:noise_threshold", ConditionOp::kNoiseThreshold},
        {"minecraft:vertical_gradient", ConditionOp::kVerticalGradient},
        {"minecraft:y_above", ConditionOp::kYAbove},
        {"minecraft:water", ConditionOp::kWater},
        {"minecraft:temperature", ConditionOp::kTemperature},
        {"minecraft:steep", ConditionOp::kSteep},
        {"minecraft:not", ConditionOp::kNot},
        {"minecraft:hole", ConditionOp::kHole},
        {"minecraft:above_preliminary_surface", ConditionOp::kAbovePreliminarySurface},
        {"minecraft:stone_depth", ConditionOp::kStoneDepth},
    };
    const std::string type = its.id("type");
    if (!its.good()) return kNone;
    const auto* const kind = std::find_if(std::begin(kTypes), std::end(kTypes), [&](const auto& t) { return t.first == type; });
    if (kind == std::end(kTypes))
        return its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/material_condition_type]: " +
                      type),
               kNone;
    Condition out;
    out.op = kind->second;
    switch (out.op) {
        case ConditionOp::kBiome:
            out.biomes = its.entries("biome_is", "worldgen/biome");
            if (!r_.files.may().keep(8 * out.biomes.size())) its.no(r_.files.may().why());
            break;
        case ConditionOp::kNoiseThreshold: {
            // (ResourceKey.codec: a name, which nobody holds against the registry before the rule is compiled.)
            const std::string noise = its.id("noise");
            out.a = its.good() ? r_.numbers.find(kNoises, noise) : kNone;
            if (out.a == Numbers::kNone) out.name = noise;
            out.d0 = its.real("min_threshold"), out.d1 = its.real("max_threshold");
            out.flag = its.flag_or("is_3d", false);
            break;
        }
        case ConditionOp::kVerticalGradient:
            out.name = its.id("random_name");
            out.low = read_anchor(r_, its, "true_at_and_below"), out.high = read_anchor(r_, its, "false_at_and_above");
            break;
        case ConditionOp::kYAbove:
            out.low = read_anchor(r_, its, "anchor");
            out.i1 = its.whole("surface_depth_multiplier", -20, 20), out.flag = its.flag("add_stone_depth");
            break;
        case ConditionOp::kWater:
            out.i0 = its.whole("offset"), out.i1 = its.whole("surface_depth_multiplier", -20, 20),
            out.flag = its.flag("add_stone_depth");
            break;
        case ConditionOp::kStoneDepth: {
            static constexpr std::string_view kSurfaces[] = {"ceiling", "floor"};  // CaveSurface
            out.i0 = its.whole("offset");
            out.flag = its.flag("add_surface_depth");
            out.i1 = its.whole("secondary_depth_range");
            out.flag |= its.one_of("surface_type", kSurfaces) == 0 ? 2 : 0;
            break;
        }
        case ConditionOp::kNot: out.a = condition(its, "invert"); break;
        default: break;
    }
    if (!its.good()) return kNone;
    conditions_.push_back(std::move(out));
    return static_cast<u32>(conditions_.size() - 1);
}

// ---------------------------------------------------------------------------- compiled

bool RuleReader::compile(u32 rule, World& world, u16& root, std::string& why) const {
    const u32 row = rule_row(rule, world, 0, why);
    root = static_cast<u16>(row);
    return row != kNone;
}

namespace {
constexpr std::string_view kTooMuch = "The material rules come to more than 65535 parts";
template <class T>
u32 append(std::vector<T>& rows, const T& row, std::string& why) {
    if (rows.size() >= kMostRows) return why = kTooMuch, ~0u;
    rows.push_back(row);
    return static_cast<u32>(rows.size() - 1);
}
}  // namespace

// (Every use of a rule that is named is rows of its own, as vanilla compiles it anew: MaterialRule.HolderHolder.)
u32 RuleReader::rule_row(u32 at, World& world, u32 deep, std::string& why) const {
    if (deep > kMostDeep || !r_.files.may().step())
        return why = "The material rule goes round in a circle, or is made of more than a thousand one within the other", kNone;
    const Rule& its = rules_[at];
    switch (its.kind) {
        case Kind::kNamed: {
            const u32 named = named_rules_[its.a];
            if (named == kNone) return why = "Unbound value: " + std::string(r_.numbers.of(kRules).name(its.a)), kNone;
            return rule_row(named, world, deep + 1, why);
        }
        case Kind::kSequence: {
            if (its.rules.size() == 1)
                return rule_row(its.rules[0], world, deep + 1, why);  // "this.sequence.getFirst().compile(context)"
            std::vector<u16> made;
            for (const u32 one : its.rules) {
                const u32 row = rule_row(one, world, deep + 1, why);
                if (row == kNone) return kNone;
                made.push_back(static_cast<u16>(row));
            }
            const usize first = world.out.children.size();
            if (first + made.size() > kMostRows) return why = kTooMuch, kNone;
            world.out.children.insert(world.out.children.end(), made.begin(), made.end());
            return append(world.out.rules, {RuleOp::kSequence, static_cast<u16>(first), static_cast<u16>(made.size())}, why);
        }
        case Kind::kCondition: {
            const u32 condition = condition_row(its.a, world, deep + 1, why);
            const u32 then = condition == kNone ? kNone : rule_row(its.b, world, deep + 1, why);
            if (then == kNone) return kNone;
            return append(world.out.rules, {RuleOp::kCondition, static_cast<u16>(condition), static_cast<u16>(then)}, why);
        }
        case Kind::kBlock: return append(world.out.rules, {RuleOp::kBlock, its.state, 0}, why);
        case Kind::kBandlands: return append(world.out.rules, {RuleOp::kBandlands, 0, 0}, why);
        case Kind::kOreVein: {
            wg::OreVein vein = its.vein;
            const auto sampler = [&](u32 function, u16& to) {
                const u32 node = world.functions.sampler(function, why);
                to = static_cast<u16>(node);
                return node != worldgen::Compiler::kNone;
            };
            if (!sampler(its.density, vein.density) || !sampler(its.richness, vein.richness) ||
                !sampler(its.gap, vein.filler_gap))
                return kNone;
            const u32 row = append(world.out.veins, vein, why);
            return row == kNone ? kNone : append(world.out.rules, {RuleOp::kOreVein, static_cast<u16>(row), 0}, why);
        }
    }
    return kNone;
}

u32 RuleReader::condition_row(u32 at, World& world, u32 deep, std::string& why) const {
    if (deep > kMostDeep || !r_.files.may().step())
        return why = "The material condition goes round in a circle, or is made of more than a thousand one within the other",
               kNone;
    const Condition& its = conditions_[at];
    if (its.named) {
        const u32 named = named_conditions_[its.a];
        if (named == kNone) return why = "Unbound value: " + std::string(r_.numbers.of(kConditions).name(its.a)), kNone;
        return condition_row(named, world, deep + 1, why);
    }
    wg::MaterialCondition row{its.op, its.flag, its.i0, its.i1, 0, its.d0, its.d1};
    switch (its.op) {
        case ConditionOp::kBiome:
            if (world.out.biomes.size() + its.biomes.size() > (1u << 20)) return why = kTooMuch, kNone;
            row.i0 = static_cast<i32>(world.out.biomes.size()), row.i1 = static_cast<i32>(its.biomes.size());
            for (const u32 biome : its.biomes) world.out.biomes.push_back(static_cast<u16>(biome));
            break;
        case ConditionOp::kNoiseThreshold: {
            if (its.a == Numbers::kNone)
                return why = "Missing key in ResourceKey[minecraft:root / minecraft:worldgen/noise]: " + its.name, kNone;
            // (The nether's two are, for a rule, what NormalNoise.create makes of them: worldgen::Noises has those behind the
            // registry's.)
            row.i0 = static_cast<i32>(its.a);
            if (its.a == wg::noise::kNetherTemperature || its.a == wg::noise::kNetherVegetation) {
                world.nether = true;
                row.i0 = static_cast<i32>(r_.numbers.of(kNoises).count() + (its.a == wg::noise::kNetherVegetation));
            }
            break;
        }
        case ConditionOp::kVerticalGradient: {
            row.i0 = world.heights.y(its.low), row.i1 = world.heights.y(its.high);
            if (!r_.files.may().step(world.out.name_text.size())) return why = r_.files.may().why(), kNone;
            auto name = std::find(world.out.name_text.begin(), world.out.name_text.end(), its.name);
            if (name == world.out.name_text.end()) {
                const worldgen::Seed128 hash = worldgen::seed_from_hash_of(its.name);
                world.out.names.push_back({hash.lo, hash.hi});
                name = world.out.name_text.insert(name, its.name);
            }
            row.i2 = static_cast<i32>(name - world.out.name_text.begin());
            break;
        }
        case ConditionOp::kYAbove: row.i0 = world.heights.y(its.low); break;
        case ConditionOp::kNot: {
            const u32 inner = condition_row(its.a, world, deep + 1, why);
            if (inner == kNone) return kNone;
            row.i0 = static_cast<i32>(inner);
            break;
        }
        default: break;
    }
    return append(world.out.conditions, row, why);
}

}  // namespace server::packs
