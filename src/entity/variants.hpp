// SPDX-License-Identifier: GPL-3.0-or-later
// What a farm animal, a frog, a cat or a zombie nautilus is one of - a cow's, a pig's, a chicken's and a cat's variant and
// sound variant, a mooshroom's colour, a frog's variant - to the wire and to a tag: which synchronized value carries it
// (Cow.DATA_VARIANT_ID ...), by which serializer, under which names, and which one an entity is made as. Kept with an entity as
// its id and one (entity::Cold::variant, sound; 0: what its kind is made as), so that an entity nothing was said of needs nothing
// kept.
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
    u8 registry = kNoRegistry, sound_registry = kNoRegistry;            // proto::reg::registries: whose the names are
    static constexpr u8 kNoRegistry = 0xFF;

    // VariantUtils.getDefaultOrAny, in cold's numbers: nought, for what a new one is needs no saying - but where a data pack's
    // filter has taken that one away it is the first there is, and is said. (A client is told of what a filter took all the
    // same, and makes one as that: docs/conventions/data-packs.md, "Numbers".)
    u8 made_as() const { return first_if_gone(registry, standard); }
    u8 sounds_as() const { return first_if_gone(sound_registry, sound_standard); }

  private:
    static u8 first_if_gone(u8 of, u8 standard) {
        if (of == kNoRegistry || LIKELY(proto::reg::has(proto::reg::registries[of], standard))) return 0;
        return static_cast<u8>(proto::reg::drawn(proto::reg::registries[of], 0) + 1);
    }
};
static_assert(proto::reg::kRegistries < Variants::kNoRegistry);

// MushroomCow.Variant, by id: what its tag says ("Type").
inline constexpr std::string_view kMooshroomNames[2] = {"red", "brown"};
inline constexpr u8 kMooshroomRed = 0, kMooshroomBrown = 1;

inline Variants variants_of(u32 type) {
    namespace ed = proto::gen::entity_data;
    namespace et = proto::gen::entity_type;
    namespace reg = proto::reg;
    switch (type) {
        case et::kCow:
            return {ed::cow::kVariant,
                    ed::serializer::kCowVariant,
                    reg::cow_variant::kTemperate,
                    ed::cow::kSoundVariant,
                    ed::serializer::kCowSoundVariant,
                    reg::cow_sound_variant::kClassic,
                    reg::cow_variant::names(),
                    reg::cow_sound_variant::names(),
                    reg::cow_variant::kRegistry,
                    reg::cow_sound_variant::kRegistry};
        case et::kPig:
            return {ed::pig::kVariant,
                    ed::serializer::kPigVariant,
                    reg::pig_variant::kTemperate,
                    ed::pig::kSoundVariant,
                    ed::serializer::kPigSoundVariant,
                    reg::pig_sound_variant::kClassic,
                    reg::pig_variant::names(),
                    reg::pig_sound_variant::names(),
                    reg::pig_variant::kRegistry,
                    reg::pig_sound_variant::kRegistry};
        case et::kChicken:
            return {ed::chicken::kVariant,
                    ed::serializer::kChickenVariant,
                    reg::chicken_variant::kTemperate,
                    ed::chicken::kSoundVariant,
                    ed::serializer::kChickenSoundVariant,
                    reg::chicken_sound_variant::kClassic,
                    reg::chicken_variant::names(),
                    reg::chicken_sound_variant::names(),
                    reg::chicken_variant::kRegistry,
                    reg::chicken_sound_variant::kRegistry};
        case et::kMooshroom:  // (an int, by MushroomCow.Variant's id: RED is what one is made as)
            return {ed::mushroom_cow::kType, ed::serializer::kInt, kMooshroomRed, kNoData, 0, 0, kMooshroomNames, {}};
        case et::kFrog:
            return {ed::frog::kVariant,
                    ed::serializer::kFrogVariant,
                    reg::frog_variant::kTemperate,
                    kNoData,
                    0,
                    0,
                    reg::frog_variant::names(),
                    {},
                    reg::frog_variant::kRegistry};
        case et::kCat:
            return {ed::cat::kVariant,
                    ed::serializer::kCatVariant,
                    reg::cat_variant::kBlack,
                    ed::cat::kSoundVariant,
                    ed::serializer::kCatSoundVariant,
                    reg::cat_sound_variant::kClassic,
                    reg::cat_variant::names(),
                    reg::cat_sound_variant::names(),
                    reg::cat_variant::kRegistry,
                    reg::cat_sound_variant::kRegistry};
        case et::kWolf:
            return {ed::wolf::kVariant,
                    ed::serializer::kWolfVariant,
                    reg::wolf_variant::kPale,
                    ed::wolf::kSoundVariant,
                    ed::serializer::kWolfSoundVariant,
                    reg::wolf_sound_variant::kClassic,
                    reg::wolf_variant::names(),
                    reg::wolf_sound_variant::names(),
                    reg::wolf_variant::kRegistry,
                    reg::wolf_sound_variant::kRegistry};
        case et::kZombieNautilus:
            return {ed::zombie_nautilus::kVariant,
                    ed::serializer::kZombieNautilusVariant,
                    reg::zombie_nautilus_variant::kTemperate,
                    kNoData,
                    0,
                    0,
                    reg::zombie_nautilus_variant::names(),
                    {},
                    reg::zombie_nautilus_variant::kRegistry};
        default: return {};
    }
}

// The accessor of what a villager and a zombie villager are (DATA_VILLAGER_DATA of either class); kNoData for anybody else.
constexpr u8 villager_data_of(u32 type) {
    namespace ed = proto::gen::entity_data;
    namespace et = proto::gen::entity_type;
    if (type == et::kVillager) return ed::villager::kVillagerData;
    return type == et::kZombieVillager ? static_cast<u8>(ed::zombie_villager::kVillagerData) : kNoData;
}

// SheepColorSpawnRules.getSheepColor, a DyeColor's id: by the climate the biome is of (gen::mobs: temperate, warm, cold) -
// four colours in eighteen of a hundred, and else the common one of the climate, but pink one time in five hundred (two
// draws of a WeightedList: nextInt of its weights). `next_int(bound)` draws: a level's random, or a chunk's in the making.
template <class NextInt>
u8 sheep_color(u32 climate, NextInt&& next_int) {
    constexpr u8 kWhite = 0, kPink = 6, kGray = 7, kLightGray = 8, kBrown = 12, kBlack = 15;
    struct Colors {
        u8 rare[4];  // weights 5, 5, 5, 3
        u8 common;   // 82 - of which pink is one part in five hundred
    };
    static constexpr Colors kColors[3] = {
        /* temperate */ {{kBlack, kGray, kLightGray, kBrown}, kWhite},
        /* warm */ {{kGray, kLightGray, kWhite, kBlack}, kBrown},
        /* cold */ {{kLightGray, kGray, kWhite, kBrown}, kBlack},
    };
    const Colors& c = kColors[climate];
    const i32 drawn = next_int(100);
    if (drawn < 5) return c.rare[0];
    if (drawn < 10) return c.rare[1];
    if (drawn < 15) return c.rare[2];
    if (drawn < 18) return c.rare[3];
    return next_int(500) < 499 ? c.common : kPink;
}

}  // namespace entity
