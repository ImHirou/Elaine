// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/state_provider.hpp"

#include <yyjson.h>

#include <algorithm>
#include <charconv>
#include <iterator>

#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"
#include "server/items/predicates.hpp"
#include "server/packs/json.hpp"
#include "server/save/tag_values.hpp"
#include "worldgen/mth.hpp"
#include "worldgen/normal_noise.hpp"

#include PROTO_GEN_BLOCK_DATA_HPP

namespace server::packs {

using proto::BlockPos;
using world::BlockState;

namespace {

constexpr std::string_view kDirections[] = {"down", "up", "north", "south", "west", "east"};  // Direction.CODEC, by ordinal
constexpr std::string_view kAxes[] = {"y", "y", "z", "z", "x", "x"};
constexpr u32 kDeepest = 128;
constexpr i32 kMostVariety = 64;  // InclusiveRange.codec(Codec.INT, 1, 64)
constexpr i64 kProperties = 4;    // the properties of a state, found by their names

BlockPos moved(BlockPos p, i32 dx, i32 dy, i32 dz) { return {java_add(p.x, dx), java_add(p.y, dy), java_add(p.z, dz)}; }

// ---------------------------------------------------------------------------- the properties of a state

// `state` with the value `to` of a property of that name and of so many values; as it is, where its block has none such or that
// none such value. (The values are how two properties of one name are told apart: a portal's axis has no y.)
BlockState with_value(BlockState state, std::string_view name, usize values, std::string_view to) {
    const u32 block = world::block_of(state);
    for (u32 i = 0, n = world::block_property_count(block); i < n; ++i) {
        const world::BlockProperty p = world::block_property(block, i);
        if (p.name != name || (values != 0 && p.values.size() != values)) continue;
        const auto at = std::ranges::find(p.values, to);
        if (at == p.values.end()) return state;
        const i32 was = static_cast<i32>((state - world::block_info(block).first_state) / p.stride % p.values.size());
        return static_cast<BlockState>(state + (static_cast<i32>(at - p.values.begin()) - was) * static_cast<i32>(p.stride));
    }
    return state;
}

// NoiseProvider.getRandomState(states, noiseValue): "(int) (Math.clamp((1.0f + noiseValue) / 2.0f, 0.0f, 0.9999f) * size)" of so
// many. (What is no number is the first: "(int) NaN" is nought.)
usize by_noise(float value, usize count) {
    const float v = (1.0f + value) / 2.0f;
    return v >= 0.0f ? static_cast<usize>(std::min(v, 0.9999f) * static_cast<float>(count)) : 0;
}
double clamped_map(double value, double from_min, double from_max, double to_min, double to_max) {  // Mth.clampedMap
    const double factor = (value - from_min) / (from_max - from_min);
    return factor < 0.0 ? to_min : factor > 1.0 ? to_max : worldgen::lerp(factor, to_min, to_max);
}
float noise_at(const std::vector<worldgen::Layer>& layers, double x, double y, double z) {
    return worldgen::Noise{layers.data(), static_cast<u32>(layers.size()), false}.get(x, y, z);
}

// What a value of these layers costs (StateLevel::pay): PerlinNoise.get takes as long as a unit is.
i64 cost_of(const std::vector<worldgen::Layer>& layers) { return 1 + static_cast<i64>(layers.size()); }

// getState: where there is none, what stands there.
BlockState state_of(const StateProvider& p, StateLevel& level, const Draws& draws, BlockPos pos) {
    const i32 state = p.optional_state(level, draws, pos);
    return state >= 0 ? static_cast<BlockState>(state) : level.state(pos);
}

}  // namespace

// ---------------------------------------------------------------------------- asked

i32 BlockPredicate::Anchor::y(const StateLevel& level) const {
    switch (from) {
        case kAbsolute: return at;
        case kAboveBottom: return level.gen_min_y + at;
        case kBelowTop: return level.gen_height - 1 + level.gen_min_y - at;
        case kSeaLevel: return level.sea_level + at;
    }
    return at;
}

bool BlockPredicate::test(StateLevel& level, BlockPos pos) const {
    if (!level.pay()) return false;
    const BlockPos at = moved(pos, offset[0], offset[1], offset[2]);
    switch (kind) {
        case kMatchingBlocks:
        case kMatchingBlockTag: return set.has(world::block_of(level.state(at)));
        case kMatchingFluids: return has_fluid(world::fluid_of(level.state(at)));
        case kMatchingBiomes: return set.has(level.biome(pos));
        case kHasSturdyFace: return level.sturdy(at, direction);
        case kSolid: return world::is_solid(level.state(at));
        case kReplaceable: return world::is_replaceable(level.state(at));
        case kWouldSurvive: return level.survives(state, at);
        case kInsideWorldBounds: return at.y >= level.min_y && at.y < level.min_y + level.height;
        case kAnyOf: return std::ranges::any_of(terms, [&](const BlockPredicate& t) { return t.test(level, pos); });
        case kAllOf: return std::ranges::all_of(terms, [&](const BlockPredicate& t) { return t.test(level, pos); });
        case kNot: return !terms.front().test(level, pos);
        case kTrue: return true;
        case kUnobstructed:
            return level.unobstructed(pos);  // ("Shapes.block().move(pos)": its offset is read, and asked by nobody)
        case kHeightRange: return pos.y >= low.y(level) && pos.y <= high.y(level);
        case kVolumeMatch:
            for (i32 x = offset[0]; x <= most[0]; ++x)
                for (i32 z = offset[2]; z <= most[2]; ++z)
                    for (i32 y = offset[1]; y <= most[1]; ++y)
                        if (!terms.front().test(level, moved(pos, x, y, z)) || level.over) return false;
            return true;
        case kBelowHeightmap: return pos.y < level.surface(direction, pos.x, pos.z);
    }
    return false;
}

i32 StateProvider::state_at(StateLevel& level, const Draws& draws, BlockPos pos) const {
    if (!level.pay()) return -1;
    const auto one_of = [&](const std::vector<BlockState>& all) {
        return static_cast<i32>(all[static_cast<usize>(draws.next_int(draws.user, static_cast<i32>(all.size())))]);
    };
    const auto noise_value = [&] {  // NoiseBasedStateProvider.getNoiseValue
        const double by = static_cast<double>(scale);
        return noise_at(*noise, static_cast<double>(pos.x) * by, static_cast<double>(pos.y) * by,
                        static_cast<double>(pos.z) * by);
    };
    switch (kind) {
        case kSimple: return static_cast<i32>(state);
        case kWeighted: return static_cast<i32>(states[draw_weighted(weights, draws)]);
        case kCopyProperties:
            if (!level.pay(kProperties)) return -1;
            return world::with_properties_of(state_of(terms.front(), level, draws, pos), level.state(pos));
        case kRandomBlock:  // HolderSet.getRandomElement
            if (blocks.members.empty()) return -1;
            return world::block_info(
                       blocks.members[static_cast<usize>(draws.next_int(draws.user, static_cast<i32>(blocks.members.size())))])
                .default_state;
        case kRandomizedInt: {
            if (!level.pay(kProperties)) return -1;
            const BlockState its = state_of(terms.front(), level, draws, pos);
            const u32 block = world::block_of(its);
            for (u32 i = 0, n = world::block_property_count(block); i < n; ++i) {
                const world::BlockProperty p = world::block_property(block, i);
                if (p.name != property || p.values.front().find_first_not_of("0123456789") != std::string_view::npos) continue;
                // (Its values are whole numbers, one after the other. If it has not all that may be drawn, it stays as it is.)
                const i64 first = std::strtol(std::string(p.values.front()).c_str(), nullptr, 10);
                if (values.least() < first || values.most() >= first + static_cast<i64>(p.values.size())) return its;
                const std::string value = std::to_string(values.sample(draws));
                if (draws.threw || std::ranges::find(p.values, value) == p.values.end()) return level.throws();
                return with_value(its, property, 0, value);
            }
            return its;
        }
        case kRotated: {
            if (!level.pay(kProperties)) return -1;
            const u32 dir = direction >= 0 ? static_cast<u32>(direction) : static_cast<u32>(draws.next_int(draws.user, 6));
            BlockState its = state_of(terms.front(), level, draws, pos);
            its = with_value(its, "axis", 3, kAxes[dir]);                            // BlockStateProperties.AXIS
            its = with_value(its, "facing", 6, kDirections[dir]);                    // FACING
            return dir >= 2 ? with_value(its, "facing", 4, kDirections[dir]) : its;  // HORIZONTAL_FACING
        }
        case kRuleBased:
            for (usize i = 0; i < rules.size() && !level.over; ++i) {
                if (!rules[i].test(level, pos)) continue;
                if (const i32 its = terms[i].optional_state(level, draws, pos); its >= 0) return its;
            }
            return terms.size() > rules.size() ? terms.back().optional_state(level, draws, pos) : -1;
        case kNoise:
            if (!level.pay(cost_of(*noise))) return -1;
            return static_cast<i32>(states[by_noise(noise_value(), states.size())]);
        case kNoiseThreshold:
            if (!level.pay(cost_of(*noise))) return -1;
            if (static_cast<double>(noise_value()) < static_cast<double>(threshold)) return one_of(states);
            return draws.next_float(draws.user) < high_chance ? one_of(high) : static_cast<i32>(state);
        case kDualNoise: {
            if (!level.pay(cost_of(*noise) + cost_of(*slow))) return -1;
            const auto slow_value = [&](i32 x, i32 y, i32 z) {
                return noise_at(*slow, static_cast<double>(static_cast<float>(x) * slow_scale),
                                static_cast<double>(static_cast<float>(y) * slow_scale),
                                static_cast<double>(static_cast<float>(z) * slow_scale));
            };
            // (`slow_scale` is multiplied as a float, and one of 1e38 leaves no number of a place: "(int) NaN" is nought, and of
            // a list of none "get(0)" is an exception.)
            const i32 many = proto::java_int(clamped_map(static_cast<double>(slow_value(pos.x, pos.y, pos.z)), -1.0, 1.0,
                                                         static_cast<double>(variety[0]), static_cast<double>(variety[1] + 1)));
            BlockState possible[kMostVariety + 1];
            if (many < 1) return level.throws();
            DCHECK(many <= kMostVariety + 1);
            if (!level.pay(many * cost_of(*slow))) return -1;
            for (i32 i = 0; i < many; ++i)
                possible[i] =
                    states[by_noise(slow_value(java_add(pos.x, i * 54545), pos.y, java_add(pos.z, i * 34234)), states.size())];
            return static_cast<i32>(possible[by_noise(noise_value(), static_cast<usize>(many))]);
        }
    }
    return -1;
}

namespace {
bool with_tags(BlockPredicate& p, const proto::Tags& tags, Allowance* may) {
    bool other = p.set.with(tags, may);
    for (BlockPredicate& t : p.terms) other |= with_tags(t, tags, may);
    return other;
}
}  // namespace
bool BlockPredicate::with(const proto::Tags& tags, Allowance* may) { return with_tags(*this, tags, may); }
bool StateProvider::with(const proto::Tags& tags, Allowance* may) {
    bool other = blocks.with(tags, may);
    for (BlockPredicate& p : rules) other |= with_tags(p, tags, may);
    for (StateProvider& t : terms) other |= t.with(tags, may);
    return other;
}

// ---------------------------------------------------------------------------- read

namespace {

constexpr std::string_view kProviders = "worldgen/block_state_provider";

class ProviderReader {
  public:
    ProviderReader(const Reading& r, std::string& why) : r_(r), why_(why) {}

