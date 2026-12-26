// SPDX-License-Identifier: GPL-3.0-or-later
// The steps of an upgrade: one a data fix of the jar and a type of tag it is for, in the order DataFixers.addFixers registers
// them (steps.cpp). A function is named after the fix it ports; what it is handed is a tag of the step's type as the schema
// before the fix has it, everything that lies in it already fixed.
#pragma once

#include <span>

#include "nbt/upgrade/schema.hpp"

namespace nbt::upgrade {

struct Rename {
    sv from, to;
};

struct Step;
using Run = void(Tree& t, const Step& step, Said& said);

struct Step {
    i32 key;  // DataFix.getVersionKey: run for what is older
    Ref ref;
    const char* fix;  // the class in net.minecraft.util.datafix.fixes
    Run* run;
    bool changes;  // "changesType": what it is handed is of the schema before its version, not of its own
    // Only for these: by "id", and a block state by its Name. None: for all.
    std::span<const sv> only = {};
    std::span<const Rename> names = {};  // what `rename` renames
    // It does something only where there is an entry of one of these names - in a stack's tag, else in what the step is for.
    // None: always.
    std::span<const sv> holds = {};
};

std::span<const Step> steps();

// steps_names.cpp: names, and block states
Run rename_name, rename_flat_state, rename_state, rename_entity;
Run wall_property, legacy_jigsaw_rotation, redstone_wire_connections, cauldron_rename, creaking_heart_state, test_block_mode,
    block_state_field_names;

// steps_entities.cpp
Run villager_rebuild_level_and_xp, zombie_villager_rebuild_xp, remove_golem_gossip, memory_expiry_data, entity_projectile_owner,
    potion_item_field, entity_uuid, gossip_uuid, attributes_rename_legacy, strider_gravity, villager_follow_range,
    entity_shulker_rotation, abstract_arrow_pickup, spawner_data, cat_variant, frog_variant, painting_fields,
    entity_goat_missing_state, cat_variant_rename, entity_effect_duration, entity_mob_effect_id, primed_tnt_block_state,
    fix_projectile_stored_item, horse_body_armor_item, chested_horses_inventory_zero_indexing, fix_wolf_health,
    entity_block_pos_format, tipped_arrow_potion_to_item, particle_unflattening, area_effect_cloud_potion,
    empty_item_in_villager_trade, entity_attribute_modifier_id, entity_attribute_id_prefix, boat_split, entity_salmon_size,
    tnt_minecart_fuse, entity_attribute_base_value, drop_chances_format, area_effect_cloud_duration_scale, saddle_equipment_slot,
    equipment_format, entity_fall_distance, thrown_potion_split, inline_block_pos_format, area_effect_cloud_custom_particle,
    entity_locator_bar_style, copper_golem_weather_state, villager_data_finalized, falling_block_remove_bed,
    entity_nameplate_to_name_tag;

// steps_block_entities.cpp
Run ominous_banner_block_entity_rename, furnace_recipe, block_entity_uuid, jigsaw_properties, filtered_signs,
    brushable_block_fields, sign_double_sided_text, decorated_pot_field, drop_invalid_sign_data, beacon_mob_effect_id,
    block_entity_block_pos_format, beehive_field_rename, banner_pattern_format, player_head_block_profile,
    banner_custom_name_to_override, trial_spawner_config, remove_empty_item_in_brushable_block, jukebox_ticks_since_song_started,
    ominous_banner_block_rarity, trial_spawner_config_in_registry, container_lock_predicate, invalid_block_entity_lock,
    block_entity_furnace_burn_time, pot_decorations_block_entity, signs_op_flag;

// steps_items.cpp: a stack with a tag, and what makes components of it
Run ominous_banner_rename, item_stack_uuid, item_attributes_rename_legacy, goat_horn_id, filtered_books, item_stack_spawn_egg,
    item_effect_duration, item_mob_effect_id, rename_enchantments, compass_block_pos_format, item_stack_componentization;
Tree fix_profile(const Tree& owner);  // ItemStackComponentizationFix.fixProfile

// steps_components.cpp: a stack with components, and components
Run lodestone_compass_component, item_custom_name_to_override, item_attribute_modifier_id, ominous_banner_item_rarity,
    component_attribute_id_prefix, food_to_consumable, fire_resistant_to_damage_resistant, lock_component_predicate,
    equippable_asset_rename, custom_model_data_expand, invalid_lock_component, entity_spawner_item_variant, tooltip_display,
    trident_animation, item_remove_bed, component_nameplate_to_name_tag, pot_decorations_component, swing_animation_split,
    explorer_map_item, map_color_component_removal, remove_block_transformer_component, unfilled_buried_treasure_map;
void fix_modifiers(Tree& modifiers);           // AttributeModifierIdFix.fixModifiers
bool ominous_banner_rarity(Tree& components);  // OminousBannerRarityFix.fix
Tree fix_lock(const Tree& lock);               // LockComponentPredicateFix.fixLock: no tag for a lock that is none
bool is_broken_lock(const Tree& lock);         // InvalidLockComponentFix.isBrokenLock
void unpack_pot(Tree& sherds);                 // PotDecorationsComponentUnflatteningFix.unpackList
std::string attribute_without_prefix(sv id);   // AttributeIdPrefixFix.replaceId
std::string attribute_name_tag(sv id);         // RenameNameplateToNameTagFix.rename

// steps_texts.cpp
Run unflatten_text_component, legacy_hover_event, text_component_stringified_flags, text_component_hover_and_click_event;

// ExtraDataFixUtils
void fix_block_pos(Tree& pos);                                // {X, Y, Z} -> [I; x, y, z]
void fix_inline_block_pos(Tree& t, sv x, sv y, sv z, sv to);  // three ints beside each other -> the same
sv dye_color(i32 id);                                         // dyeColorIdToName
// AbstractUUIDFix
bool uuid_of_longs(Tree& t, sv most, sv least, sv to);  // replaceUUIDLeastMost, of the names whole
bool uuid_of_pair(Tree& t, sv from, sv to);             // replaceUUIDMLTag: {M, L}
bool uuid_of_string(Tree& t, sv from, sv to);           // replaceUUIDString
// "s = asString(name); if (s) name = fix(s)"
template <class Fix>
void fix_string(Tree* t, Fix&& fix) {
    if (is_text(t)) *t = text(fix(sv(t->str())));
}
// MobEffectIdFix
void update_mob_effect_list(Tree& t, sv from, sv to, Said& said);
bool mob_effect_name(Tree& t, sv from, sv to, Said& said);
void fix_effect_durations(Tree* effects);  // EffectDurationFix.fix

}  // namespace nbt::upgrade
