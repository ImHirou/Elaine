// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/int_provider.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <iterator>

#include "proto/entity_codec.hpp"
#include "proto/identifier.hpp"
#include "server/packs/json.hpp"

namespace server::packs {

// ---------------------------------------------------------------------------- a set

void NamedSet::of(std::vector<u16> all) {
    members = std::move(all);
    bits.clear();
    for (const u16 n : members) {
        if (n >> 6 >= bits.size()) bits.resize((n >> 6) + 1u);
        bits[n >> 6] |= u64{1} << (n & 63);
    }
}
bool NamedSet::with(const proto::Tags& tags, Allowance* may) {
    if (tag.empty()) return false;
    const proto::Tags::Tag* const now = tags.find(registry, tag, use);
    std::vector<u16> all;
    if (now) all.assign(now->members.begin(), now->members.end());
    if (all == members || (may && !may->keep(all.size() * 3))) return false;
    of(std::move(all));
    return true;
}

NamedSet read_set(const Reading& r, Record& in, std::string_view key, std::string_view registry, proto::Tags::Use use) {
    NamedSet out;
    out.use = use;
    const std::vector<u32> all = in.entries(key, registry);
    if (!in.good()) return out;
    if (!r.files.may().keep(sizeof out + all.size() * 3)) return in.no("there is more of it than is kept"), out;
    out.registry = "minecraft:" + std::string(registry);
    out.of({all.begin(), all.end()});
    yyjson_val* const v = in.json(key);
    const std::string_view said = yyjson_is_str(v) ? text_of(v) : std::string_view();
    proto::Identifier id;
    if (said.starts_with('#') && proto::parse_identifier(said.substr(1), id))
        out.tag = std::string(id.ns) + ":" + std::string(id.path);
    return out;
}

// ---------------------------------------------------------------------------- by weights

std::vector<i32> summed(std::vector<i32> weights) {
    i32 sum = 0;  // (read_weighted has looked: an int holds it)
    for (i32& w : weights) w = sum = java_add(sum, w);
    return weights;
}
usize draw_weighted(const std::vector<i32>& sums, const Draws& draws) {
    const i32 at = draws.below(sums.empty() ? 0 : sums.back());
    if (draws.threw) return 0;
    return static_cast<usize>(std::ranges::upper_bound(sums, at) - sums.begin());  // (one of no weight is never it)
}

// ---------------------------------------------------------------------------- a number

i32 IntProvider::sample(const Draws& d) const {
    switch (kind) {
        case kConstant: return min;
        case kUniform: return d.between(min, max);
        case kBiasedToBottom: return java_add(min, d.below(d.below(java_add(java_sub(max, min), 1)) + 1));
        case kVeryBiasedToBottom: return java_add(min, d.below(d.below(d.below(java_add(java_sub(max, min), 1)) + 1) + 1));
        case kClamped: return std::min(std::max(terms.front().sample(d), min), max);
        case kWeightedList: return terms[draw_weighted(weights, d)].sample(d);
        case kClampedNormal: {  // "(int) Mth.clamp(Mth.normal(random, mean, deviation), min, max)", of floats
            const float v = mean + static_cast<float>(d.next_gaussian(d.user)) * deviation;
            const float least = static_cast<float>(min), most = static_cast<float>(max);
            return proto::java_int(static_cast<double>(v < least ? least : v > most ? most : v));  // (Math.min: a NaN stays one)
        }
        case kTrapezoid: {
            if (plateau == 0 && max == java_sub(0, min)) {
                const i32 up = d.below(java_add(max, 1)), down = d.below(java_add(max, 1));  // (in this order)
                return up - down;
            }
            const i32 range = java_sub(max, min);
            if (plateau == range) return d.between(min, max);
            const i32 start = java_sub(range, plateau) / 2, end = java_sub(range, start);
            const i32 first = java_add(min, d.between(0, end));
            return java_add(first, d.between(0, start));
        }
    }
    return 0;
}

i32 IntProvider::least() const {
    if (kind == kClamped) return std::max(min, terms.front().least());
    if (kind != kWeightedList) return min;
    i32 its = INT32_MAX;
    for (const IntProvider& t : terms) its = std::min(its, t.least());
    return its;
}
i32 IntProvider::most() const {
    if (kind == kClamped) return std::min(max, terms.front().most());
    if (kind != kWeightedList) return max;
    i32 its = INT32_MIN;
    for (const IntProvider& t : terms) its = std::max(its, t.most());
    return its;
}
bool IntProvider::drawable() const {
    const i64 range = i64{max} - min;
    switch (kind) {
        case kConstant:
        case kClampedNormal: return true;
        case kUniform:
        case kBiasedToBottom:
        case kVeryBiasedToBottom: return range < INT32_MAX;
        case kClamped:
        case kWeightedList: return std::ranges::all_of(terms, &IntProvider::drawable);
        case kTrapezoid: {
            if (range >= INT32_MAX || range - plateau >= INT32_MAX) return false;
            return plateau == range || range - (range - plateau) / 2 >= 0;
        }
    }
    return false;
}

bool read_int_provider(const Reading& r, Record& in, Record::Both at, std::string& why, IntProvider& out, u32 deep) {
    constexpr u32 kDeepest = 64;
    using P = IntProvider;
    if (deep > kDeepest) return in.no("It is nested deeper than this server reads");
    if (!r.files.may().keep(sizeof out)) return in.no("there is more of it than is kept");
    if (yyjson_is_num(at.json)) {
        out.min = out.max = Record::int_of(at.json);
        return in.good();
    }
    static constexpr std::string_view kKinds[] = {
        "minecraft:constant", "minecraft:uniform",       "minecraft:biased_to_bottom", "minecraft:very_biased_to_bottom",
        "minecraft:clamped",  "minecraft:weighted_list", "minecraft:clamped_normal",   "minecraft:trapezoid"};
    Record its(r, at.json, at.tag, why);
    const std::string type = its.id("type");
    const auto* const kind = std::find(std::begin(kKinds), std::end(kKinds), type);
    if (its.good() && kind == std::end(kKinds)) its.no("Unknown registry key in minecraft:int_provider_type: " + type);
    if (its.good()) {
        out.kind = static_cast<P::Kind>(kind - std::begin(kKinds));
        switch (out.kind) {
            case P::kConstant: out.min = out.max = its.whole("value"); break;
            case P::kWeightedList:
                out.weights = summed(read_weighted(its, "distribution", [&](Record& one, Record::Both data) {
                    read_int_provider(r, one, data, why, out.terms.emplace_back(), deep + 1);
                }));
                break;
            case P::kTrapezoid: out.min = its.whole("min"), out.max = its.whole("max"), out.plateau = its.whole("plateau"); break;
            case P::kClampedNormal: out.mean = its.number("mean"), out.deviation = its.number("deviation"); [[fallthrough]];
            default: out.min = its.whole("min_inclusive"), out.max = its.whole("max_inclusive"); break;
        }
        if (out.kind == P::kClamped) {
            if (!its.has("source")) its.no("No key source");
            if (its.good())
                read_int_provider(r, its, {its.json("source"), its.tag("source")}, why, out.terms.emplace_back(), deep + 1);
        }
        if (its.good() && out.max < out.min) its.no("Max must be at least min");
        if (its.good() && out.kind == P::kTrapezoid && out.plateau > java_sub(out.max, out.min))
            its.no("Plateau can at most be the full span");
    }
    return its.good() || in.no(why);
}
bool read_int_provider(const Reading& r, Record& in, std::string_view key, std::string& why, IntProvider& out) {
    if (!in.has(key)) return in.no("No key " + std::string(key));
    return read_int_provider(r, in, {in.json(key), in.tag(key)}, why, out);
}

}  // namespace server::packs
