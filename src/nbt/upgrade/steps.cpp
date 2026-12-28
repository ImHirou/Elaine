// SPDX-License-Identifier: GPL-3.0-or-later
// The chain: what runs, for which version and type, in the order DataFixers.addFixers has it. tools/mcgen/gen_upgrade.py holds it
// to that method: a fix of the jar that is neither ported nor passed over there stops `generate`.
#include "nbt/upgrade/steps.hpp"

namespace nbt::upgrade {

namespace {

// ---------------------------------------------------------------------------- names (DataFixers.createRenamer)

constexpr Rename kBeehive[] = {{"minecraft:bee_hive", "minecraft:beehive"}};
constexpr Rename kFungi[] = {{"minecraft:warped_fungi", "minecraft:warped_fungus"},
                             {"minecraft:crimson_fungi", "minecraft:crimson_fungus"}};
constexpr Rename kPigmanEgg[] = {{"minecraft:zombie_pigman_spawn_egg", "minecraft:zombified_piglin_spawn_egg"}};
constexpr Rename kSoulItems[] = {{"minecraft:soul_fire_torch", "minecraft:soul_torch"},
                                 {"minecraft:soul_fire_lantern", "minecraft:soul_lantern"}};
constexpr Rename kSoulBlocks[] = {{"minecraft:soul_fire_torch", "minecraft:soul_torch"},
                                  {"minecraft:soul_fire_wall_torch", "minecraft:soul_wall_torch"},
                                  {"minecraft:soul_fire_lantern", "minecraft:soul_lantern"}};
constexpr Rename kGrassPath[] = {{"minecraft:grass_path", "minecraft:dirt_path"}};
constexpr Rename kCopper[] = {
    {"minecraft:weathered_copper_block", "minecraft:oxidized_copper_block"},
    {"minecraft:semi_weathered_copper_block", "minecraft:weathered_copper_block"},
    {"minecraft:lightly_weathered_copper_block", "minecraft:exposed_copper_block"},
    {"minecraft:weathered_cut_copper", "minecraft:oxidized_cut_copper"},
    {"minecraft:semi_weathered_cut_copper", "minecraft:weathered_cut_copper"},
    {"minecraft:lightly_weathered_cut_copper", "minecraft:exposed_cut_copper"},
    {"minecraft:weathered_cut_copper_stairs", "minecraft:oxidized_cut_copper_stairs"},
    {"minecraft:semi_weathered_cut_copper_stairs", "minecraft:weathered_cut_copper_stairs"},
    {"minecraft:lightly_weathered_cut_copper_stairs", "minecraft:exposed_cut_copper_stairs"},
    {"minecraft:weathered_cut_copper_slab", "minecraft:oxidized_cut_copper_slab"},
    {"minecraft:semi_weathered_cut_copper_slab", "minecraft:weathered_cut_copper_slab"},
    {"minecraft:lightly_weathered_cut_copper_slab", "minecraft:exposed_cut_copper_slab"},
    {"minecraft:waxed_semi_weathered_copper", "minecraft:waxed_weathered_copper"},
    {"minecraft:waxed_lightly_weathered_copper", "minecraft:waxed_exposed_copper"},
    {"minecraft:waxed_semi_weathered_cut_copper", "minecraft:waxed_weathered_cut_copper"},
    {"minecraft:waxed_lightly_weathered_cut_copper", "minecraft:waxed_exposed_cut_copper"},
    {"minecraft:waxed_semi_weathered_cut_copper_stairs", "minecraft:waxed_weathered_cut_copper_stairs"},
    {"minecraft:waxed_lightly_weathered_cut_copper_stairs", "minecraft:waxed_exposed_cut_copper_stairs"},
    {"minecraft:waxed_semi_weathered_cut_copper_slab", "minecraft:waxed_weathered_cut_copper_slab"},
    {"minecraft:waxed_lightly_weathered_cut_copper_slab", "minecraft:waxed_exposed_cut_copper_slab"}};
constexpr Rename kWaxedCopper[] = {{"minecraft:waxed_copper", "minecraft:waxed_copper_block"},
                                   {"minecraft:oxidized_copper_block", "minecraft:oxidized_copper"},
                                   {"minecraft:weathered_copper_block", "minecraft:weathered_copper"},
                                   {"minecraft:exposed_copper_block", "minecraft:exposed_copper"}};
constexpr Rename kGrimstone[] = {{"minecraft:grimstone", "minecraft:deepslate"},
                                 {"minecraft:grimstone_slab", "minecraft:cobbled_deepslate_slab"},
                                 {"minecraft:grimstone_stairs", "minecraft:cobbled_deepslate_stairs"},
                                 {"minecraft:grimstone_wall", "minecraft:cobbled_deepslate_wall"},
                                 {"minecraft:polished_grimstone", "minecraft:polished_deepslate"},
                                 {"minecraft:polished_grimstone_slab", "minecraft:polished_deepslate_slab"},
                                 {"minecraft:polished_grimstone_stairs", "minecraft:polished_deepslate_stairs"},
                                 {"minecraft:polished_grimstone_wall", "minecraft:polished_deepslate_wall"},
                                 {"minecraft:grimstone_tiles", "minecraft:deepslate_tiles"},
                                 {"minecraft:grimstone_tile_slab", "minecraft:deepslate_tile_slab"},
                                 {"minecraft:grimstone_tile_stairs", "minecraft:deepslate_tile_stairs"},
                                 {"minecraft:grimstone_tile_wall", "minecraft:deepslate_tile_wall"},
                                 {"minecraft:grimstone_bricks", "minecraft:deepslate_bricks"},
                                 {"minecraft:grimstone_brick_slab", "minecraft:deepslate_brick_slab"},
                                 {"minecraft:grimstone_brick_stairs", "minecraft:deepslate_brick_stairs"},
                                 {"minecraft:grimstone_brick_wall", "minecraft:deepslate_brick_wall"},
                                 {"minecraft:chiseled_grimstone", "minecraft:chiseled_deepslate"}};
constexpr Rename kCaveVines[] = {{"minecraft:cave_vines_head", "minecraft:cave_vines"},
                                 {"minecraft:cave_vines_body", "minecraft:cave_vines_plant"}};
constexpr Rename kAzalea[] = {{"minecraft:azalea_leaves_flowers", "minecraft:flowering_azalea_leaves"}};
constexpr Rename kGameEvents[] = {
    {"minecraft:block_press", "minecraft:block_activate"},     {"minecraft:block_switch", "minecraft:block_activate"},
    {"minecraft:block_unpress", "minecraft:block_deactivate"}, {"minecraft:block_unswitch", "minecraft:block_deactivate"},
    {"minecraft:drinking_finish", "minecraft:drink"},          {"minecraft:elytra_free_fall", "minecraft:elytra_glide"},
    {"minecraft:entity_damaged", "minecraft:entity_damage"},   {"minecraft:entity_dying", "minecraft:entity_die"},
    {"minecraft:entity_killed", "minecraft:entity_die"},       {"minecraft:mob_interact", "minecraft:entity_interact"},
    {"minecraft:ravager_roar", "minecraft:entity_roar"},       {"minecraft:ring_bell", "minecraft:block_change"},
    {"minecraft:shulker_close", "minecraft:container_close"},  {"minecraft:shulker_open", "minecraft:container_open"},
    {"minecraft:wolf_shaking", "minecraft:entity_shake"}};
constexpr Rename kShards[] = {{"minecraft:pottery_shard_archer", "minecraft:archer_pottery_shard"},
                              {"minecraft:pottery_shard_prize", "minecraft:prize_pottery_shard"},
                              {"minecraft:pottery_shard_arms_up", "minecraft:arms_up_pottery_shard"},
                              {"minecraft:pottery_shard_skull", "minecraft:skull_pottery_shard"}};
constexpr Rename kSherds[] = {{"minecraft:angler_pottery_shard", "minecraft:angler_pottery_sherd"},
                              {"minecraft:archer_pottery_shard", "minecraft:archer_pottery_sherd"},
                              {"minecraft:arms_up_pottery_shard", "minecraft:arms_up_pottery_sherd"},
                              {"minecraft:blade_pottery_shard", "minecraft:blade_pottery_sherd"},
                              {"minecraft:brewer_pottery_shard", "minecraft:brewer_pottery_sherd"},
                              {"minecraft:burn_pottery_shard", "minecraft:burn_pottery_sherd"},
                              {"minecraft:danger_pottery_shard", "minecraft:danger_pottery_sherd"},
                              {"minecraft:explorer_pottery_shard", "minecraft:explorer_pottery_sherd"},
                              {"minecraft:friend_pottery_shard", "minecraft:friend_pottery_sherd"},
                              {"minecraft:heart_pottery_shard", "minecraft:heart_pottery_sherd"},
                              {"minecraft:heartbreak_pottery_shard", "minecraft:heartbreak_pottery_sherd"},
                              {"minecraft:howl_pottery_shard", "minecraft:howl_pottery_sherd"},
                              {"minecraft:miner_pottery_shard", "minecraft:miner_pottery_sherd"},
                              {"minecraft:mourner_pottery_shard", "minecraft:mourner_pottery_sherd"},
                              {"minecraft:plenty_pottery_shard", "minecraft:plenty_pottery_sherd"},
                              {"minecraft:prize_pottery_shard", "minecraft:prize_pottery_sherd"},
                              {"minecraft:sheaf_pottery_shard", "minecraft:sheaf_pottery_sherd"},
                              {"minecraft:shelter_pottery_shard", "minecraft:shelter_pottery_sherd"},
                              {"minecraft:skull_pottery_shard", "minecraft:skull_pottery_sherd"},
                              {"minecraft:snort_pottery_shard", "minecraft:snort_pottery_sherd"}};
constexpr Rename kShortGrass[] = {{"minecraft:grass", "minecraft:short_grass"}};
constexpr Rename kScute[] = {{"minecraft:scute", "minecraft:turtle_scute"}};
constexpr Rename kSweeping[] = {{"minecraft:sweeping", "minecraft:sweeping_edge"}};
constexpr Rename kJumpStrength[] = {{"minecraft:horse.jump_strength", "minecraft:generic.jump_strength"}};
constexpr Rename kChain[] = {{"minecraft:chain", "minecraft:iron_chain"}};
constexpr Rename kMapItems[] = {{"minecraft:ocean_explorer_map", "minecraft:ocean_monument_map"},
                                {"minecraft:swamp_explorer_map", "minecraft:swamp_hut_map"},
                                {"minecraft:trial_explorer_map", "minecraft:buried_trial_chambers_map"},
                                {"minecraft:woodland_explorer_map", "minecraft:woodland_mansion_map"},
                                {"minecraft:jungle_explorer_map", "minecraft:jungle_pyramid_map"}};
constexpr Rename kPigman[] = {{"minecraft:zombie_pigman", "minecraft:zombified_piglin"}};
constexpr Rename kSuspiciousSand[] = {{"minecraft:suspicious_sand", "minecraft:brushable_block"}};
constexpr Rename kAttributes[] = {{"generic.maxHealth", "minecraft:generic.max_health"},
                                  {"Max Health", "minecraft:generic.max_health"},
                                  {"zombie.spawnReinforcements", "minecraft:zombie.spawn_reinforcements"},
                                  {"Spawn Reinforcements Chance", "minecraft:zombie.spawn_reinforcements"},
                                  {"horse.jumpStrength", "minecraft:horse.jump_strength"},
                                  {"Jump Strength", "minecraft:horse.jump_strength"},
                                  {"generic.followRange", "minecraft:generic.follow_range"},
                                  {"Follow Range", "minecraft:generic.follow_range"},
                                  {"generic.knockbackResistance", "minecraft:generic.knockback_resistance"},
                                  {"Knockback Resistance", "minecraft:generic.knockback_resistance"},
                                  {"generic.movementSpeed", "minecraft:generic.movement_speed"},
                                  {"Movement Speed", "minecraft:generic.movement_speed"},
                                  {"generic.flyingSpeed", "minecraft:generic.flying_speed"},
                                  {"Flying Speed", "minecraft:generic.flying_speed"},
                                  {"generic.attackDamage", "minecraft:generic.attack_damage"},
                                  {"generic.attackKnockback", "minecraft:generic.attack_knockback"},
                                  {"generic.attackSpeed", "minecraft:generic.attack_speed"},
                                  {"generic.armorToughness", "minecraft:generic.armor_toughness"}};

// ---------------------------------------------------------------------------- whom a step is for

constexpr sv kBanner[] = {"minecraft:banner"}, kWhiteBanner[] = {"minecraft:white_banner"}, kVillager[] = {"minecraft:villager"},
             kZombieVillager[] = {"minecraft:zombie_villager"},
             kBothVillagers[] = {"minecraft:villager", "minecraft:zombie_villager"},
             kFurnaces[] = {"minecraft:furnace", "minecraft:blast_furnace", "minecraft:smoker"}, kJigsaw[] = {"minecraft:jigsaw"},
             kStrider[] = {"minecraft:strider"}, kRedstoneWire[] = {"minecraft:redstone_wire"},
             kShulker[] = {"minecraft:shulker"}, kCauldron[] = {"minecraft:cauldron"},
             kArrows[] = {"minecraft:arrow", "minecraft:spectral_arrow", "minecraft:trident"}, kArrow[] = {"minecraft:arrow"},
             kCat[] = {"minecraft:cat"}, kFrog[] = {"minecraft:frog"}, kPainting[] = {"minecraft:painting"},
             kGoat[] = {"minecraft:goat"}, kGoatHorn[] = {"minecraft:goat_horn"}, kPotion[] = {"minecraft:potion"},
             kBooks[] = {"minecraft:writable_book", "minecraft:written_book"}, kSign[] = {"minecraft:sign"},
             kHangingSign[] = {"minecraft:hanging_sign"}, kSigns[] = {"minecraft:sign", "minecraft:hanging_sign"},
             kPigEgg[] = {"minecraft:pig_spawn_egg"}, kBrushable[] = {"minecraft:brushable_block"},
             kPot[] = {"minecraft:decorated_pot"}, kBeacon[] = {"minecraft:beacon"}, kTnt[] = {"minecraft:tnt"},
             kHorse[] = {"minecraft:horse"}, kLlama[] = {"minecraft:llama"}, kTraderLlama[] = {"minecraft:trader_llama"},
             kWolf[] = {"minecraft:wolf"}, kCompass[] = {"minecraft:compass"}, kBeehives[] = {"minecraft:beehive"},
             kSkull[] = {"minecraft:skull"}, kTrialSpawner[] = {"minecraft:trial_spawner"}, kJukebox[] = {"minecraft:jukebox"},
             kCloud[] = {"minecraft:area_effect_cloud"}, kSalmon[] = {"minecraft:salmon"},
             kTntMinecart[] = {"minecraft:tnt_minecart"}, kCreakingHeart[] = {"minecraft:creaking_heart"},
             kTestBlock[] = {"minecraft:test_block"}, kCopperGolem[] = {"minecraft:copper_golem"},
             kFallingBlock[] = {"minecraft:falling_block"}, kFilledMap[] = {"minecraft:filled_map"}, kMap[] = {"minecraft:map"},
             kBoats[] = {"minecraft:boat", "minecraft:chest_boat"}, kConduitAndSkull[] = {"minecraft:conduit", "minecraft:skull"},
             kHiveAndGateway[] = {"minecraft:beehive", "minecraft:end_gateway"},
             kChested[] = {"minecraft:llama", "minecraft:trader_llama", "minecraft:mule", "minecraft:donkey"},
             kPotions[] = {"minecraft:potion", "minecraft:splash_potion", "minecraft:lingering_potion", "minecraft:tipped_arrow"},
             kPotionsAndStew[] = {"minecraft:potion", "minecraft:splash_potion", "minecraft:lingering_potion",
                                  "minecraft:tipped_arrow", "minecraft:suspicious_stew"},
             kProjectiles[] = {"minecraft:egg",      "minecraft:ender_pearl",    "minecraft:experience_bottle",
                               "minecraft:snowball", "minecraft:potion",         "minecraft:llama_spit",
                               "minecraft:arrow",    "minecraft:spectral_arrow", "minecraft:trident"},
             kFollowers[] = {"minecraft:villager", "minecraft:bee",          "minecraft:allay",
                             "minecraft:llama",    "minecraft:piglin_brute", "minecraft:warden"},
             kSaddled[] = {"minecraft:horse", "minecraft:skeleton_horse", "minecraft:zombie_horse", "minecraft:donkey",
                           "minecraft:mule",  "minecraft:camel",          "minecraft:llama",        "minecraft:trader_llama",
                           "minecraft:pig",   "minecraft:strider"},
             kNamedMaps[] = {"minecraft:white_banner", "minecraft:filled_map"},
             kVariants[] = {"minecraft:salmon_bucket", "minecraft:axolotl_bucket", "minecraft:tropical_fish_bucket",
                            "minecraft:painting"},
             kWalls[] = {"minecraft:andesite_wall",          "minecraft:brick_wall",
                         "minecraft:cobblestone_wall",       "minecraft:diorite_wall",
                         "minecraft:end_stone_brick_wall",   "minecraft:granite_wall",
                         "minecraft:mossy_cobblestone_wall", "minecraft:mossy_stone_brick_wall",
                         "minecraft:nether_brick_wall",      "minecraft:prismarine_wall",
                         "minecraft:red_nether_brick_wall",  "minecraft:red_sandstone_wall",
                         "minecraft:sandstone_wall",         "minecraft:stone_brick_wall"};

// ---------------------------------------------------------------------------- what has to be there for a step to do anything

constexpr sv kItemUuids[] = {"AttributeModifiers", "SkullOwner"}, kModifiersTag[] = {"AttributeModifiers"},
             kAttributesTag[] = {"Attributes"}, kEffectLists[] = {"Effects", "ActiveEffects", "CustomPotionEffects"},
             kEffectIds[] = {"Effects", "ActiveEffects", "CustomPotionEffects", "EffectId", "EffectDuration"},
             kEnchantments[] = {"Enchantments", "StoredEnchantments"},
             kPlaces[] = {"Leash", "HivePos", "FlowerPos", "BeamTarget", "WanderTarget", "PatrolTarget"},
             kLodestone[] = {"minecraft:lodestone_target", kTakenOff, kHiddenLines},
             kModifiers[] = {"minecraft:attribute_modifiers"}, kAttributesNow[] = {"attributes"}, kFood[] = {"minecraft:food"},
             kFireResistant[] = {"minecraft:fire_resistant", kTakenOff, kHiddenLines},
             kLock[] = {"minecraft:lock", kTakenOff, kHiddenLines}, kLockTag[] = {"Lock"},
             kEquippable[] = {"minecraft:equippable"}, kModelData[] = {"minecraft:custom_model_data"}, kLockNow[] = {"lock"},
             kHover[] = {"hoverEvent"}, kFlags[] = {"bold", "italic", "underlined", "strikethrough", "obfuscated"},
             kEvents[] = {"hoverEvent", "clickEvent"},
             kDropChances[] = {"ArmorDropChances", "HandDropChances", "body_armor_drop_chance"},
             kEquipment[] = {"ArmorItems", "HandItems", "body_armor_item", "saddle"}, kFallDistance[] = {"FallDistance"},
             kTooltips[] = {"minecraft:can_place_on",
                            "minecraft:can_break",
                            "minecraft:trim",
                            "minecraft:unbreakable",
                            "minecraft:dyed_color",
                            "minecraft:attribute_modifiers",
                            "minecraft:enchantments",
                            "minecraft:stored_enchantments",
                            "minecraft:jukebox_playable",
                            "minecraft:hide_tooltip",
                            "minecraft:hide_additional_tooltip"},
             kLocatorIcon[] = {"locator_bar_icon"}, kConsumable[] = {"minecraft:consumable", kTakenOff, kHiddenLines},
             kSounds[] = {"minecraft:consumable", "minecraft:equippable"}, kBlockEntityData[] = {"minecraft:block_entity_data"},
             kPotDecorations[] = {"minecraft:pot_decorations"},
             kSwing[] = {"minecraft:swing_animation", kTakenOff, kHiddenLines, kNoNamespace},
             kMapColor[] = {"minecraft:map_color", kTakenOff, kHiddenLines, kNoNamespace},
             kTransformer[] = {"minecraft:block_transformer"};

// ---------------------------------------------------------------------------- the chain

constexpr const char *kBlock = "LegacyBlockRenameFix", *kItem = "ItemRenameFix";
constexpr bool kNew = true;  // "changesType": the step reads by the schema before its version

// LegacyBlockRenameFix.makeRule: "for block", "for block_state", "for flat_block_state"
#define BLOCKS(version, names)                                                         \
    {key_of(version), Ref::kBlockName, kBlock, rename_name, false, {}, names},         \
        {key_of(version), Ref::kBlockState, kBlock, rename_state, false, {}, names}, { \
        key_of(version), Ref::kFlatState, kBlock, rename_flat_state, false, {}, names  \
    }
#define ITEMS(version, names) {key_of(version), Ref::kItemName, kItem, rename_name, false, {}, names}

// clang-format off
constexpr Step kSteps[] = {
    {key_of(1948), Ref::kItem, "OminousBannerRenameFix", ominous_banner_rename, false, kWhiteBanner},
    {key_of(1953), Ref::kBlockEntity, "OminousBannerBlockEntityRenameFix", ominous_banner_block_entity_rename, false, kBanner},
    {key_of(1955), Ref::kEntity, "VillagerRebuildLevelAndXpFix", villager_rebuild_level_and_xp, false, kVillager},
    {key_of(1955), Ref::kEntity, "ZombieVillagerRebuildXpFix", zombie_villager_rebuild_xp, false, kZombieVillager},
    {key_of(1963), Ref::kEntity, "RemoveGolemGossipFix", remove_golem_gossip, false, kVillager},
    // 1.15
    ITEMS(2209, kBeehive),
    BLOCKS(2209, kBeehive),
    // 1.16
    {key_of(2501), Ref::kBlockEntity, "FurnaceRecipeFix", furnace_recipe, kNew, kFurnaces},
    {key_of(2503), Ref::kBlockState, "WallPropertyFix", wall_property, false, kWalls},
    {key_of(2505), Ref::kEntity, "MemoryExpiryDataFix", memory_expiry_data, false, kVillager},
    ITEMS(2508, kFungi),
    BLOCKS(2508, kFungi),
    {key_of(2509), Ref::kEntity, "EntityZombifiedPiglinRenameFix", rename_entity, kNew, {}, kPigman},
    ITEMS(2509, kPigmanEgg),
    {key_of(2511), Ref::kEntity, "EntityProjectileOwnerFix", entity_projectile_owner, false, kProjectiles},
    {key_of(2511, 1), Ref::kEntity, "NamedEntityConvertUncheckedFix", potion_item_field, kNew, kPotion},
    {key_of(2514), Ref::kEntity, "EntityUUIDFix", entity_uuid, false},
    {key_of(2514), Ref::kBlockEntity, "BlockEntityUUIDFix", block_entity_uuid, false, kConduitAndSkull},
    {key_of(2514), Ref::kItem, "ItemStackUUIDFix", item_stack_uuid, false, {}, {}, kItemUuids},
    {key_of(2516), Ref::kEntity, "GossipUUIDFix", gossip_uuid, false, kBothVillagers},
    {key_of(2518), Ref::kBlockEntity, "JigsawPropertiesFix", jigsaw_properties, false, kJigsaw},
    {key_of(2518), Ref::kBlockState, "LegacyJigsawRotationFix", legacy_jigsaw_rotation, false, kJigsaw},
    {key_of(2523), Ref::kItem, "AttributesRenameLegacy", item_attributes_rename_legacy, false, {}, kAttributes, kModifiersTag},
    {key_of(2523), Ref::kEntity, "AttributesRenameLegacy", attributes_rename_legacy, false, {}, kAttributes, kAttributesTag},
    ITEMS(2528, kSoulItems),
    BLOCKS(2528, kSoulBlocks),
    {key_of(2529), Ref::kEntity, "StriderGravityFix", strider_gravity, false, kStrider},
    {key_of(2531), Ref::kBlockState, "RedstoneWireConnectionsFix", redstone_wire_connections, false, kRedstoneWire},
    {key_of(2533), Ref::kEntity, "VillagerFollowRangeFix", villager_follow_range, false, kVillager},
    {key_of(2535), Ref::kEntity, "EntityShulkerRotationFix", entity_shulker_rotation, false, kShulker},
    // 1.17
    {key_of(2679), Ref::kBlockState, "CauldronRenameFix", cauldron_rename, false, kCauldron},
    ITEMS(2680, kGrassPath),
    BLOCKS(2680, kGrassPath),
    ITEMS(2690, kCopper),
    BLOCKS(2690, kCopper),
    ITEMS(2691, kWaxedCopper),
    BLOCKS(2691, kWaxedCopper),
    ITEMS(2696, kGrimstone),
    BLOCKS(2696, kGrimstone),
    BLOCKS(2700, kCaveVines),
    {key_of(2702), Ref::kEntity, "AbstractArrowPickupFix", abstract_arrow_pickup, false, kArrows},
    ITEMS(2717, kAzalea),
    BLOCKS(2717, kAzalea),
    // 1.18
    {key_of(2831), Ref::kSpawner, "SpawnerDataFix", spawner_data, kNew},
    // 1.19
    {key_of(3084), Ref::kGameEvent, "NamespacedTypeRenameFix", rename_name, false, {}, kGameEvents},
    {key_of(3086), Ref::kEntity, "EntityVariantFix", cat_variant, false, kCat},
    {key_of(3087), Ref::kEntity, "EntityVariantFix", frog_variant, false, kFrog},
    {key_of(3090), Ref::kEntity, "EntityFieldsRenameFix", painting_fields, false, kPainting},
    {key_of(3093), Ref::kEntity, "EntityGoatMissingStateFix", entity_goat_missing_state, false, kGoat},
    {key_of(3094), Ref::kItem, "GoatHornIdFix", goat_horn_id, false, kGoatHorn},
    {key_of(3097), Ref::kItem, "FilteredBooksFix", filtered_books, false, kBooks},
    {key_of(3097), Ref::kBlockEntity, "FilteredSignsFix", filtered_signs, false, kSign},
    {key_of(3097), Ref::kEntity, "VariantRenameFix", cat_variant_rename, false, kCat},
    // 1.19.3, 1.19.4, 1.20
    {key_of(3209), Ref::kItem, "ItemStackSpawnEggFix", item_stack_spawn_egg, false, kPigEgg},
    {key_of(3322), Ref::kEntity, "EffectDurationFix", entity_effect_duration, false, {}, {}, kEffectLists},
    {key_of(3322), Ref::kItem, "EffectDurationFix", item_effect_duration, false, kPotions},
    {key_of(3438), Ref::kBlockEntity, "BlockEntityRenameFix", rename_entity, kNew, {}, kSuspiciousSand},
    {key_of(3438), Ref::kBlockEntity, "EntityBrushableBlockFieldsRenameFix", brushable_block_fields, false, kBrushable},
    ITEMS(3438, kShards),
    {key_of(3439), Ref::kBlockEntity, "BlockEntitySignDoubleSidedEditableTextFix", sign_double_sided_text, kNew, kSign},
    {key_of(3439, 1), Ref::kBlockEntity, "BlockEntitySignDoubleSidedEditableTextFix", sign_double_sided_text, kNew, kHangingSign},
    ITEMS(3447, kSherds),
    {key_of(3448), Ref::kBlockEntity, "DecoratedPotFieldRenameFix", decorated_pot_field, kNew, kPot},
    // 1.20.2, 1.20.3
    {key_of(3564), Ref::kBlockEntity, "DropInvalidSignDataFix", drop_invalid_sign_data, false, kSign},
    {key_of(3564, 1), Ref::kBlockEntity, "DropInvalidSignDataFix", drop_invalid_sign_data, false, kHangingSign},
    {key_of(3568), Ref::kBlockEntity, "MobEffectIdFix", beacon_mob_effect_id, false, kBeacon},
    {key_of(3568), Ref::kEntity, "MobEffectIdFix", entity_mob_effect_id, false, {}, {}, kEffectIds},
    {key_of(3568), Ref::kItem, "MobEffectIdFix", item_mob_effect_id, false, kPotionsAndStew},
    {key_of(3683), Ref::kEntity, "PrimedTntBlockStateFixer", primed_tnt_block_state, kNew, kTnt},
    {key_of(3685), Ref::kEntity, "FixProjectileStoredItem", fix_projectile_stored_item, kNew, kArrows},
    BLOCKS(3692, kShortGrass),
    ITEMS(3692, kShortGrass),
    // 1.20.5
    ITEMS(3800, kScute),
    {key_of(3803), Ref::kItem, "RenameEnchantmentsFix", rename_enchantments, false, {}, kSweeping, kEnchantments},
    {key_of(3808), Ref::kEntity, "HorseBodyArmorItemFix", horse_body_armor_item, kNew, kHorse},
    {key_of(3808, 1), Ref::kEntity, "HorseBodyArmorItemFix", horse_body_armor_item, kNew, kLlama},
    {key_of(3808, 2), Ref::kEntity, "HorseBodyArmorItemFix", horse_body_armor_item, kNew, kTraderLlama},
    {key_of(3809), Ref::kEntity, "ChestedHorsesInventoryZeroIndexingFix", chested_horses_inventory_zero_indexing, false, kChested},
    {key_of(3812), Ref::kEntity, "FixWolfHealth", fix_wolf_health, false, kWolf},
    {key_of(3813), Ref::kEntity, "BlockPosFormatAndRenamesFix", entity_block_pos_format, kNew, {}, {}, kPlaces},
    {key_of(3813), Ref::kBlockEntity, "BlockPosFormatAndRenamesFix", block_entity_block_pos_format, kNew, kHiveAndGateway},
    {key_of(3813), Ref::kItem, "BlockPosFormatAndRenamesFix", compass_block_pos_format, kNew, kCompass},
    {key_of(3814), Ref::kItem, "AttributesRenameLegacy", item_attributes_rename_legacy, false, {}, kJumpStrength, kModifiersTag},
    {key_of(3814), Ref::kEntity, "AttributesRenameLegacy", attributes_rename_legacy, false, {}, kJumpStrength, kAttributesTag},
    {key_of(3818), Ref::kBlockEntity, "BeehiveFieldRenameFix", beehive_field_rename, kNew, kBeehives},
    {key_of(3818, 1), Ref::kBlockEntity, "BannerPatternFormatFix", banner_pattern_format, false, kBanner},
    {key_of(3818, 2), Ref::kEntity, "TippedArrowPotionToItemFix", tipped_arrow_potion_to_item, false, kArrow},
    {key_of(3818, 4), Ref::kParticle, "ParticleUnflatteningFix", particle_unflattening, kNew},
    {key_of(3818, 5), Ref::kItem, "ItemStackComponentizationFix", item_stack_componentization, kNew},
    {key_of(3818, 6), Ref::kEntity, "AreaEffectCloudPotionFix", area_effect_cloud_potion, false, kCloud},
    {key_of(3820), Ref::kBlockEntity, "PlayerHeadBlockProfileFix", player_head_block_profile, false, kSkull},
    {key_of(3820), Ref::kComponents, "LodestoneCompassComponentFix", lodestone_compass_component, false, {}, {}, kLodestone},
    {key_of(3825), Ref::kItem, "ItemStackCustomNameToOverrideComponentFix", item_custom_name_to_override, false, kNamedMaps},
    {key_of(3825), Ref::kBlockEntity, "BannerEntityCustomNameToOverrideComponentFix", banner_custom_name_to_override, false, kBanner},
    {key_of(3825), Ref::kBlockEntity, "TrialSpawnerConfigFix", trial_spawner_config, kNew, kTrialSpawner},
    {key_of(3828), Ref::kTrade, "EmptyItemInVillagerTradeFix", empty_item_in_villager_trade, false},
    {key_of(3833), Ref::kBlockEntity, "RemoveEmptyItemInBrushableBlockFix", remove_empty_item_in_brushable_block, false, kBrushable},
    // 1.21
    {key_of(3945), Ref::kItem, "AttributeModifierIdFix", item_attribute_modifier_id, false, {}, {}, kModifiers},
    {key_of(3945), Ref::kEntity, "AttributeModifierIdFix", entity_attribute_modifier_id, false, {}, {}, kAttributesTag},
    {key_of(3945), Ref::kBlockEntity, "JukeboxTicksSinceSongStartedFix", jukebox_ticks_since_song_started, false, kJukebox},
    // 1.21.2
    {key_of(4054), Ref::kBlockEntity, "OminousBannerRarityFix", ominous_banner_block_rarity, false, kBanner},
    {key_of(4054), Ref::kItem, "OminousBannerRarityFix", ominous_banner_item_rarity, false, kWhiteBanner},
    {key_of(4055), Ref::kComponents, "AttributeIdPrefixFix", component_attribute_id_prefix, false, {}, {}, kModifiers},
    {key_of(4055), Ref::kEntity, "AttributeIdPrefixFix", entity_attribute_id_prefix, false, {}, {}, kAttributesNow},
    {key_of(4059), Ref::kComponents, "FoodToConsumableFix", food_to_consumable, kNew, {}, {}, kFood},
    {key_of(4061), Ref::kBlockEntity, "TrialSpawnerConfigInRegistryFix", trial_spawner_config_in_registry, false, kTrialSpawner},
    {key_of(4064), Ref::kComponents, "FireResistantToDamageResistantComponentFix", fire_resistant_to_damage_resistant, false, {}, {}, kFireResistant},
    {key_of(4067), Ref::kEntity, "BoatSplitFix", boat_split, kNew, kBoats},
    {key_of(4068), Ref::kComponents, "LockComponentPredicateFix", lock_component_predicate, false, {}, {}, kLock},
    {key_of(4068), Ref::kBlockEntity, "ContainerBlockEntityLockPredicateFix", container_lock_predicate, false, {}, {}, kLockTag},
    {key_of(4081), Ref::kEntity, "EntitySalmonSizeFix", entity_salmon_size, false, kSalmon},
    // 1.21.4
    {key_of(4173), Ref::kEntity, "EntityFieldsRenameFix", tnt_minecart_fuse, false, kTntMinecart},
    {key_of(4175), Ref::kComponents, "EquippableAssetRenameFix", equippable_asset_rename, false, {}, {}, kEquippable},
    {key_of(4175), Ref::kComponents, "CustomModelDataExpandFix", custom_model_data_expand, false, {}, {}, kModelData},
    {key_of(4176), Ref::kBlockEntity, "InvalidBlockEntityLockFix", invalid_block_entity_lock, false, {}, {}, kLockNow},
    {key_of(4176), Ref::kComponents, "InvalidLockComponentFix", invalid_lock_component, false, {}, {}, kLock},
    {key_of(4181), Ref::kBlockEntity, "BlockEntityFurnaceBurnTimeFix", block_entity_furnace_burn_time, false, kFurnaces},
    {key_of(4187), Ref::kEntity, "EntityAttributeBaseValueFix", entity_attribute_base_value, false, kFollowers},
    // 1.21.5
    {key_of(4290), Ref::kText, "UnflattenTextComponentFix", unflatten_text_component, kNew},
    {key_of(4291), Ref::kText, "LegacyHoverEventFix", legacy_hover_event, false, {}, {}, kHover},
    {key_of(4291), Ref::kText, "TextComponentStringifiedFlagsFix", text_component_stringified_flags, false, {}, {}, kFlags},
    {key_of(4292), Ref::kText, "TextComponentHoverAndClickEventFix", text_component_hover_and_click_event, kNew, {}, {}, kEvents},
    {key_of(4293), Ref::kEntity, "DropChancesFormatFix", drop_chances_format, false, {}, {}, kDropChances},
    {key_of(4294), Ref::kBlockState, "LegacyBlockPropertyRenameAndFix", creaking_heart_state, false, kCreakingHeart},
    {key_of(4296), Ref::kEntity, "AreaEffectCloudDurationScaleFix", area_effect_cloud_duration_scale, false, kCloud},
    {key_of(4299), Ref::kItem, "EntitySpawnerItemVariantComponentFix", entity_spawner_item_variant, false, kVariants},
    {key_of(4300), Ref::kEntity, "SaddleEquipmentSlotFix", saddle_equipment_slot, kNew, kSaddled},
    {key_of(4301), Ref::kEntity, "EquipmentFormatFix", equipment_format, kNew, {}, {}, kEquipment},
    {key_of(4303), Ref::kEntity, "EntityFallDistanceFloatToDoubleFix", entity_fall_distance, false, {}, {}, kFallDistance},
    {key_of(4305), Ref::kBlockState, "LegacyBlockPropertyRenameAndFix", test_block_mode, false, kTestBlock},
    {key_of(4306), Ref::kEntity, "ThrownPotionSplitFix", thrown_potion_split, kNew, kPotion},
    {key_of(4307), Ref::kComponents, "TooltipDisplayComponentFix", tooltip_display, kNew, {}, {}, kTooltips},
    {key_of(4314), Ref::kEntity, "InlineBlockPosFormatFix", inline_block_pos_format, false},
    // 1.21.6 .. 1.21.11
    {key_of(4420), Ref::kEntity, "NamedEntityConvertUncheckedFix", area_effect_cloud_custom_particle, kNew, kCloud},
    {key_of(4424), Ref::kEntity, "LocatorBarIconStyleFix", entity_locator_bar_style, false, {}, {}, kLocatorIcon},
    {key_of(4535), Ref::kEntity, "CopperGolemWeatherStateFix", copper_golem_weather_state, false, kCopperGolem},
    BLOCKS(4541, kChain),
    ITEMS(4541, kChain),
    {key_of(4649), Ref::kComponents, "TridentAnimationFix", trident_animation, false, {}, {}, kConsumable},
    // 26.1 on
    {key_of(4763), Ref::kEntity, "VillagerSetVillagerDataFinalized", villager_data_finalized, kNew, kVillager},
    {key_of(4763), Ref::kEntity, "ZombieVillagerSetVillagerDataFinalized", villager_data_finalized, kNew, kZombieVillager},
    {key_of(4885), Ref::kItem, "RemoveBlockEntityTagFix", item_remove_bed, kNew, {}, {}, kBlockEntityData},
    {key_of(4885), Ref::kEntity, "RemoveBlockEntityTagFix", falling_block_remove_bed, kNew, kFallingBlock},
    {key_of(4888), Ref::kComponents, "RenameNameplateToNameTagFix", component_nameplate_to_name_tag, false, {}, {}, kModifiers},
    {key_of(4888), Ref::kEntity, "RenameNameplateToNameTagFix", entity_nameplate_to_name_tag, false, {}, {}, kAttributesNow},
    {key_of(4996), Ref::kComponents, "PotDecorationsComponentUnflatteningFix", pot_decorations_component, kNew, {}, {}, kPotDecorations},
    {key_of(4996, 1), Ref::kBlockEntity, "PotDecorationsBlockEntityUnflatteningFix", pot_decorations_block_entity, kNew, kPot},
    {key_of(5002), Ref::kBlockEntity, "SignsOpFlagFix", signs_op_flag, false, kSigns},
    {key_of(5006), Ref::kBlockState, "BlockStateFieldNamesFix", block_state_field_names, false},
    {key_of(5007), Ref::kComponents, "SwingAnimationComponentSplitFix", swing_animation_split, false, {}, {}, kSwing},
    {key_of(5008), Ref::kItem, "ExplorerMapItemFix", explorer_map_item, false, kFilledMap},
    {key_of(5008), Ref::kComponents, "RemoveDataComponentFix", map_color_component_removal, false, {}, {}, kMapColor},
    ITEMS(5012, kMapItems),
    {key_of(5014), Ref::kComponents, "RemoveBlockTransformerComponentFix", remove_block_transformer_component, false, {}, {}, kTransformer},
    {key_of(5016), Ref::kItem, "UnfilledBuriedTreasureMapFix", unfilled_buried_treasure_map, false, kMap},
    // 26.4
    {key_of(5125), Ref::kComponents, "DefaultComponentSoundRemainderFix", default_component_sound, false, {}, {}, kSounds},
};
// clang-format on

#undef BLOCKS
#undef ITEMS

consteval bool in_order() {
    for (usize i = 1; i < std::size(kSteps); ++i)
        if (kSteps[i].key < kSteps[i - 1].key) return false;
    return kSteps[0].key == key_of(kOldest);
}
static_assert(in_order());

}  // namespace

std::span<const Step> steps() { return kSteps; }

}  // namespace nbt::upgrade
