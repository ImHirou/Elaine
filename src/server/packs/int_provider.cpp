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
bool NamedSet::with(const proto::Tags& tags) {
    const proto::Tags::Tag* const now = tag.empty() ? nullptr : tags.find(registry, tag);
    if (!now || std::equal(now->members.begin(), now->members.end(), members.begin(), members.end())) return false;
    of({now->members.begin(), now->members.end()});
    return true;
}

NamedSet read_set(const Reading& r, Record& in, std::string_view key, std::string_view registry) {
    NamedSet out;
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

usize draw_weighted(const std::vector<i32>& weights, const Draws& draws) {
    i64 total = 0;
    for (const i32 w : weights) total += w;
    i32 at = draws.next_int(draws.user, static_cast<i32>(total));
    for (usize i = 0; i < weights.size(); ++i)
        if ((at -= weights[i]) < 0) return i;
    return 0;
}

// ---------------------------------------------------------------------------- a number

i32 IntProvider::sample(const Draws& d) const {
    const auto drawn = [&](i32 bound) { return bound > 0 ? d.next_int(d.user, bound) : 0; };
    switch (kind) {
        case kConstant: return min;
        case kUniform: return d.between(min, max);
        case kBiasedToBottom: return java_add(min, drawn(drawn(java_add(java_sub(max, min), 1)) + 1));
        case kVeryBiasedToBottom: return java_add(min, drawn(drawn(drawn(java_add(java_sub(max, min), 1)) + 1) + 1));
        case kClamped: return std::min(std::max(terms.front().sample(d), min), max);
        case kWeightedList: return terms[draw_weighted(weights, d)].sample(d);
        case kClampedNormal: {  // "(int) Mth.clamp(Mth.normal(random, mean, deviation), min, max)", of floats
            const float v = mean + static_cast<float>(d.next_gaussian(d.user)) * deviation;
            const float least = static_cast<float>(min), most = static_cast<float>(max);
            return proto::java_int(static_cast<double>(v < least ? least : std::fmin(v, most)));
        }
        case kTrapezoid: {
            if (plateau == 0 && max == java_sub(0, min)) return drawn(java_add(max, 1)) - drawn(java_add(max, 1));
            const i32 range = java_sub(max, min);
            if (plateau == range) return d.between(min, max);
            const i32 start = java_sub(range, plateau) / 2, end = java_sub(range, start);
            const i32 first = java_add(min, d.between(0, end));
            return java_add(first, d.between(0, start));
        }
    }
    return 0;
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
                out.weights = read_weighted(its, "distribution", [&](Record& one, Record::Both data) {
                    read_int_provider(r, one, data, why, out.terms.emplace_back(), deep + 1);
                });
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
