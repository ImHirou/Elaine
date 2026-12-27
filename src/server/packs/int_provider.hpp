// SPDX-License-Identifier: GPL-3.0-or-later
// IntProvider (net.minecraft.util.valueproviders, 26.3): a number that a file says how to draw, and what else a file has that is
// drawn from - a set of a registry's entries, a list by weights. As they are written; what draws them is whoever asks.
//
// (Not ContextIntProvider, which asks a loot table's context as well: server/items/loot_context.hpp, LootNumber.)
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "proto/tags.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

// RandomSource, as far as these draw.
struct Draws {
    void* user;
    i32 (*next_int)(void* user, i32 bound);
    float (*next_float)(void* user);
    double (*next_gaussian)(void* user);

    // Mth.randomBetweenInclusive. (Of ends that are further apart than an int says vanilla ends in an exception; here it is the
    // lower one, and nothing is drawn.)
    i32 between(i32 least, i32 most) const {
        const i32 bound = java_add(java_sub(most, least), 1);
        return bound > 0 ? java_add(next_int(user, bound), least) : least;
    }
};

// HolderSet: entries by their names, or a tag's - whose members are another reload's to say (with).
struct NamedSet {
    std::string registry;      // "minecraft:block"
    std::string tag;           // in full; "": they are named one by one
    std::vector<u16> members;  // in their order, by the registry's numbers
    std::vector<u64> bits;     // ...the same, a bit each

    void of(std::vector<u16> all);
    bool has(u32 number) const { return number >> 6 < bits.size() && bits[number >> 6] >> (number & 63) & 1; }
    // What the tag holds among these; false: it is as it was - or there is none of that name any more, and it keeps what it had.
    bool with(const proto::Tags& tags);
};
// RegistryCodecs.holderSet(registry), of a field: `registry` as its folder is called.
NamedSet read_set(const Reading& r, Record& in, std::string_view key, std::string_view registry);

// WeightedList.nonEmptyCodec - or WeightedList.codec (`may_be_empty`) -, of a field: fn(the element's record, its `data`) reads
// one. What each weighs; their sum fits an int and is not nought.
template <class Fn>
std::vector<i32> read_weighted(Record& in, std::string_view key, Fn&& fn, bool may_be_empty = false) {
    std::vector<i32> weights;
    i64 total = 0;
    in.each(key, [&](Record& one) {
        const i32 weight = one.whole("weight", 0);
        if (!one.has("data")) one.no("No key data");
        if (!one.good()) return;
        total += weight;
        weights.push_back(weight);
        fn(one, Record::Both{one.json("data"), one.tag("data")});
        if (total > INT32_MAX) one.no("Sum of weights must be <= 2147483647");
    });
    if (in.good() && total == 0 && !may_be_empty) in.no("Weighted list must contain at least one entry with non-zero weight");
    return weights;
}
usize draw_weighted(const std::vector<i32>& weights, const Draws& draws);  // WeightedList.getRandomOrThrow: which

struct IntProvider {
    enum Kind : u8 {
        kConstant,
        kUniform,
        kBiasedToBottom,
        kVeryBiasedToBottom,
        kClamped,
        kWeightedList,
        kClampedNormal,
        kTrapezoid
    };
    Kind kind = kConstant;
    i32 min = 0, max = 0;  // of a constant both are it
    i32 plateau = 0;
    float mean = 0.0f, deviation = 0.0f;
    std::vector<IntProvider> terms;  // kClamped: what is clamped; kWeightedList: each
    std::vector<i32> weights;

    i32 sample(const Draws& draws) const;
};
// IntProviders.CODEC: a number, or {type: ...}. `at`: what stands there. False, and `in` has what is wrong.
bool read_int_provider(const Reading& r, Record& in, Record::Both at, std::string& why, IntProvider& out, u32 deep = 0);
bool read_int_provider(const Reading& r, Record& in, std::string_view key, std::string& why, IntProvider& out);

}  // namespace server::packs
