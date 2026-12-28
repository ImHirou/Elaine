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

// The chain over one tag, and over a template (upgrade.hpp), with the work both may cost. False: there was not enough of it, and
// the tag is neither what it was nor what it should be.
bool bring_up(Ref ref, Tree& t, i32 from, Said& said, Work& work);
bool structure_within(Tag root, i32 from, base::ByteBuf& out, Said& said, Work& work);

// steps_names.cpp: names, and block states
void rename_name(Tree& t, const Step& step, Said& said);
void rename_flat_state(Tree& t, const Step& step, Said& said);
void rename_state(Tree& t, const Step& step, Said& said);
void rename_entity(Tree& t, const Step& step, Said& said);
void wall_property(Tree& t, const Step& step, Said& said);
void legacy_jigsaw_rotation(Tree& t, const Step& step, Said& said);
void redstone_wire_connections(Tree& t, const Step& step, Said& said);
void cauldron_rename(Tree& t, const Step& step, Said& said);
void creaking_heart_state(Tree& t, const Step& step, Said& said);
void test_block_mode(Tree& t, const Step& step, Said& said);
void block_state_field_names(Tree& t, const Step& step, Said& said);

// steps_entities.cpp
void villager_rebuild_level_and_xp(Tree& t, const Step& step, Said& said);
void zombie_villager_rebuild_xp(Tree& t, const Step& step, Said& said);
void remove_golem_gossip(Tree& t, const Step& step, Said& said);
void memory_expiry_data(Tree& t, const Step& step, Said& said);
void entity_projectile_owner(Tree& t, const Step& step, Said& said);
void potion_item_field(Tree& t, const Step& step, Said& said);
void entity_uuid(Tree& t, const Step& step, Said& said);
void gossip_uuid(Tree& t, const Step& step, Said& said);
void attributes_rename_legacy(Tree& t, const Step& step, Said& said);
void strider_gravity(Tree& t, const Step& step, Said& said);
void villager_follow_range(Tree& t, const Step& step, Said& said);
void entity_shulker_rotation(Tree& t, const Step& step, Said& said);
void abstract_arrow_pickup(Tree& t, const Step& step, Said& said);
void spawner_data(Tree& t, const Step& step, Said& said);
void cat_variant(Tree& t, const Step& step, Said& said);
void frog_variant(Tree& t, const Step& step, Said& said);
void painting_fields(Tree& t, const Step& step, Said& said);
void entity_goat_missing_state(Tree& t, const Step& step, Said& said);
void cat_variant_rename(Tree& t, const Step& step, Said& said);
void entity_effect_duration(Tree& t, const Step& step, Said& said);
void entity_mob_effect_id(Tree& t, const Step& step, Said& said);
void primed_tnt_block_state(Tree& t, const Step& step, Said& said);
void fix_projectile_stored_item(Tree& t, const Step& step, Said& said);
void horse_body_armor_item(Tree& t, const Step& step, Said& said);
void chested_horses_inventory_zero_indexing(Tree& t, const Step& step, Said& said);
void fix_wolf_health(Tree& t, const Step& step, Said& said);
void entity_block_pos_format(Tree& t, const Step& step, Said& said);
void tipped_arrow_potion_to_item(Tree& t, const Step& step, Said& said);
void particle_unflattening(Tree& t, const Step& step, Said& said);
void area_effect_cloud_potion(Tree& t, const Step& step, Said& said);
void empty_item_in_villager_trade(Tree& t, const Step& step, Said& said);
void entity_attribute_modifier_id(Tree& t, const Step& step, Said& said);
void entity_attribute_id_prefix(Tree& t, const Step& step, Said& said);
void boat_split(Tree& t, const Step& step, Said& said);
void entity_salmon_size(Tree& t, const Step& step, Said& said);
void tnt_minecart_fuse(Tree& t, const Step& step, Said& said);
void entity_attribute_base_value(Tree& t, const Step& step, Said& said);
void drop_chances_format(Tree& t, const Step& step, Said& said);
void area_effect_cloud_duration_scale(Tree& t, const Step& step, Said& said);
void saddle_equipment_slot(Tree& t, const Step& step, Said& said);
void equipment_format(Tree& t, const Step& step, Said& said);
void entity_fall_distance(Tree& t, const Step& step, Said& said);
void thrown_potion_split(Tree& t, const Step& step, Said& said);
void inline_block_pos_format(Tree& t, const Step& step, Said& said);
void area_effect_cloud_custom_particle(Tree& t, const Step& step, Said& said);
void entity_locator_bar_style(Tree& t, const Step& step, Said& said);
void copper_golem_weather_state(Tree& t, const Step& step, Said& said);
void villager_data_finalized(Tree& t, const Step& step, Said& said);
void falling_block_remove_bed(Tree& t, const Step& step, Said& said);
void entity_nameplate_to_name_tag(Tree& t, const Step& step, Said& said);

