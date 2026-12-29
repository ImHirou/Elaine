// SPDX-License-Identifier: GPL-3.0-or-later
// The protocol version this build speaks. This is the ONLY file that names a versioned
// directory: a version bump is `mcgen generate` + replacing v778 below (bump-mc-version skill).
#pragma once

#include "proto/gen/v778/blocks.hpp"
#include "proto/gen/v778/meta.hpp"
#include "proto/gen/v778/packet_ids.hpp"
#include "proto/gen/v778/registries.hpp"

#define PROTO_GEN_DIR "proto/gen/v778"
#define PROTO_GEN_REGISTRIES_INC \
    "proto/gen/v778/registries.inc"                           // the registries as the jar has them (proto/registries.cpp only)
#define PROTO_GEN_TAG_SETS_HPP "proto/gen/v778/tag_sets.hpp"  // what a tag holds, for whoever asks it of a number
#define PROTO_GEN_TAG_TABLES_HPP \
    "proto/gen/v778/tag_tables.hpp"  // what of the tables is a tag's to say (server/packs/tag_tables.cpp only)
#define PROTO_GEN_LIVE_TABLES_INC "proto/gen/v778/live_tables.inc"      // the tables that packs may change (proto/live.cpp only)
#define PROTO_GEN_LIVE_BY_ENTRY_INC "proto/gen/v778/live_by_entry.inc"  // ...those by an entry's number (proto/live.cpp only)
// Larger generated headers are included where they are used, through these macros:
#define PROTO_GEN_BLOBS_HPP "proto/gen/v778/blobs.hpp"                      // embedded packet bodies (proto/static_data.cpp only)
#define PROTO_GEN_BLOCK_DATA_HPP "proto/gen/v778/block_data.hpp"            // hot per-state tables (world/block.hpp)
#define PROTO_GEN_BLOCK_INFO_HPP "proto/gen/v778/block_info.hpp"            // layout of the cold per-block/item tables
#define PROTO_GEN_BLOCK_TABLES_HPP "proto/gen/v778/block_tables.hpp"        // the cold tables themselves (world/block.cpp only)
#define PROTO_GEN_ITEMS_HPP "proto/gen/v778/items.hpp"                      // item and data component ids by name
#define PROTO_GEN_DIMENSION_TYPES_HPP "proto/gen/v778/dimension_types.hpp"  // height / skylight per dimension type
#define PROTO_GEN_ENTITIES_HPP "proto/gen/v778/entities.hpp"                // entity types, entity-data ids, poses
#define PROTO_GEN_RECIPES_HPP "proto/gen/v778/recipes.hpp"                  // what is made of what: item/recipe_tables.hpp
#define PROTO_GEN_STATIC_IDS_HPP "proto/gen/v778/static_ids.hpp"            // menus, block entity types, sounds, particles
#define PROTO_GEN_COMMAND_DATA_HPP \
    "proto/gen/v778/command_data.hpp"                             // names for commands: properties, items (world/block.cpp only)
#define PROTO_GEN_LANG_HPP "proto/gen/v778/lang.hpp"              // en_us messages for the console (text/lang.cpp only)
#define PROTO_GEN_CHAT_TYPES_HPP "proto/gen/v778/chat_types.hpp"  // how a chat message of each type reads (server/chat.cpp only)
#define PROTO_GEN_TIMELINES_HPP "proto/gen/v778/timelines.hpp"    // world clocks, timelines, time markers (server/clock.cpp only)
#define PROTO_GEN_PHYSICS_HPP "proto/gen/v778/physics.hpp"  // what entity physics reads off a block state and an entity type
#define PROTO_GEN_ATTRIBUTES_HPP \
    "proto/gen/v778/attributes.hpp"  // entity attributes and every type's supplier (through entity/attributes.hpp)
#define PROTO_GEN_DAMAGE_HPP "proto/gen/v778/damage.hpp"    // damage types, and what an entity type says of being hurt
#define PROTO_GEN_MINING_HPP "proto/gen/v778/mining.hpp"    // destroy times, the tools of items (item/tool.cpp only)
#define PROTO_GEN_FOOD_HPP "proto/gen/v778/food.hpp"        // what is eaten: the items' consumable and food (item/food.cpp only)
#define PROTO_GEN_COMBAT_HPP "proto/gen/v778/combat.hpp"    // what a hit reads of the stacks in it (through item/combat.hpp)
#define PROTO_GEN_EFFECTS_HPP "proto/gen/v778/effects.hpp"  // mob effects: what each is, who is immune, what a potion holds
#define PROTO_GEN_EXPERIENCE_HPP \
    "proto/gen/v778/experience.hpp"  // what a mob that dies leaves, what a block that breaks gives
                                     // (server/entities/experience.cpp only)
#define PROTO_GEN_MOBS_HPP \
    "proto/gen/v778/mobs.hpp"  // what a mob's pathfinder reads off a block state and off its own type (world/chunk.cpp, src/ai)
#define PROTO_GEN_SPAWNING_HPP \
    "proto/gen/v778/spawning.hpp"  // what natural spawning reads: categories, rules, what a biome spawns (server/spawn*.cpp)
#define PROTO_GEN_TRIALS_HPP \
    "proto/gen/v778/trials.hpp"  // the configs a trial spawner may name (server/blocks/trial_config.cpp only)
#define PROTO_GEN_BIOMES_HPP \
    "proto/gen/v778/biomes.hpp"  // the attributes of a place, and what a biome says of those the game asks
