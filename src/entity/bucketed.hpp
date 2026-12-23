// SPDX-License-Identifier: GPL-3.0-or-later
// Who goes into a bucket (Bucketable, 26.3: a cod, a salmon, a tropical fish, a pufferfish, a tadpole, an axolotl, a sulfur
// cube), as pure facts: what each shows of itself as one int beside what every mob shows, how large that makes it, what a new one
// is. Kept with an entity as how far it is from what its kind is made as (entity::Cold::figure), so that nothing is kept of one
// that is that.
#pragma once

#include <iterator>
#include <string_view>

#include "base/types.hpp"
#include "entity/variants.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

namespace entity {

struct Bucketed {
    bool is_one = false;
    u8 figure = kNoData;       // the accessor of the int its class shows, or none
    i32 standard = 0;          // what that is of one that is just made
    u8 from_bucket = kNoData;  // FROM_BUCKET; none of a tadpole, which always is ("fromBucket() { return true; }")
};
constexpr Bucketed bucketed_of(u32 type) {
    namespace ed = proto::gen::entity_data;
    namespace et = proto::gen::entity_type;
    switch (type) {
        case et::kCod: return {true, kNoData, 0, ed::abstract_fish::kFromBucket};
        case et::kSalmon: return {true, ed::salmon::kType, 1, ed::abstract_fish::kFromBucket};  // Salmon.Variant.DEFAULT: MEDIUM
        case et::kTropicalFish: return {true, ed::tropical_fish::kIdTypeVariant, 0, ed::abstract_fish::kFromBucket};
        case et::kPufferfish: return {true, ed::pufferfish::kPuffState, 0, ed::abstract_fish::kFromBucket};
        case et::kTadpole: return {true, kNoData, 0, kNoData};  // (its figure is its age, which is shown to nobody)
        case et::kAxolotl: return {true, ed::axolotl::kVariant, 0, ed::axolotl::kFromBucket};
        case et::kSulfurCube: return {true, kNoData, 0, ed::sulfur_cube::kFromBucket};
        default: return {};
    }
}

// Salmon.Variant.boundingBoxScale, Pufferfish.getScale(puffState): what a figure makes of the size of its type.
constexpr float body_scale(u32 type, i32 figure) {
    namespace et = proto::gen::entity_type;
    if (type == et::kSalmon) return figure <= 0 ? 0.5f : figure == 1 ? 1.0f : 1.5f;  // (byId: CLAMP)
    if (type == et::kPufferfish) return figure == 0 ? 0.5f : figure == 1 ? 0.7f : 1.0f;
    return 1.0f;
}

inline constexpr std::string_view kSalmonNames[3] = {"small", "medium", "large"};  // Salmon.Variant, by id

// TropicalFish.packVariant: the pattern's packed id, the colour of the body (a DyeColor's id), that of the pattern.
constexpr i32 pack_tropical_fish(u32 pattern, u32 base, u32 colour) {
    return static_cast<i32>((pattern & 0xFFFF) | ((base & 0xFF) << 16) | ((colour & 0xFF) << 24));
}
// "new TropicalFish.Variant(packedId).getPackedId()": of any int one that is a fish - a pattern there is none of is KOB
// (ByIdMap.sparse), a colour that is none of the sixteen white (continuous, ZERO).
constexpr i32 real_tropical_fish(i32 packed) {
    const u32 v = static_cast<u32>(packed), base = (v >> 16) & 0xFF, colour = v >> 24;
    u32 pattern = 0;
    for (const proto::gen::variant::Named& p : proto::gen::variant::kTropicalFishPattern)
        if (p.id == (v & 0xFFFF)) pattern = p.id;
    return pack_tropical_fish(pattern, base < 16 ? base : 0, colour < 16 ? colour : 0);
}

// TropicalFish.COMMON_VARIANTS: the pattern by its place in the enum, and the two DyeColors.
struct TropicalFish {
    u8 pattern, base, colour;
};
inline constexpr TropicalFish kCommonTropicalFish[22] = {
    /* STRIPEY orange gray */ {7, 1, 7},    /* FLOPPER gray gray */ {6, 7, 7},
    /* FLOPPER gray blue */ {6, 7, 11},
    /* CLAYFISH white gray */ {11, 0, 7},   /* SUNSTREAK blue gray */ {1, 11, 7},
    /* KOB orange white */ {0, 1, 0},
    /* SPOTTY pink light blue */ {5, 6, 3}, /* BLOCKFISH purple yellow */ {9, 10, 4},
    /* CLAYFISH white red */ {11, 0, 14},
    /* SPOTTY white yellow */ {5, 0, 4},    /* GLITTER white gray */ {8, 0, 7},
    /* CLAYFISH white orange */ {11, 0, 1},
    /* DASHER cyan pink */ {3, 9, 6},       /* BRINELY lime light blue */ {4, 5, 3},
    /* BETTY red white */ {10, 14, 0},
    /* SNOOPER gray red */ {2, 7, 14},      /* BLOCKFISH red white */ {9, 14, 0},
    /* FLOPPER white yellow */ {6, 0, 4},
    /* KOB red white */ {0, 14, 0},         /* SUNSTREAK gray white */ {1, 7, 0},
    /* DASHER cyan yellow */ {3, 9, 4},
    /* FLOPPER yellow yellow */ {6, 4, 4},
};

// TropicalFish.finalizeSpawn, of one that no school brings along: nine times in ten one of the `common` ones, else any there may
// be.
template <class NextFloat, class NextInt>
i32 tropical_fish_drawn(NextFloat&& next_float, NextInt&& next_int, bool& common) {
    TropicalFish fish;
    common = static_cast<double>(next_float()) < 0.9;
    if (common) {
        fish = kCommonTropicalFish[next_int(static_cast<u32>(std::size(kCommonTropicalFish)))];
    } else {
        fish.pattern = static_cast<u8>(next_int(static_cast<u32>(std::size(proto::gen::variant::kTropicalFishPattern))));
        fish.base = static_cast<u8>(next_int(16));
        fish.colour = static_cast<u8>(next_int(16));
    }
    return pack_tropical_fish(proto::gen::variant::kTropicalFishPattern[fish.pattern].id, fish.base, fish.colour);
}

// Salmon.finalizeSpawn: a WeightedList of small 30, medium 50, large 15; `drawn` of the 95.
constexpr i32 salmon_drawn(u32 drawn) { return drawn < 30 ? 0 : drawn < 80 ? 1 : 2; }

}  // namespace entity
