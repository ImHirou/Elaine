// SPDX-License-Identifier: GPL-3.0-or-later
// Who goes into a bucket, as pure facts (entity/bucketed.hpp).
#include <gtest/gtest.h>

#include "entity/bucketed.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

namespace {

namespace et = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;

TEST(Bucketed, TheSevenAndNobodyElse) {
    u32 n = 0;
    for (u32 type = 0; type < et::kCount; ++type) n += entity::bucketed_of(type).is_one;
    EXPECT_EQ(n, 7u);
    for (const auto& row : proto::gen::mob_bucket::kRows) EXPECT_TRUE(entity::bucketed_of(row.type).is_one) << row.item;
    EXPECT_FALSE(entity::bucketed_of(et::kPig).is_one);
    EXPECT_EQ(entity::bucketed_of(et::kTadpole).from_bucket, entity::kNoData);  // "fromBucket() { return true; }"
    EXPECT_EQ(entity::bucketed_of(et::kAxolotl).figure, ed::axolotl::kVariant);
    EXPECT_EQ(entity::bucketed_of(et::kSalmon).standard, 1);  // Salmon.Variant.DEFAULT is MEDIUM
}

TEST(Bucketed, OnlyASulfurCubesBucketHoldsNoWater) {
    for (const auto& row : proto::gen::mob_bucket::kRows) EXPECT_EQ(row.water, row.type != et::kSulfurCube) << row.item;
}

TEST(Bucketed, HowLargeASalmonAndAPufferfishAre) {
    EXPECT_EQ(entity::body_scale(et::kSalmon, 0), 0.5f);
    EXPECT_EQ(entity::body_scale(et::kSalmon, 1), 1.0f);
    EXPECT_EQ(entity::body_scale(et::kSalmon, 2), 1.5f);
    EXPECT_EQ(entity::body_scale(et::kPufferfish, 0), 0.5f);
    EXPECT_EQ(entity::body_scale(et::kPufferfish, 1), 0.7f);
    EXPECT_EQ(entity::body_scale(et::kPufferfish, 2), 1.0f);
    EXPECT_EQ(entity::body_scale(et::kPufferfish, -3), 1.0f);  // (getScale: "default -> 1.0f")
    EXPECT_EQ(entity::body_scale(et::kCod, 2), 1.0f);
}

TEST(Bucketed, ATropicalFishInOneInt) {
    // packVariant: "pattern.getPackedId() & 65535 | (baseColor.getId() & 255) << 16 | (patternColor.getId() & 255) << 24";
    // BETTY is the fifth of the large ones: 1 | 4 << 8.
    EXPECT_EQ(entity::pack_tropical_fish(1025, 14, 0), 1025 | 14 << 16);
    EXPECT_EQ(static_cast<u32>(entity::pack_tropical_fish(0, 15, 15)), 0x0F0F0000u);
    EXPECT_EQ(entity::real_tropical_fish(1025 | 14 << 16), 1025 | 14 << 16);
    EXPECT_EQ(entity::real_tropical_fish(7), 0);                                   // no such pattern: KOB
    EXPECT_EQ(entity::real_tropical_fish(static_cast<i32>(0xFFFF0101u)), 0x0101);  // no such colours: white
    for (const auto& p : proto::gen::variant::kTropicalFishPattern) EXPECT_EQ(entity::real_tropical_fish(p.id), p.id);
}

TEST(Bucketed, WhichTropicalFishIsDrawn) {
    // Nine in ten are one of the 22 common ones: the fifth of them is a blue sunstreak with grey stripes.
    u32 asked = 0;
    bool is_common = false;
    const i32 common = entity::tropical_fish_drawn([] { return 0.89f; }, [&](u32 bound) { return asked = bound, 4u; }, is_common);
    EXPECT_EQ(asked, 22u);
    EXPECT_TRUE(is_common);
    EXPECT_EQ(common, entity::pack_tropical_fish(256, 11, 7));
    // ...the others whatever there is: a pattern, a colour, a colour.
    u32 bounds[3] = {}, n = 0;
    const i32 any =
        entity::tropical_fish_drawn([] { return 0.91f; }, [&](u32 bound) { return bounds[n++] = bound, bound - 1; }, is_common);
    EXPECT_FALSE(is_common);
    EXPECT_EQ(n, 3u);
    EXPECT_EQ(bounds[0], 12u);
    EXPECT_EQ(bounds[1], 16u);
    EXPECT_EQ(bounds[2], 16u);
    EXPECT_EQ(any, entity::pack_tropical_fish(1281, 15, 15));  // CLAYFISH, the last of the enum
    for (const entity::TropicalFish& fish : entity::kCommonTropicalFish) {
        EXPECT_LT(fish.pattern, 12);
        EXPECT_LT(fish.base, 16);
        EXPECT_LT(fish.colour, 16);
    }
}

TEST(Bucketed, WhichSalmonIsDrawn) {
    // WeightedList: small 30, medium 50, large 15.
    EXPECT_EQ(entity::salmon_drawn(0), 0);
    EXPECT_EQ(entity::salmon_drawn(29), 0);
    EXPECT_EQ(entity::salmon_drawn(30), 1);
    EXPECT_EQ(entity::salmon_drawn(79), 1);
    EXPECT_EQ(entity::salmon_drawn(80), 2);
    EXPECT_EQ(entity::salmon_drawn(94), 2);
}

}  // namespace
