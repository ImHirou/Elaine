// SPDX-License-Identifier: GPL-3.0-or-later
// FloatProvider (net.minecraft.util.valueproviders, 26.3): a number with a fraction that a file says how to draw. Read by its
// codec, drawn by whoever asks. (Not ContextFloatProvider, which asks a loot table's context as well: LootNumber.)
#pragma once

#include <string_view>

#include "base/types.hpp"
#include "server/packs/int_provider.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

struct FloatProvider {
    enum Kind : u8 { kConstant, kUniform, kClampedNormal, kTrapezoid };
    Kind kind = kConstant;
    // kConstant: it. kUniform: min_inclusive, max_exclusive. kClampedNormal: mean, deviation, min, max. kTrapezoid: min, max,
    // plateau.
    float v[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    float min() const { return v[kind == kClampedNormal ? 2 : 0]; }
    float max() const { return v[kind == kConstant ? 0 : kind == kClampedNormal ? 3 : 1]; }
    float sample(const Draws& draws) const;
};

// FloatProviders.codec(least, most), of a field: a number, or {type: ...}; what it may come to lies between the two.
FloatProvider read_float_provider(Record& in, std::string_view key, float least = -kMostFloat, float most = kMostFloat);
// ...optionalFieldOf(key, ConstantFloat.ZERO)
inline FloatProvider read_float_provider_or_nought(Record& in, std::string_view key) {
    return in.has(key) ? read_float_provider(in, key) : FloatProvider{};
}

}  // namespace server::packs
