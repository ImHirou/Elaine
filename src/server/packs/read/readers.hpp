// SPDX-License-Identifier: GPL-3.0-or-later
// Who reads what of the packs: each a function in a file of its own beside this one, entered in the row of its kinds
// (server/packs/kinds.cpp). server/packs/reading.hpp says what one is given, docs/conventions/data-packs.md, "A kind of its own",
// how one is written and what holds it to the generated tables.
#pragma once

#include "server/packs/library.hpp"
#include "server/packs/reading.hpp"

namespace server::packs {

struct Once;  // server/packs/once.hpp

// ---- with the start and with every `/reload`: a part of the Library
void read_loot(const Reading& r, Library& out);          // loot.cpp: tables, predicates, item modifiers, numbers, slot sources
void read_advancements(const Reading& r, Library& out);  // advancements.cpp
void read_recipes(const Reading& r, Library& out);       // recipes.cpp: what is crafted, cooked, cut, forged, brewed
void read_functions(const Reading& r, Library& out);     // functions.cpp: and the tags of them
void read_templates(const Reading& r, Library& out);     // templates.cpp: where each structure template lies

// ---- once, before the world is opened: rows of Once, or what it has beside them
void read_tests(const Reading& r, Once& out);   // tests.cpp: test_environment/ and test_instance/, docs/conventions/game-tests.md
void read_trades(const Reading& r, Once& out);  // trades.cpp: villager_trade/ and trade_set/, docs/conventions/trading.md
void read_paintings(const Reading& r, Once& out);       // paintings.cpp: painting_variant/
void read_variants(const Reading& r, Once& out);        // variants.cpp: what an animal is one of, and where it comes: *_variant/
void read_voices(const Reading& r, Once& out);          // voices.cpp: what it sounds like: *_sound_variant/
void read_archetypes(const Reading& r, Once& out);      // archetypes.cpp: sulfur_cube_archetype/
void read_looks(const Reading& r, Once& out);           // looks.cpp: the patterns and materials of trims, of banners, of pots
void read_songs(const Reading& r, Once& out);           // songs.cpp: jukebox_song/
void read_instruments(const Reading& r, Once& out);     // ...and instrument/
void read_chat_types(const Reading& r, Once& out);      // words.cpp: chat_type/
void read_dialogs(const Reading& r, Once& out);         // ...and dialog/
void read_damage_types(const Reading& r, Once& out);    // damage_types.cpp: damage_type/
void read_enchantments(const Reading& r, Once& out);    // enchantments.cpp: enchantment/ (what one does: enchantment_effects.cpp)
void read_trial_spawners(const Reading& r, Once& out);  // trial_spawners.cpp: trial_spawner/
void read_enchantment_providers(const Reading& r, Once& out);  // enchantment_providers.cpp: enchantment_provider/
void read_transformers(const Reading& r, Once& out);           // transformers.cpp: block_transformer/
void read_block_sounds(const Reading& r, Once& out);           // block_sounds.cpp: block_sound_set/
void read_dispense(const Reading& r, Once& out);               // dispense.cpp: dispense_behavior/
void read_carvers(const Reading& r, Once& out);                // carvers.cpp: worldgen/carver/
void read_generation(const Reading& r,
                     Once& out);  // generation.cpp: what worlds of noise are made by, worldgen/{noise_settings,noise,
                                  // density_function,material_rule,material_condition,multi_noise_biome_source_parameter_list}/
void read_state_providers(const Reading& r, Once& out);  // state_providers.cpp: worldgen/block_state_provider/
void read_placed_features(const Reading& r, Once& out);  // feature_rows.cpp: worldgen/feature/ and worldgen/placed_feature/
void read_world_presets(const Reading& r,
                        Once& out);                 // dimensions.cpp: worldgen/world_preset, worldgen/flat_level_generator_preset
void read_dimensions(const Reading& r, Once& out);  // dimensions.cpp: dimension/ (behind types, noise and biomes)
void read_environment(const Reading& r, Once& out);  // timelines.cpp: world_clock/, timeline/, dimension_type/ (environment.hpp)
void lay_spawns(const Reading& r, Once& out);        // ...and what that makes of what spawns, behind all others
void read_biomes(const Reading& r, Once& out);       // biomes.cpp: worldgen/biome/ (behind all that a biome names: world.hpp)
void read_structures(const Reading& r,
                     Once& out);  // structures.cpp: worldgen/{structure,structure_set,template_pool,processor_list}/

// ---- ...and what of that is a part of the Library, for it goes by the tags (server/packs/of_the_start.hpp): all there is of a
// kind. `jars`: the jar's files alone, whose numbers are their places - of registries that no client is told of the program has
// no names where no pack adds to them.
std::shared_ptr<const trades::Stock> read_stock(const Reading& r, bool jars);
std::shared_ptr<const EnchantmentProviders> read_enchantment_providers(const Reading& r, bool jars);
std::shared_ptr<const BlockTransformers> read_transformers(const Reading& r, bool jars);

}  // namespace server::packs