    bool provider(Record& in, std::string_view key, StateProvider& out) {
        return in.has(key) ? provider(in, Record::Both{in.json(key), in.tag(key)}, out) : in.no("No key " + std::string(key));
    }
    // STATE_OR_PROVIDER_CODEC, "Codec.xor(BlockState.FULL_CODEC, TYPED_CODEC)": what is either, and not both. False: `why_`.
    bool written(Record::Both at, StateProvider& out);
    bool predicate(Record& in, std::string_view key, BlockPredicate& out) {
        return in.has(key) ? predicate(in, Record::Both{in.json(key), in.tag(key)}, out) : in.no("No key " + std::string(key));
    }

  private:
    // One more within another: how deep, and what is kept of it.
    struct Deeper {
        Deeper(ProviderReader& of, Record& in, usize bytes) : of_(of) {
            if (++of_.deep_ > kDeepest) in.no("It is nested deeper than this server reads");
            if (!of_.r_.files.may().keep(bytes)) in.no("there is more of it than is kept");
        }
        ~Deeper() { --of_.deep_; }
        Deeper(const Deeper&) = delete;
        Deeper& operator=(const Deeper&) = delete;
        ProviderReader& of_;
    };

    // BlockState.CODEC: a block's name - it is its default state -, or {id, properties}.
    bool state(Record& in, Record::Both at, BlockState& out) {
        if (block_state_of(at.tag, out)) return true;
        return in.no("No block state: " + std::string(yyjson_is_str(at.json) ? text_of(at.json) : "it names no block there is"));
    }
    bool state(Record& in, std::string_view key, BlockState& out) {
        return in.has(key) ? state(in, {in.json(key), in.tag(key)}, out) : in.no("No key " + std::string(key));
    }
    // ExtraCodecs.nonEmptyList(BlockState.CODEC.listOf())
    void states(Record& in, std::string_view key, std::vector<BlockState>& out) {
        for (const Record::Both& one : in.elements(key))
            if (!state(in, one, out.emplace_back())) return;
        if (in.good() && out.empty()) in.no("List must have contents: " + std::string(key));
        if (!r_.files.may().keep(out.size() * sizeof(BlockState))) in.no("there is more of it than is kept");
    }

