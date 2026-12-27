// SPDX-License-Identifier: GPL-3.0-or-later
// What a game makes of the attributes of a place (Level.environmentAttributes): which questions go to what data packs say of them
// - server/packs/environment.hpp -, and what a bed says there. (docs/conventions/time.md, "The attributes of a place".)
#include <algorithm>

#include "proto/tags.hpp"
#include "server/game.hpp"
#include "server/packs/environment.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_BLOCK_INFO_HPP

namespace server {

using proto::BlockPos;

namespace {

// One whose value is that of a block's own biome, and not that of the cell of four it is in (isFullResolutionBiomes) - of all
// there are the one that no question here is about.
constexpr u32 kFullResolution = of_place::kGameplayNaturalMobSpawns;

}  // namespace

packs::Surroundings& Game::surroundings() {
    if (!surroundings_) {
        if (!environment_) environment_ = packs::environment_of_the_jar();
        surroundings_ = std::make_unique<packs::Surroundings>(
            environment_, dim_.type,
            packs::Surroundings::Level{clocks_, has_weather_ ? &rain_level_ : nullptr, has_weather_ ? &thunder_level_ : nullptr},
            timelines_beside_);
        if (environment_->beyond_the_rows || !timelines_beside_.empty()) places_ = surroundings_.get();
    }
    return *surroundings_;
}

void Game::run_timelines(std::span<const u32> more) {
    timelines_beside_.assign(more.begin(), more.end());
    surroundings_.reset(), places_ = nullptr;
    if (!more.empty() || (environment_ && environment_->beyond_the_rows)) surroundings();
    update_sky_brightness();
}

void Game::attributes_changed() {
    if (UNLIKELY(surroundings_ != nullptr)) surroundings_->next_tick();
}

i32 Game::says(u32 attribute, BlockPos pos) const {
    DCHECK(places_ && attribute != kFullResolution);
    return places_->whole(attribute, places_->by_biome(attribute) ? noise_biome_at(pos.x, pos.y, pos.z) : ~0u);
}
float Game::says_number(u32 attribute, BlockPos pos) const {
    DCHECK(places_);
    return places_->number(attribute, places_->by_biome(attribute) ? noise_biome_at(pos.x, pos.y, pos.z) : ~0u);
}

bool Game::water_evaporates(BlockPos pos) const {
    if (UNLIKELY(places_ != nullptr)) return says(of_place::kGameplayWaterEvaporates, pos) != 0;
    return dim_type_.water_evaporates;
}
bool Game::anchor_works(BlockPos pos) const {  // RespawnAnchorBlock.canSetSpawn
    if (UNLIKELY(places_ != nullptr)) return says(of_place::kGameplayRespawnAnchorWorks, pos) != 0;
    return dim_type_.anchors_work;
}
bool Game::lava_is_fast_here() const {
    return places_->flag(of_place::kGameplayFastLava);
}  // (of a dimension: getDimensionValue)

// "blockState.is(level.dimensionType().infiniburn())", of a set that is none of the three that the tables know.
bool Game::burns_for_ever(world::BlockState state) const {
    const packs::NamedSet& set = environment_->types[dim_.type].infiniburn;
    const u32 block = world::block_of(state);
    if (set.tag.empty()) return set.has(block);
    const proto::Tags::Tag* const tag = proto::tags().find(set.registry, set.tag, proto::Tags::Use::kAsked);
    return tag && std::ranges::find(tag->members, block) != tag->members.end();
}

// Entity.isInClouds: "level.environmentAttributes().getValue(CLOUD_COLOR, position()).w() != 0", and where they begin.
bool Game::clouds_at(BlockPos pos, float& bottom) const {
    const u32 biome = places_->by_biome(of_place::kVisualCloudColor) || places_->by_biome(of_place::kVisualCloudHeight)
                          ? noise_biome_at(pos.x, pos.y, pos.z)
                          : ~0u;
    if (places_->value(of_place::kVisualCloudColor, biome).colour[3] == 0.0f) return false;
    bottom = places_->number(of_place::kVisualCloudHeight, biome);
    return true;
}

// AbstractBedBlock.getBedRule: the value, where the bed stands, of the environment attribute its class names. (Of the jar's no
// biome and no timeline says anything of it: mcgen looks.)
u32 Game::bed_rule(const world::BlockInfo& info, BlockPos pos) const {
    const bool straw = (info.alt[0] & proto::gen::bed_rule::kStraw) != 0;
    if (UNLIKELY(places_ != nullptr))
        return static_cast<u32>(says(straw ? of_place::kGameplayStrawBedRule : of_place::kGameplayBedRule, pos));
    return dim_type_.bed_rules[straw];
}
// BedRule.errorMessage, of a rule that has one.
text::Text Game::bed_message(const world::BlockInfo& info, BlockPos pos) const {
    if (UNLIKELY(places_ != nullptr)) {
        const u32 of = info.alt[0] & proto::gen::bed_rule::kStraw ? of_place::kGameplayStrawBedRule : of_place::kGameplayBedRule;
        const packs::AttributeValue rule = places_->value(of, places_->by_biome(of) ? noise_biome_at(pos.x, pos.y, pos.z) : ~0u);
        if (rule.thing) return text::Text::encoded(rule.thing->said);
    }
    return text::Text::translatable("block.minecraft.bed.no_sleep");
}

}  // namespace server