#define PROTO_GEN_RAIDS_HPP \
    "proto/gen/v778/raids.hpp"  // a raid's waves, who leads one, where raids and patrols can be (server/mobs)
#define PROTO_GEN_UPGRADE_HPP "proto/gen/v778/upgrade.hpp"  // what the jar's data fixes have as tables (nbt/upgrade only)
#define PROTO_GEN_STEPS_HPP \
    "proto/gen/v778/steps.hpp"  // what is heard of an entity type as it walks and swims (phys/physics.cpp,
                                // server/entities/steps.cpp)
#define PROTO_GEN_GAME_EVENTS_HPP \
    "proto/gen/v778/game_events.hpp"  // how far each game event is told, and what muffles it (server/game_events.cpp,
                                      // vibrations.cpp)
#define PROTO_GEN_BLOCK_SOUNDS_HPP "proto/gen/v778/block_sounds.hpp"  // what a block sounds like (through world/block_sounds.hpp)
#define PROTO_GEN_DISPENSE_HPP \
    "proto/gen/v778/dispense.hpp"  // what a dispenser does with an item (through server/redstone/dispense.hpp)
#define PROTO_GEN_LEASHES_HPP \
    "proto/gen/v778/leashes.hpp"  // who can be put on a lead, and how it is led (server/entities/leashes.cpp)
#define PROTO_GEN_POI_HPP \
    "proto/gen/v778/poi.hpp"  // points of interest: their types, and which a block state is (through world/poi.hpp)
#define PROTO_GEN_STATS_HPP "proto/gen/v778/stats.hpp"  // the statistics there are (through server/records/stats.hpp)
#define PROTO_GEN_RECIPE_BOOK_HPP \
    "proto/gen/v778/recipe_book.hpp"  // the recipes by their numbers, and what a book shows: item/recipe_tables.hpp
#define PROTO_GEN_TRIGGERS_HPP \
    "proto/gen/v778/triggers.hpp"  // the triggers of advancements (through server/records/advancements.hpp)
#define PROTO_GEN_ADVANCEMENTS_HPP \
    "proto/gen/v778/advancements.hpp"  // how many advancements there are (through server/records/advancements.hpp)
#define PROTO_GEN_ADVANCEMENT_TABLES_HPP \
    "proto/gen/v778/advancement_tables.hpp"  // ...and what each is (server/records/advancements.cpp only)
#define PROTO_GEN_CRITERIA_HPP \
    "proto/gen/v778/criteria.hpp"  // what each criterion of an advancement asks (through server/records/conditions.hpp)
#define PROTO_GEN_RIDING_HPP \
    "proto/gen/v778/riding.hpp"  // who can sit on whom, and where (through entity/riding.hpp, phys/riding.hpp)
#define PROTO_GEN_LOOT_HPP "proto/gen/v778/loot.hpp"  // the loot tables of blocks (server/items/loot.cpp only)
#define PROTO_GEN_LOOT_DATA_HPP \
    "proto/gen/v778/loot_data.hpp"  // ...which of the jar's a block's and an entity's are (server/items/jar_loot.cpp only)
#define PROTO_GEN_VANILLA_PACK_HPP \
    "proto/gen/v778/vanilla_pack.hpp"                     // the jar's own data pack, as files (server/packs/own.cpp only)
#define PROTO_GEN_TRADES_HPP "proto/gen/v778/trades.hpp"  // what merchants sell (server/items/trades.cpp)
#define PROTO_GEN_WORLDGEN_HPP \
    "proto/gen/v778/worldgen.hpp"  // the overworld's generator: noises, density functions (src/worldgen only)
#define PROTO_GEN_WORLDGEN_CLIMATE_HPP \
    "proto/gen/v778/worldgen_climate.hpp"  // ...its biomes by climate (worldgen/climate.cpp only)
#define PROTO_GEN_WORLDGEN_FEATURES_HPP \
    "proto/gen/v778/worldgen_features.hpp"  // ...what the biomes put into a chunk: features (worldgen/feature.hpp only)
#define PROTO_GEN_WORLDGEN_MATH_HPP \
    "proto/gen/v778/worldgen_math.hpp"  // ...where Java's sine is not ours (worldgen/jmath.cpp only)
#define PROTO_GEN_WORLDGEN_STRUCTURES_HPP \
    "proto/gen/v778/worldgen_structures.hpp"  // ...its structures and structure sets (worldgen/structure.cpp only)
#define PROTO_GEN_WORLDGEN_BEARD_HPP \
    "proto/gen/v778/worldgen_beard.hpp"  // ...the kernel the ground gives way to a structure by (worldgen/beard.cpp only)
#define PROTO_GEN_WORLDGEN_TURNS_HPP \
    "proto/gen/v778/worldgen_turns.hpp"  // ...every block state turned and mirrored (worldgen/placing.hpp, template.cpp)
#define PROTO_GEN_WORLDGEN_JIGSAW_HPP \
    "proto/gen/v778/worldgen_jigsaw.hpp"  // ...the pools and elements of jigsaw structures (worldgen/jigsaw.cpp only)
#define PROTO_GEN_WORLDGEN_TEMPLATES_HPP \
    "proto/gen/v778/worldgen_templates.hpp"  // ...the structure templates (worldgen/template.cpp only)

namespace proto {
namespace ids = gen::ids;
namespace reg = gen::reg;
}  // namespace proto