// steps_block_entities.cpp
void ominous_banner_block_entity_rename(Tree& t, const Step& step, Said& said);
void furnace_recipe(Tree& t, const Step& step, Said& said);
void block_entity_uuid(Tree& t, const Step& step, Said& said);
void jigsaw_properties(Tree& t, const Step& step, Said& said);
void filtered_signs(Tree& t, const Step& step, Said& said);
void brushable_block_fields(Tree& t, const Step& step, Said& said);
void sign_double_sided_text(Tree& t, const Step& step, Said& said);
void decorated_pot_field(Tree& t, const Step& step, Said& said);
void drop_invalid_sign_data(Tree& t, const Step& step, Said& said);
void beacon_mob_effect_id(Tree& t, const Step& step, Said& said);
void block_entity_block_pos_format(Tree& t, const Step& step, Said& said);
void beehive_field_rename(Tree& t, const Step& step, Said& said);
void banner_pattern_format(Tree& t, const Step& step, Said& said);
void player_head_block_profile(Tree& t, const Step& step, Said& said);
void banner_custom_name_to_override(Tree& t, const Step& step, Said& said);
void trial_spawner_config(Tree& t, const Step& step, Said& said);
void remove_empty_item_in_brushable_block(Tree& t, const Step& step, Said& said);
void jukebox_ticks_since_song_started(Tree& t, const Step& step, Said& said);
void ominous_banner_block_rarity(Tree& t, const Step& step, Said& said);
void trial_spawner_config_in_registry(Tree& t, const Step& step, Said& said);
void container_lock_predicate(Tree& t, const Step& step, Said& said);
void invalid_block_entity_lock(Tree& t, const Step& step, Said& said);
void block_entity_furnace_burn_time(Tree& t, const Step& step, Said& said);
void pot_decorations_block_entity(Tree& t, const Step& step, Said& said);
void signs_op_flag(Tree& t, const Step& step, Said& said);

// steps_items.cpp: a stack with a tag, and what makes components of it
void ominous_banner_rename(Tree& t, const Step& step, Said& said);
void item_stack_uuid(Tree& t, const Step& step, Said& said);
void item_attributes_rename_legacy(Tree& t, const Step& step, Said& said);
void goat_horn_id(Tree& t, const Step& step, Said& said);
void filtered_books(Tree& t, const Step& step, Said& said);
void item_stack_spawn_egg(Tree& t, const Step& step, Said& said);
void item_effect_duration(Tree& t, const Step& step, Said& said);
void item_mob_effect_id(Tree& t, const Step& step, Said& said);
void rename_enchantments(Tree& t, const Step& step, Said& said);
void compass_block_pos_format(Tree& t, const Step& step, Said& said);
void item_stack_componentization(Tree& t, const Step& step, Said& said);
Tree fix_profile(const Tree& owner);  // ItemStackComponentizationFix.fixProfile

// steps_components.cpp: a stack with components, and components
void lodestone_compass_component(Tree& t, const Step& step, Said& said);
void item_custom_name_to_override(Tree& t, const Step& step, Said& said);
void item_attribute_modifier_id(Tree& t, const Step& step, Said& said);
void ominous_banner_item_rarity(Tree& t, const Step& step, Said& said);
void component_attribute_id_prefix(Tree& t, const Step& step, Said& said);
void food_to_consumable(Tree& t, const Step& step, Said& said);
void fire_resistant_to_damage_resistant(Tree& t, const Step& step, Said& said);
void lock_component_predicate(Tree& t, const Step& step, Said& said);
void equippable_asset_rename(Tree& t, const Step& step, Said& said);
void custom_model_data_expand(Tree& t, const Step& step, Said& said);
void invalid_lock_component(Tree& t, const Step& step, Said& said);
void entity_spawner_item_variant(Tree& t, const Step& step, Said& said);
void tooltip_display(Tree& t, const Step& step, Said& said);
void trident_animation(Tree& t, const Step& step, Said& said);
void item_remove_bed(Tree& t, const Step& step, Said& said);
void component_nameplate_to_name_tag(Tree& t, const Step& step, Said& said);
void pot_decorations_component(Tree& t, const Step& step, Said& said);
void swing_animation_split(Tree& t, const Step& step, Said& said);
void explorer_map_item(Tree& t, const Step& step, Said& said);
void map_color_component_removal(Tree& t, const Step& step, Said& said);
void default_component_sound(Tree& t, const Step& step, Said& said);
void remove_block_transformer_component(Tree& t, const Step& step, Said& said);
void unfilled_buried_treasure_map(Tree& t, const Step& step, Said& said);
void fix_modifiers(Tree& modifiers);           // AttributeModifierIdFix.fixModifiers
bool ominous_banner_rarity(Tree& components);  // OminousBannerRarityFix.fix
Tree fix_lock(const Tree& lock);               // LockComponentPredicateFix.fixLock: no tag for a lock that is none
bool is_broken_lock(const Tree& lock);         // InvalidLockComponentFix.isBrokenLock
void unpack_pot(Tree& sherds);                 // PotDecorationsComponentUnflatteningFix.unpackList
std::string attribute_without_prefix(sv id);   // AttributeIdPrefixFix.replaceId
std::string attribute_name_tag(sv id);         // RenameNameplateToNameTagFix.rename

// steps_texts.cpp
void unflatten_text_component(Tree& t, const Step& step, Said& said);
void legacy_hover_event(Tree& t, const Step& step, Said& said);
void text_component_stringified_flags(Tree& t, const Step& step, Said& said);
void text_component_hover_and_click_event(Tree& t, const Step& step, Said& said);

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
