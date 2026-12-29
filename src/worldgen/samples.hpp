// SPDX-License-Identifier: GPL-3.0-or-later
// IntProvider and HeightProvider, drawn from whichever source asks: a feature's (WorldgenRandom over Xoroshiro), a structure's
// start (over the legacy one), what caps a processor. Included by who draws; what they are is in the generated tables.
#pragma once

#include <algorithm>

#include "proto/entity_codec.hpp"
#include "worldgen/feature.hpp"

namespace worldgen {

// Mth.nextInt(random, min, max): nothing is drawn where there is nothing to choose.
template <class Random>
i32 next_between(Random& random, i32 min, i32 max) {
    return min >= max ? min : random.next_int(max - min + 1) + min;
}

// WeightedList.getRandomOrThrow: the entry a draw below the sum of the weights falls into.
template <class Random>
u32 weighted(const ft::Entry* entries, u32 first, u32 count, i32 total, Random& random) {
    i32 selection = random.next_int(total);
    for (u32 i = first; i < first + count; ++i) {
        selection -= entries[i].weight;
        if (selection < 0) return entries[i].value;
    }
    DCHECK(false);
    return entries[first].value;
}

template <class Random>
i32 drawn(const ft::Int& p, Random& random) {
    switch (p.op) {
        case ft::IntOp::kConstant: return p.a;
        case ft::IntOp::kUniform:  // Mth.randomBetweenInclusive
            return random.next_int(p.b - p.a + 1) + p.a;
        case ft::IntOp::kTrapezoid: {
            if (p.c == 0 && p.b == -p.a) {
                const i32 first = random.next_int(p.b + 1);
                return first - random.next_int(p.b + 1);
            }
            const i32 range = p.b - p.a;
            if (p.c == range) return random.next_int(range + 1) + p.a;
            const i32 plateau_start = (range - p.c) / 2, plateau_end = range - plateau_start;
            const i32 first = random.next_int(plateau_end + 1);
            return p.a + first + random.next_int(plateau_start + 1);
        }
        case ft::IntOp::kWeightedList:
            return drawn(ft::kInts[weighted(ft::kIntEntries.data(), static_cast<u32>(p.a), static_cast<u32>(p.b), p.c, random)],
                         random);
        case ft::IntOp::kClamped:  // Math.clamp of ints
            return std::min(std::max(drawn(ft::kInts[p.c], random), p.a), p.b);
        case ft::IntOp::kClampedNormal: {
            // Mth.normal, then Math.clamp of floats: all of it in float.
            const float value = p.fa + static_cast<float>(random.next_gaussian()) * p.fb;
            const float min = static_cast<float>(p.a), max = static_cast<float>(p.b);
            return proto::java_int(static_cast<double>(value < min ? min : std::min(value, max)));  // (a pack may name any two)
        }
        case ft::IntOp::kBiasedToBottom: {
            const i32 limit = random.next_int(p.b - p.a + 1);
            return p.a + random.next_int(limit + 1);
        }
        case ft::IntOp::kVeryBiasedToBottom: {
            const i32 outer = random.next_int(p.b - p.a + 1);
            const i32 limit = random.next_int(outer + 1);
            return p.a + random.next_int(limit + 1);
        }
    }
    return 0;
}

template <class Random>
i32 drawn(const ft::Height& p, Random& random, const settings::Preset& preset) {
    if (p.op == ft::HeightOp::kWeightedList)
        return drawn(
            ft::kHeights[weighted(ft::kHeightEntries.data(), static_cast<u32>(p.min), static_cast<u32>(p.max), p.inner, random)],
            random, preset);
    const i32 min = resolve(p.min_anchor, p.min, preset), max = resolve(p.max_anchor, p.max, preset);
    switch (p.op) {
        case ft::HeightOp::kConstant: return min;
        case ft::HeightOp::kUniform:
            if (min > max) return min;
            return random.next_int(max - min + 1) + min;
        case ft::HeightOp::kTrapezoid: {
            if (min > max) return min;
            const i32 range = max - min;
            if (p.inner >= range) return random.next_int(range + 1) + min;
            // (A plateau below nought is a trapeze that is wider below, as long as it is not below the range: then vanilla draws
            // from a range without an end, and throws.)
            const i64 plateau_start = (i64{range} - p.inner) / 2, plateau_end = range - plateau_start;
            if (plateau_end < 0) return min;
            const i32 first = random.next_int(static_cast<i32>(plateau_end) + 1);
            return min + first + random.next_int(static_cast<i32>(plateau_start) + 1);
        }
        case ft::HeightOp::kBiasedToBottom: {
            if (i64{max} - min - p.inner + 1 <= 0) return min;
            const i32 limit = random.next_int(max - min - p.inner + 1);
            return random.next_int(limit + p.inner) + min;
        }
        case ft::HeightOp::kVeryBiasedToBottom: {
            if (i64{max} - min - p.inner + 1 <= 0) return min;
            const i32 upper = next_between(random, min + p.inner, max);
            const i32 biased = next_between(random, min, upper - 1);
            return next_between(random, min, biased - 1 + p.inner);
        }
        case ft::HeightOp::kWeightedList: break;
    }
    return 0;
}

}  // namespace worldgen