    bool provider(Record& in, Record::Both at, StateProvider& out);
    bool typed(Record& its, Record::Both at, StateProvider& out);  // BlockStateProvider.TYPED_CODEC
    bool predicate(Record& in, Record::Both at, BlockPredicate& out);
    void noise(Record& in, std::string_view key, i64 seed, std::shared_ptr<const std::vector<worldgen::Layer>>& out);
    // Vec3i.offsetCodec(16), or Vec3i.CODEC (`most` 0: any); `needed`: a field that has to be there.
    void offset(Record& in, std::string_view key, i32 most, bool needed, i32 (&out)[3]) {
        if (!needed && !in.has(key)) return;
        const std::vector<Record::Both> all = in.elements(key);
        if (!in.good()) return;
        if (all.size() != 3 || !std::ranges::all_of(all, [](const Record::Both& b) { return yyjson_is_num(b.json); }))
            return void(in.no("Input is not a list of 3 ints: " + std::string(key)));
        for (usize i = 0; i < 3; ++i) {
            out[i] = Record::int_of(all[i].json);
            if (most != 0 && (out[i] > most || out[i] < -most))
                in.no("Position out of range, expected at most " + std::to_string(most) + ": " + std::to_string(out[i]));
        }
    }
    void anchor(Record& in, std::string_view key, BlockPredicate::Anchor& out) {
        if (!in.has(key)) return void(in.no("No key " + std::string(key)));
        if (!read_anchor(r_, {in.json(key), in.tag(key)}, out))
            in.no("Not one of absolute, above_bottom, below_top, relative_to_sea_level, from -2032 to 2031: " + std::string(key));
    }

