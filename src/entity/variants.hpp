// SPDX-License-Identifier: GPL-3.0-or-later
// What a farm animal or a frog is one of - a cow's, a pig's and a chicken's variant and sound variant, a mooshroom's
// colour, a frog's variant - to the wire and to a tag: which synchronized value carries it (Cow.DATA_VARIANT_ID ...), by
// which serializer, under which names, and which one an entity is made as. Kept with an entity as its id
// and one (entity::Cold::variant, sound; 0: what its kind is made as), so that an entity nothing was said
// of needs nothing kept.
#pragma once

#include <span>
#include <string_view>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace entity {

inline constexpr u8 kNoData = 0xFF;
struct Variants {
    u8 data = kNoData, serializer = 0, standard = 0;                    // DATA_VARIANT_ID, of what, and what a new one is
    u8 sound_data = kNoData, sound_serializer = 0, sound_standard = 0;  // DATA_SOUND_VARIANT_ID
    std::span<const std::string_view> names, sound_names;               // by id: what a tag says ("variant", "sound_variant")
};

// MushroomCow.Variant, by id: what its tag says ("Type").
inline constexpr std::string_view kMooshroomNames[2] = {"red", "brown"};
inline constexpr u8 kMooshroomRed = 0, kMooshroomBrown = 1;

constexpr Variants variants_of(u32 type) {
    namespace ed = proto::gen::entity_data;
    namespace et = proto::gen::entity_type;
    namespace reg = proto::reg;
    switch (type) {
        case et::kCow:
            return {ed::cow::kVariant,        ed::serializer::kCowVariant,      reg::cow_variant::kTemperate,
                    ed::cow::kSoundVariant,   ed::serializer::kCowSoundVariant, reg::cow_sound_variant::kClassic,
                    reg::cow_variant::kNames, reg::cow_sound_variant::kNames};
        case et::kPig:
            return {ed::pig::kVariant,        ed::serializer::kPigVariant,      reg::pig_variant::kTemperate,
                    ed::pig::kSoundVariant,   ed::serializer::kPigSoundVariant, reg::pig_sound_variant::kClassic,
                    reg::pig_variant::kNames, reg::pig_sound_variant::kNames};
        case et::kChicken:
            return {ed::chicken::kVariant,        ed::serializer::kChickenVariant,      reg::chicken_variant::kTemperate,
                    ed::chicken::kSoundVariant,   ed::serializer::kChickenSoundVariant, reg::chicken_sound_variant::kClassic,
                    reg::chicken_variant::kNames, reg::chicken_sound_variant::kNames};
        case et::kMooshroom:  // (an int, by MushroomCow.Variant's id: RED is what one is made as)
            return {ed::mushroom_cow::kType, ed::serializer::kInt, kMooshroomRed, kNoData, 0, 0, kMooshroomNames, {}};
        case et::kFrog:
            return {ed::frog::kVariant,
                    ed::serializer::kFrogVariant,
                    reg::frog_variant::kTemperate,
                    kNoData,
                    0,
                    0,
                    reg::frog_variant::kNames,
                    {}};
        default: return {};
    }
}

}  // namespace entity
