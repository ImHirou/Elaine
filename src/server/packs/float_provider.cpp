// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/float_provider.hpp"

#include <algorithm>
#include <iterator>
#include <string>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"

namespace server::packs {

float FloatProvider::sample(const Draws& d) const {
    const auto next = [&] { return d.next_float(d.user); };
    switch (kind) {
        case kConstant: return v[0];
        case kUniform: return next() * (v[1] - v[0]) + v[0];  // Mth.randomBetween
        case kClampedNormal: {                                // "Math.clamp(Mth.normal(random, mean, deviation), min, max)"
            const float drawn = v[0] + static_cast<float>(d.next_gaussian(d.user)) * v[1];
            return drawn < v[2] ? v[2] : std::min(drawn, v[3]);
        }
        case kTrapezoid: {
            const float range = v[1] - v[0], start = (range - v[2]) / 2.0f, end = range - start;
            const float first = v[0] + next() * end;
            return first + next() * start;
        }
    }
    return 0.0f;
}

FloatProvider read_float_provider(Record& in, std::string_view key, float least, float most) {
    FloatProvider out;
    const Record::Both said = in.look(key);
    if (!said.json || !Record::is_record(said.json)) {
        out.v[0] = in.number(key);
    } else {
        // (CONSTANT_OR_DISPATCH_CODEC: a constant is written as its number alone.)
        if (const nbt::Tag type = said.tag.get("type"), value = said.tag.get("value");
            type.type == nbt::kString && value.numeric() && (type.str() == "constant" || type.str() == "minecraft:constant")) {
            base::ByteBuf number;
            nbt::Writer w(number);
            w.root(nbt::kFloat), w.put_float(static_cast<float>(value.as_double()));
            in.say(key, {number.data, number.len});
        }
        in.within(key, [&](Record& its) {
            static constexpr std::string_view kKinds[] = {"minecraft:constant", "minecraft:uniform", "minecraft:clamped_normal",
                                                          "minecraft:trapezoid"};
            const std::string type = its.id("type");
            const auto* const kind = std::find(std::begin(kKinds), std::end(kKinds), type);
            if (!its.good()) return;
            if (kind == std::end(kKinds)) return void(its.no("Unknown registry key in minecraft:float_provider_type: " + type));
            out.kind = static_cast<FloatProvider::Kind>(kind - std::begin(kKinds));
            float (&v)[4] = out.v;
            switch (out.kind) {
                case FloatProvider::kConstant: v[0] = its.number("value"); break;
                case FloatProvider::kUniform: v[0] = its.number("min_inclusive"), v[1] = its.number("max_exclusive"); break;
                case FloatProvider::kClampedNormal:
                    v[0] = its.number("mean"), v[1] = its.number("deviation"), v[2] = its.number("min"), v[3] = its.number("max");
                    break;
                case FloatProvider::kTrapezoid:
                    v[0] = its.number("min"), v[1] = its.number("max"), v[2] = its.number("plateau");
                    break;
            }
            if (its.good() && (out.kind == FloatProvider::kUniform ? !(v[1] > v[0]) : !(out.max() >= out.min())))
                its.no("Max must be larger than min");
            if (its.good() && out.kind == FloatProvider::kTrapezoid && !(v[2] <= v[1] - v[0]))
                its.no("Plateau can at most be the full span");
        });
    }
    if (in.good() && !(out.min() >= least)) in.no("Value provider too low (" + std::string(key) + ")");
    if (in.good() && !(out.max() <= most)) in.no("Value provider too high (" + std::string(key) + ")");
    return out;
}

}  // namespace server::packs