    const Reading& r_;
    std::string& why_;
    u32 deep_ = 0;
    std::vector<std::string> named_;  // of the registry, those that are being read: one of them again is a circle
};

// NormalNoise.DIRECT_CODEC, and the layers that are made of it.
void ProviderReader::noise(Record& in, std::string_view key, i64 seed, std::shared_ptr<const std::vector<worldgen::Layer>>& out) {
    in.within(key, [&](Record& its) {
        worldgen::NoiseParameters p;
        // (Codec.doubleRange)
        const auto within = [&](yyjson_val* v, double least, double& to) {
            constexpr double kMost = 1000000.0;
            if (!yyjson_is_num(v)) return void(its.no("Not a number"));
            to = yyjson_get_num(v);
            if (!(to >= least && to <= kMost)) its.no("Value " + std::to_string(to) + " outside of range");
        };
        if (its.has("base_amplitude")) within(its.json("base_amplitude"), 9.999999747378752E-6, p.base_amplitude);
        p.base_octave = its.whole("base_octave", -32, 32);
        p.octave_count = its.whole_or("octave_count", 1, 1, worldgen::NoiseParameters::kMostOctaves);
        if (yyjson_val* const v = its.json("normalize"); v) {
            if (yyjson_is_bool(v))
                p.normalize = yyjson_get_bool(v) ? worldgen::NoiseParameters::kEnabled : worldgen::NoiseParameters::kDisabled;
            else if (yyjson_is_str(v) && text_of(v) == "legacy")
                p.normalize = worldgen::NoiseParameters::kLegacy;
            else
                its.no("Not a boolean, nor \"legacy\": normalize");
        }
        if (its.has("amplitude_modifiers"))
            for (const Record::Both& one : its.elements("amplitude_modifiers"))
                within(one.json, 0.0, p.amplitudes.emplace_back());
        if (its.good() && !p.amplitudes.empty() && p.amplitudes.size() != static_cast<usize>(p.octave_count))
            its.no("amplitude_modifiers has to have one for each octave, or none");
        if (!its.good() || !r_.files.may().keep(sizeof(worldgen::Layer) * 2 * static_cast<usize>(p.octave_count))) return;
        out = std::make_shared<const std::vector<worldgen::Layer>>(worldgen::noise_layers(p, seed));
    });
}

bool ProviderReader::provider(Record& in, Record::Both at, StateProvider& out) {
    const Deeper deeper(*this, in, sizeof out);
    if (!in.good()) return false;
    if (std::string name; Record::is_id(at.json, name)) {  // one of the registry's
        const usize colon = name.find(':');
        const std::span<const Resources::Resource> stack =
            r_.files.stack(name.substr(0, colon), std::string(kProviders) + "/" + name.substr(colon + 1) + ".json");
        if (r_.numbers.find(kProviders, name) == Numbers::kNone || stack.empty())
            return in.no("Failed to get element " + name + " from registry minecraft:" + std::string(kProviders));
        if (std::ranges::find(named_, name) != named_.end()) return in.no(name + " is made of itself");
        Reading::Buffers buffers;
        if (!r_.read(stack.back(), buffers, why_)) return in.no(why_);
        named_.push_back(name);
        const bool good = written({buffers.json.root(), buffers.doc.root()}, out);
        named_.pop_back();
        return good || in.no(why_);
    }
    return written(at, out) || in.no(why_);
}

bool ProviderReader::written(Record::Both at, StateProvider& out) {
    using P = StateProvider;
    Record its(r_, at.json, at.tag, why_);
    if (its.good() && !its.has("type")) {
        out.kind = P::kSimple;
        return state(its, at, out.state);
    }
    if (its.good() && its.has("id") && block_state_of(at.tag, out.state)) {
        std::string unsaid;
        ProviderReader another(r_, unsaid);
        another.deep_ = deep_, another.named_ = named_;
        Record same(r_, at.json, at.tag, unsaid);
        StateProvider both;
        if (another.typed(same, at, both)) return its.no("Both alternatives read successfully, can not pick the correct one");
        out.kind = P::kSimple;
        return true;
    }
    return typed(its, at, out);
}

bool ProviderReader::typed(Record& its, Record::Both at, StateProvider& out) {
    using P = StateProvider;
    static constexpr std::string_view kKinds[] = {
        "minecraft:copy_properties", "minecraft:dual_noise",     "minecraft:noise",   "minecraft:noise_threshold",
        "minecraft:random_block",    "minecraft:randomized_int", "minecraft:rotated", "minecraft:rule_based",
        "minecraft:simple",          "minecraft:weighted"};
    const std::string type = its.id("type");
    const auto* const kind = std::ranges::find(kKinds, type);
    if (its.good() && kind == std::end(kKinds)) its.no("Unknown registry key in minecraft:block_state_provider_type: " + type);
    if (!its.good()) return false;
    out.kind = static_cast<P::Kind>(kind - kKinds);
    const auto of_noise = [&] {
        i64 seed = 0;
        if (yyjson_val* const v = its.json("seed"); !v)
            its.no("No key seed");
        else if (!yyjson_is_num(v))
            its.no("Not a number: seed");
        else
            seed = at.tag.get("seed").as_long();
        out.scale = its.number("scale", kAboveNought);
        noise(its, "noise", seed, out.noise);
        return seed;
    };
    switch (out.kind) {
        case P::kSimple: state(its, "state", out.state); break;
        case P::kCopyProperties: provider(its, "source", out.terms.emplace_back()); break;
        case P::kWeighted:
            out.weights = summed(read_weighted(
                its, "entries", [&](Record& one, Record::Both data) { state(one, data, out.states.emplace_back()); }));
            break;
        case P::kRandomBlock: out.blocks = read_set(r_, its, "blocks", "block", proto::Tags::Use::kWalked); break;
        case P::kRandomizedInt:
            provider(its, "source", out.terms.emplace_back());
            out.property = its.text("property");
            read_int_provider(r_, its, "values", why_, out.values);
            break;
        case P::kRotated:
            provider(its, "state", out.terms.emplace_back());
            if (its.has("direction")) out.direction = static_cast<i32>(its.one_of("direction", kDirections));
            break;
        case P::kRuleBased:
            its.each("rules", [&](Record& rule) {
                predicate(rule, "if_true", out.rules.emplace_back());
                provider(rule, "then", out.terms.emplace_back());
            });
            if (its.has("fallback")) provider(its, "fallback", out.terms.emplace_back());
            break;
        case P::kNoise: of_noise(), states(its, "states", out.states); break;
        case P::kNoiseThreshold:
            of_noise();
            out.threshold = its.number("threshold", -1.0f, 1.0f), out.high_chance = its.number("high_chance", 0.0f, 1.0f);
            state(its, "default_state", out.state);
            states(its, "low_states", out.states), states(its, "high_states", out.high);
            break;
        case P::kDualNoise: {
            const i64 seed = of_noise();
            states(its, "states", out.states);
            // InclusiveRange.codec(Codec.INT, 1, 64): one number, two, or {min_inclusive, max_inclusive}
            if (yyjson_val* const v = its.json("variety"); yyjson_is_num(v)) {
                out.variety[0] = out.variety[1] = its.whole("variety", 1, kMostVariety);
            } else if (yyjson_is_arr(v)) {
                const std::vector<Record::Both> ends = its.elements("variety");
                if (ends.size() != 2 || !yyjson_is_num(ends[0].json) || !yyjson_is_num(ends[1].json))
                    its.no("Input is not a list of 2 elements: variety");
                else
                    out.variety[0] = Record::int_of(ends[0].json), out.variety[1] = Record::int_of(ends[1].json);
            } else {
                its.within("variety", [&](Record& ends) {
                    out.variety[0] = ends.whole("min_inclusive"), out.variety[1] = ends.whole("max_inclusive");
                });
            }
            if (its.good() && (out.variety[0] > out.variety[1] || out.variety[0] < 1 || out.variety[1] > kMostVariety))
                its.no("min_inclusive must be less than or equal to max_inclusive, and both from 1 to 64: variety");
            out.slow_scale = its.number("slow_scale", kAboveNought);
            noise(its, "slow_noise", seed, out.slow);
            break;
        }
    }
    return its.good();
}

bool ProviderReader::predicate(Record& in, Record::Both at, BlockPredicate& out) {
    using P = BlockPredicate;
    static constexpr std::string_view kKinds[] = {"minecraft:matching_blocks",
                                                  "minecraft:matching_block_tag",
                                                  "minecraft:matching_fluids",
                                                  "minecraft:matching_biomes",
                                                  "minecraft:has_sturdy_face",
                                                  "minecraft:solid",
                                                  "minecraft:replaceable",
                                                  "minecraft:would_survive",
                                                  "minecraft:inside_world_bounds",
                                                  "minecraft:any_of",
                                                  "minecraft:all_of",
                                                  "minecraft:not",
                                                  "minecraft:true",
                                                  "minecraft:unobstructed",
                                                  "minecraft:height_range",
                                                  "minecraft:volume_match",
                                                  "minecraft:below_heightmap"};
    constexpr i32 kFarthest = 16;
    const Deeper deeper(*this, in, sizeof out);
    if (!in.good()) return false;
    Record its(r_, at.json, at.tag, why_);
    const std::string type = its.id("type");
    const auto* const kind = std::ranges::find(kKinds, type);
    if (its.good() && kind == std::end(kKinds)) its.no("Unknown registry key in minecraft:block_predicate_type: " + type);
    if (!its.good()) return in.no(why_);
    out.kind = static_cast<P::Kind>(kind - kKinds);
    switch (out.kind) {
        case P::kMatchingBlockTag: {  // TagKey.codec: a name, whether there is such a tag or not
            out.set.registry = "minecraft:block", out.set.tag = its.id("tag");
            out.set.with(r_.tags(), &r_.files.may());
            break;
        }
        case P::kMatchingBlocks: out.set = read_set(r_, its, "blocks", "block", proto::Tags::Use::kAsked); break;
        case P::kMatchingFluids: {
            out.set = read_set(r_, its, "fluids", "fluid", proto::Tags::Use::kAsked);
            if (!its.good() || !its.has("state")) break;
            std::string wrong;
            LootReading reading{nullptr, wrong};
            StateFilter filter;
            if (!read_state_filter(reading, its.tag("state"), filter)) return its.no(wrong), in.no(why_);
            if (!r_.files.may().step(filter.each.size()))
                return its.no("it takes more work than is done for data packs"), in.no(why_);
            out.fluid_states = 0;
            for (u32 f = 0; f < world::fluid::kStateCount; ++f)
                out.fluid_states |= static_cast<u64>(filter.matches_fluid(static_cast<world::FluidState>(f))) << f;
            break;
        }
        case P::kMatchingBiomes:
            out.set = read_set(r_, its, "biomes", "worldgen/biome", proto::Tags::Use::kAsked);
            return its.good() || in.no(why_);
        case P::kHasSturdyFace: out.direction = static_cast<u8>(its.one_of("direction", kDirections)); break;
        case P::kWouldSurvive: state(its, "state", out.state); break;
        case P::kAnyOf:
        case P::kAllOf:
            for (const Record::Both& one : its.elements("predicates"))
                if (!predicate(its, one, out.terms.emplace_back())) break;
            return its.good() || in.no(why_);
        case P::kNot: predicate(its, "predicate", out.terms.emplace_back()); return its.good() || in.no(why_);
        case P::kTrue: return true;
        case P::kHeightRange:
            anchor(its, "min_inclusive", out.low), anchor(its, "max_inclusive", out.high);
            return its.good() || in.no(why_);
        case P::kVolumeMatch:
            offset(its, "min", kFarthest, true, out.offset), offset(its, "max", kFarthest, true, out.most);
            for (usize i = 0; its.good() && i < 3; ++i)
                if (out.offset[i] > out.most[i]) its.no("min bound cannot be larger than max bound");
            predicate(its, "match", out.terms.emplace_back());
            return its.good() || in.no(why_);
        case P::kBelowHeightmap:
            out.direction = static_cast<u8>(its.one_of("heightmap", kHeightmapNames));
            return its.good() || in.no(why_);
        case P::kSolid:
        case P::kReplaceable:
        case P::kInsideWorldBounds: break;
        case P::kUnobstructed: {
            i32 unasked[3] = {0, 0, 0};
            offset(its, "offset", 0, false, unasked);
            return its.good() || in.no(why_);
        }
    }
    offset(its, "offset", kFarthest, false, out.offset);
    return its.good() || in.no(why_);
}

}  // namespace

bool read_anchor(const Reading& r, const Record::Both& at, BlockPredicate::Anchor& out) {
    static constexpr std::string_view kFrom[] = {"absolute", "above_bottom", "below_top", "relative_to_sea_level"};
    constexpr i32 kLeast = -2032, kMost = 2031;  // DimensionType.MIN_Y, MAX_Y
    // "ExtraCodecs.singleKeyDispatch(Type.CODEC, ...)": one entry and no other, by what it is counted from.
    if (!yyjson_is_obj(at.json) || yyjson_obj_size(at.json) != 1) return false;
    std::string unsaid;
    Record one(r, at.json, at.tag, unsaid);
    for (u32 i = 0; i < std::size(kFrom); ++i)
        if (one.has(kFrom[i])) {
            out = {static_cast<BlockPredicate::Anchor::From>(i), one.whole(kFrom[i], kLeast, kMost)};
            return one.good();
        }
    return false;
}
bool read_state_provider(const Reading& r, Record& in, std::string_view key, std::string& why, StateProvider& out) {
    return ProviderReader(r, why).provider(in, key, out);
}
bool read_written_state_provider(const Reading& r, const Record::Both& at, std::string& why, StateProvider& out) {
    return ProviderReader(r, why).written(at, out);
}
bool read_block_predicate(const Reading& r, Record& in, std::string_view key, std::string& why, BlockPredicate& out) {
    return ProviderReader(r, why).predicate(in, key, out);
}

}  // namespace server::packs
