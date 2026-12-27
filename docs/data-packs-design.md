# Data packs, whole: the design

What it takes that everything a data pack of 26.3 may hold works on this server - and that a server without one stays as fast, as small and as quick to start as it is.

**What is built of it: the ground (part 3; P0 of part 6), recipes (P2), advancements (P3), what a stack carries by itself (P4), what an enchantment does (P5), what a login tells (P6), trades and what is like them (P7), and the tables of world generation (W0).** How that works is said in `docs/conventions/data-packs.md`, which has the last word. Here is why it is so, what was counted and measured for it, and what is
to come: world generation (part 4) and the other packages (part 6).

How to read it. `item/recipes.cpp:299` is a place in our code as it was on 2026-12-26, below `src/` (`mobs/`, `blocks/`, `entities/`, `items/`, `commands/`, `records/`, `save/`, `login/` and `game.*` are in `src/server/`): the lines have moved, the names hold longer. `packs:`, `engine:`, `loot:`, `land:`,
`dims:`, `show:` before one say which branch had it then; all of them are merged. `Class.method` is a place in the jar, read with `mcgen.py pseudo`. "12 packs" is 12 of 105: those of the 300 most downloaded data packs of Modrinth that had a version for 26.3, parsed on 2026-12-26 and never run.
"Measured" is on a laptop beside other work: good for an order of magnitude, not for a claim.

Contents: 0 What was decided · 1 In short · 2 The inventory · 3 The mechanism · 4 World generation · 5 What a client is told · 6 The packages · 7 What not to do, what differs

---

## 0. What was decided

1. A mistake in a pack at the start: what is small is left out with a line in the log; world generation and dimensions refuse to start (3.7).
2. A pack that is taken out is **forgotten, as in vanilla**: a stack loses the enchantment it does not know, a chunk's biome becomes the default, an entity's variant the first, and that is written back: the pack's return heals nothing (3.6). In memory and on the wire there are only the entries that are there, dense. A number that a file of ours
   may hold is never given to another entry, and a reader of our files asks a table "number on the disk -> number in this run, or gone", which is the identity, and not asked, where nothing has gone. A dimension that is gone: its folder lies there, whoever was in it comes to the world's spawn.
3. **No limit on height below vanilla's own (4064 blocks), and ordinary worlds pay nothing for it.** W7 builds both: a dimension of up to 62 sections keeps masks of one word of 64 bits - the three of vanilla the very same instructions and bytes as today -; a taller one goes a way of its own with four words, chosen once a dimension, not once a
   section. `bench` before and after decides whether it is right.
4. Plugins will be WASM: a handle need not fit a Lua number, so W5 gives the dimension 8 bits of 64 (24 slot, 32 generation, 8 dimension), and nothing in a format stands at sixteen. What limits the number of dimensions then is a thread, rings and memory each: W5 measures and names it, sixteen at the least; the rings between two are made when they
   are first wanted.
5. New entries stand last in a client's lists; world generation takes changed tags from the next start on.
6. The 105 packs are a private test (`.cache/packs/`), never committed. `mcgen.py worldgen` is run once more for W3's oracle, with vanilla's answers to "can this block stand here"; what else runs Mojang's code is asked for first, as ever.

---

## 1. In short

1. **Two moments decide everything.** Vanilla reads 52 registries once, before the world opens, and never again (`RegistryDataLoader.WORLD_REGISTRIES`,
   `DIMENSION_REGISTRIES`); a `/reload` replaces tags, recipes, advancements, loot, functions, templates and the items' default components, nothing else
   (`MinecraftServer.reloadResources`). What is read once is put in its place before a thread that reads it runs: no version, no lock, no copy. Only the second lot needs
   a way to be exchanged.
2. **The jar's data is in the program a second time, as files.** One blob of its JSON, deflated by kind: 273 KB beside a program of 29 MB. `vanilla` becomes a pack of
   `packs::Resources` like any other, and every kind has one reader. Without a pack nothing of it is looked at: no time, no memory. With packs that touch every kind it
   costs some 20 to 40 ms of the start (measured: 4-8 ms to inflate, 11-22 ms to parse all 8266 files).
3. **A kind that no pack touches keeps its generated table; one that is touched is read whole, the jar's files and the packs', into the same rows.** And each reader is
   held to the generator: given the jar's files alone it has to make the generated table, row for row. That is the test of every package, and it needs no Minecraft.
4. **Tables of blocks, states, items and entity types are patched in place; tables of what a pack can add to are reached by a base.** The first never grow and are the hot
   ones: they cost the very same instructions as today. The second cost one load more, outside of the loop. No map, no virtual call, no branch on "is there a pack".
5. **What a reload replaces is a part a kind in `packs::Library`,** immutable, taken over by each game with a pointer. What no row can say - an enchantment's effect with
   a condition, a recipe of a pack's own shape - stands beside the rows, behind one bit test where the rows are asked, and is worked out by the evaluator of loot
   tables.
6. **Numbers: the jar's stay what they are, a pack's come behind them** in the order the world first saw them, and the world keeps their names (`world.json`). So every
   file we write goes on holding numbers. What a pack that is gone had brought is gone; its number is given to nobody else.
7. **A reload is one switch for the whole server.** A worker makes the new parts and a list of patches; then one game takes the floor, every game
   stands, the workers are parked at the end of a task, the patches are written, each game is given the library, and all go on. A pause of some tens of milliseconds,
   where vanilla stands for as long as it reads.
8. **World generation gets no second interpreter.** It already is one: rows and the code that walks them. A pack's density functions, features, structures and rules are
   compiled into the same rows as the world is opened. What is missing is the compiler, in C++, a dozen limits that are too small, and an upgrader for old templates -
   without that the packs' structures are worth little, for of 1971 templates looked at 60 are of this version.
9. **Dimensions become a table made at the start:** the three with the numbers they have, sixteen and more in all, a thread each, as high as vanilla's.
10. **Order: the ground alone, then tags, then everything beside everything.** After tags, advancements and structures 57 of 105 packs are whole, after recipes,
    enchantments, what a login tells and trades 79, after features and biomes 92, after noise 96. Sixteen packages, some 32 000 lines without tests.

What was said to be hard when only functions and loot tables were read, and what became of it:

| Said | Here |
|---|---|
| Have the generator pack `data/` into one blob and make `vanilla` a real pack | Yes (3.1): 273 KB in the program, nothing at a start without packs |
| Ids are constants; a pack's entries go behind the jar's | Yes (3.2), and they are kept with the world, which vanilla need not do |
| Tags in hot tables need a set a library | No (3.4): one set for the process, changed while all stand. A set a library would cost a load at each of some 190 lines that read those tables, most of them in a tick |
| The login burst and the tags are fixed blobs | Made at the start from `WorldInfo`, the tags again at a reload that changes one; a login looks at it once, behind a mutex (5) |
| Recipes and advancements are numbered by place, in arrays of fixed size in each player | Sizes at run time; on disk by name (6, P2, P3) |
| World generation runs generated programs, dimensions are `constexpr` | Rows made at the start (4) |
| `Library` becomes one shared part a kind | Yes (3.3) |

---

## 2. The inventory

### 2.1 When vanilla reads what

`WorldLoader.load`: the tags of the built-in registries; then `WORLD_REGISTRIES` (51); then `DIMENSION_REGISTRIES` (1: `dimension`); then the world's own data; then
`ReloadableServerResources.loadResources`; last `updateComponentsAndStaticRegistryTags`. A `/reload` (`MinecraftServer.reloadResources`) reads the tags of **every**
registry again (`TagLoader.loadTagsForExistingRegistries` over all layers), then the eight reloadable registries, the functions, and has the templates forgotten
(`StructureTemplateManager.onResourceManagerReload`). An element of a world registry is never read twice; its tags are. An error anywhere in a registry is fatal: at a
start vanilla ends, at a reload it keeps what it had.

`packs` has the folders of all of them in one table with their moment (`packs:server/packs/kinds.cpp:17-83`), and a warning for those nobody reads. "Told" below is what a
client learns; the 32 registries of `RegistryDataLoader.SYNCHRONIZED_REGISTRIES` go out in the configuration phase.

### 2.2 Read with the start and with every reload

| Kind (files in the jar) | Told | Ours: tables, and who reads them | Fixed at compile time | Packs with it / that change the jar's |
|---|---|---|---|---|
| `function`, `tags/function` (0) | - | done: `packs::Library` | - | 65 / - , 56 / - (19 976 files) |
| `loot_table` (1447) | - | `loot.hpp`: `server/items/loot.cpp`, `trades.cpp`, `maps.cpp`. Packs' own and changed ones: done in `loot` (`loot:server/items/loot_level.hpp:74-80`) | rows of the jar's name item sets, enchantments and entity tags that are baked | 49 / 12 (5896) |
| `predicate` (3), `item_modifier` (0) | - | done in `packs` and `loot` | - | 32, 30 / - (2942) |
| `context_int_provider` (26), `context_float_provider` (4), `slot_source` (0) | - | read with the loot tables | - | 3, 2, 3 |
| `recipe` (2042) | `update_recipes`: what each cooker, the smithing table and the stonecutter take; a book shows displays by number | `recipes.hpp`: `item/recipes.cpp` alone, 57 reads. `recipe_book.hpp`: `server/records/recipe_book.cpp` alone, 38 lines. The packet is a blob (`server/game.cpp:281`) | a book is 2048 bits (`records/recipe_book.hpp:36`, `recipe_book.cpp:111`), its file refuses another count (`:126`); `static const Index` (`item/recipes.cpp:37`); `constexpr kLearnableRecipes` (`recipe_book.cpp:74`) | 18 / 5 (3947) |
| `advancement` (1866, 4045 criteria) | `update_advancements`, a player at a time | `advancement_tables.hpp`: `records/advancements.cpp` alone. `criteria.hpp`: `records/conditions.hpp` alone | `State` a player: arrays by count, 34 KB (`records/advancements.hpp:145-174`); 8 trees, `u8 trees`, 64 triggers (`:158`); `which[89]` (`conditions.hpp:228`). A trigger is code (58), and `heard()` is a bit test | 37 / 4 (6641) |
| `structure/*.nbt` (some 1500) | - | `worldgen_templates.hpp`: `worldgen/template.cpp` alone, 23 reads; loose ones: `land:worldgen/template.hpp:64` | - | 40 / 9 (15 467) |
| the items' default components (no files: `DataComponentInitializers.build`) | the items' own, with tags by name | `item_defaults.bin` (`proto/static_data.cpp:27`), and flags worked out of them: `kFireProof`, `kExplosionProof`, `mining::kBlockSets` | flags follow what these name: `damage_resistant` 2 tags of damage types, `tool` 16 of blocks, `repairable` 16 of items, `equippable` 4 of entity types, `blocks_attacks` 1 | with the tags |
| tags of every registry (883) | `update_tags`: of the synchronized and the built-in ones (`RegistrySynchronization.networkSafeRegistries`) | 2.5 | 2.5 | 75 / 31 |

### 2.3 Read once: what is not world generation

| Kind (files) | Told | Ours | Fixed at compile time | Packs with it / change |
|---|---|---|---|---|
| `enchantment` (43) | whole | rows by effect, each read at one place: `item/combat.cpp:40-210`, `item/ammo.cpp:26,182,203`, `item/tool.cpp:57-221`, `items/loot.cpp:162-208` (weights, costs, sets), `item/recipes.cpp:299-340,530,977`. A level is asked at some 40 places in 16 files (`item/stack.hpp:145`) | `u8 level[kCount]` (`item/recipes.cpp:299`, `item/components.cpp:253`); 11 places name one (`kBindingCurse`: 6) | 10 / 1 (152) |
| `enchantment_provider` (7) | - | folded into the mobs' and raids' tables (`mobs/raids.cpp:368-374`) | by code | 0 |
| `damage_type` (51) | whole | `damage::kTypes`: `entity/damage.hpp:39-40`, `entities/damage.cpp:1494-1568`, `commands/command.cpp:837,1298` | 36 of 64 tag bits used; code names 48 of the types | 7 / 0 (60) |
| variants of wolf, pig, cow, cat, chicken, frog, zombie nautilus (34), their sounds (16) | whole; the first without their conditions | `entity/variants.hpp:30-65`, `mobs/interact.cpp:241-264`, `mobs/mob_animals.cpp:120-164`, `mobs/mob_wolf.cpp:123,200`, `mobs/ageable.cpp:275`, `worldgen/mobs.cpp` | `static_assert`s on the counts (`worldgen/mobs.cpp:31-34`); biome to variant by arrays of 67 (`mobs::kFrogVariantOf`) | wolf 3, the others 1 or 2 |
| `painting_variant` (51) | whole | `entities/hanging.cpp:618,670` | - | 3 / 0 (30) |
| `jukebox_song` (22), `instrument` (8) | whole | `item/food.cpp:360-381`, `item/codec.cpp:1094-1095`, `items/loot.cpp:514` | - | 2, 0 |
| `trim_material` (11), `trim_pattern` (18), `banner_pattern` (43), `decorated_pot_pattern` (23) | whole | as numbers only: `item/components.cpp:325,929-951`, `item/codec.cpp:209,1109,1225-1258`, `item/recipes.cpp:463,599` | bounds by count | 1, 2 (110 files), 0, 0 |
| `chat_type` (7) | whole | `server/chat.cpp:106-120`, `commands/commands.cpp:2336-2363`, `records/teams.cpp:247-249` | seven named by code | 0 |
| `dialog` (3) | whole | `show:item/dialog.hpp` reads and writes every shape of one | - | 11 (66) |
| `sulfur_cube_archetype` (12) | whole | `mobs/mob_sulfur_cube.cpp:63-85,185,269` alone | - | 0 |
| `block_transformer` (3) | whole | `items/transformers.cpp` alone | ported rules only | 0 |
| `villager_trade` (391), `trade_set` (68) | - | `items/trades.cpp:20-109` alone | 15 professions by 5 levels, by code | 4 (136), 0 |
| `trial_spawner` (28) | - | `blocks/trial_config.cpp:135-144` alone | - | 1 (230) |
| `world_clock` (2), `timeline` (4) | whole; a timeline without what clients have no use for | `server/clock.cpp` alone, 26 lines | `Clock clocks[kClocks]` (`server/clock.hpp:39`, `game.hpp:6069,6295`, `save/world_info.hpp:95`) | 0, 2 |
| `dimension_type` (4) | whole | `dimension::kTypes`: 13 reads in 4 files, `type_of` in some 50 lines more | `consteval dimension_types_fit` (`world/dimension.cpp:26`), `mobs/spawn_rules.cpp:127` | 9 / 6 (18) |
| `test_environment`, `test_instance` (1, 1) | whole | built (`docs/conventions/game-tests.md`) | - | 0 |

### 2.4 Read once: world generation

None of it is told to a client but `worldgen/biome` (climate, effects, attributes) and `worldgen/block_state_provider`.

| Kind (files) | Ours: rows, and who walks them | Limits | Packs with it / change |
|---|---|---|---|
| `worldgen/biome` (67) | lists by biome in many tables: `ft::kBiomeFeatures[biome][step][word]` (`worldgen/feature.cpp:200,1768`), `wg::kBiomeTemperature`, `spawning::kSpawns` (`mobs/spawning.cpp:52,66`), `kCreatureChance` (`:485`), `mobs::kVillagerOf`, `kClimate`, `kFrogVariantOf`, `ft::kBiomeMeal` (`blocks/trees.cpp:407`), `criteria::kBiomeFirst` | sets are `u64[2]` (`worldgen/placing.hpp:39`, `structure.cpp:20`, `structure.hpp:64`, `feature.cpp:1756`, `Preset::biomes`); bits on the wire (`world/chunk_codec.cpp:110`); `static constexpr kBiomes` (`material.cpp:128`) | 8 / 6 (651, of them 400 the jar's) |
| `worldgen/feature` (240), `placed_feature` (273), `block_state_provider` (8) | `ft::`, 274 reads of its arrays in 12 files, 136 of them `feature.cpp`. All 58 types are ported | what stands where (`survive.hpp`, `shape.hpp`) is known for the blocks the jar's data names; for all others the game knows it (`blocks/block_updates.cpp:696`) | 20 / 7, 22 / 9, 2 (5249) |
| `worldgen/structure` (52), `structure_set` (21) | `st::`, 71 reads in 9 files. All 16 types are ported, and of three placements two (`dimension_origin`, which no file of the jar uses, is not) | `static_assert(kStructureCount <= 64 && kSetCount <= 32)` (`structure.cpp:94`); `u64 enabled_` (`structure.hpp:115`), `WorldInfo::structures` (`save/world_info.hpp:127`; `world.json` has names); `u8 structure` in a chunk's boxes (`world/chunk.hpp:157`) | 35 / 14, 33 / 16 (1247) |
| `template_pool` (245), `processor_list` (40) | `jg::`: `jigsaw.cpp` alone, 33 reads; processors: `template.cpp` | names without a namespace (`land:worldgen/names.hpp`) | 36 / 4, 27 / 1 (3331) |
| `noise_settings` (7), `noise` (64), `density_function` (55) | `wg::`, 102 reads in 11 files; a row of `kPresets` is all of a dimension's noise (`worldgen/terrain.hpp:33-78`) | 18 caches (`kCacheCells`: `density.hpp`, `cells.hpp`), 8 interpolated functions (`CellPlans::kMostInputs`), 2 ore veins (`CellPlans::kVeins`: with more a preset goes the plain way). (Noises, trees and rules have none since W0) | 11 / 9, 10 / 4, 10 / 6 (1245) |
| `material_rule` (42), `material_condition` (8) | `material.cpp` | as above | 5, 1 (68) |
| `carver` (4) | `kCarvers`, one list a preset: "every biome of a preset has the same" (`carver.cpp:289`) | that | 7 (37) |
| `multi_noise_biome_source_parameter_list` (2) | `kClimate[8024]`: `climate.cpp` alone, 20 reads | `kMaxLevelHeight` 384 (`climate.cpp:414`) | 2 |
| `world_preset` (7), `flat_level_generator_preset` (9) | what `level-type` may be (`save/world_setup.cpp:36-60`) | two of them | 1, 0 |
| `dimension` (0) | `server/dimensions.hpp:46-57`, `kDimensionCount` 53 times, `kDimensions[` 52 times | 4.6 | 7 (10) |

### 2.5 Tags

| Registry | In the jar | Asked by the jar's code | Packs with it / that change the jar's |
|---|---|---|---|
| block | 300 | 196 | 45 / 13 |
| item | 236 | 94 | 23 / 4 |
| `worldgen/biome` | 86 | 16 | 35 / 8 |
| `villager_trade` | 73 | none: trade sets name them | 4 / 0 |
| entity_type | 49 | 39 | 23 / 2 |
| damage_type | 36 | 32 | 10 / 7 |
| `worldgen/structure` | 33 | 3 | 18 / 10 |
| enchantment | 22 | 7 | 12 / 7 |
| banner_pattern 11, fluid 10, game_event 5, potion 5, timeline 4, and eight more | 48 | the first four nearly all | dialog 6, the others 0 to 2 |

(Asked by code: constants of `BlockTags` and its like that a class names which is not there to write the jar's data. The others are asked by data: recipes, loot, structures, enchantments.)

Changed most: `bypasses_cooldown` (7 packs), `curse` (5), `soul_fire_base_blocks`, `bypasses_armor`, `bypasses_enchantments`, `no_knockback` (4), `base_stone_overworld`,
`treasure` (3), then `climbable`, `nylium`, `flowers`, `mineable/pickaxe`, `animals_spawnable_on` and the like (2 each).

327 of the 883 are read by the generators that write our tables, and are gone in what they write - `tagged()` (`tools/mcgen/gen.py:902`), and a function of the kind in
`gen_damage.py:268`, `gen_features.py:182`, `gen_game.py:2385`, `gen_mining.py:1170`, `gen_mobs.py:2605`, `gen_structures.py:564,836`, `gen_worldgen.py:689`. Where they
went:

- **Bits a state**, tables of 35 723 bytes: `state::kFlags` (motion blocking), `kHooks` (#fire), `kRandom` (#snow), `kRedstone`, `kConnect` (#fences, #walls,
  #shulker_boxes), `kWallAbove`, `kSupport` (2 bytes, 16 rules), `kGrow`, `kHolds`, `kTree`, `kStand`, `kFluidFacts`; `physics::kState` with `kMaterials[32]`;
  `spawning::kState`; `path::kState`, `kFloor`, `kWalk`; `wg::kHeightmaps` and the sets of `worldgen_state_sets.bin`. Some 190 lines of ours read them.
- **Bits a block, an item or a type**: `fire::kOdds`, `mining::kBlockSets[17]`, `ItemInfo::flags`, `combat::kTypeSets`, `damage::kEntity[].flags`, `riding::kRows`,
  `game_event::kRows`, and `damage::kTypes[].tags`.
- **Sorted lists**, some hundred of them, asked with `base::among` (`base/among.hpp:13`; 49 lines in 26 files), and rows that are lists: ingredients
  (`recipe::kIngredientItems`), `criteria::kSets`, `loot::kItemSets`.
- **Facts of loaded chunks**: `fill_section_masks`, `count_random_ticks`, `prime_heightmaps` (`world/chunk.cpp:66,131,86`) keep what the state tables said when the chunk
  came.
- **Tags held equal**: the generator dies where two tags it treats as one are not the same (`gen.py:2354,2363,2398`: stems and crops, the chorus flower and its plant), or
  a tag is not a class (`#speleothems`). In a world with packs they come apart.

And 178 are mentioned in our C++, some only in a comment. By their names tags are asked for in two places: `registry_has_tag` (`item/components.cpp:400`) and
`tag_members` (`commands/command_args.cpp:304`) each unpack `tags_body()` once and keep it for good.

### 2.6 Where a number is fixed

- **Counts.** `reg::<registry>::k...` of the registries a pack can add to: 204 uses in 46 files. Most are bounds (`item/components.cpp:903-951`, 30 of them) or names
  (`item/codec.cpp:197-209,1094-1109`). Arrays by such a count stand in 12 lines: two of enchantments, five of clocks, five in `worldgen/material.cpp:131-137,416,443`.
- **`switch` over the numbers of such a registry: none.** Code names single entries in some 70 places - variants 20, clocks 18, enchantments 11, chat types 9, biomes 9 -,
  and damage types everywhere.
- **`static_assert`s a pack makes false:** `worldgen/structure.cpp:94`, `material.cpp:441`, `cells.cpp:270`, `climate.cpp:414`, `worldgen/mobs.cpp:31-34`,
  `records/recipe_book.cpp:111`, `records/advancements.hpp:158`, `mobs/spawn_rules.cpp:127`, `blocks/trees.cpp:110`, `world/dimension.cpp:35`, `save/world_info.hpp:88`,
  `server/dimensions.hpp:55`, `entity/store.hpp:81`.
- **Numbers in files.** Biomes in chunks (`u16`, and one beyond the count refuses the chunk: `world/chunk_io.cpp:387`), whatever a stack's components name, variants of
  entities, structures in a chunk's boxes (`u8`), recipes of a player as bits. By name already: structures in `world.json` (`save/world_setup.cpp:97`), loot tables of
  containers, criteria (a hash of both names).

### 2.7 What packs are, and what each package makes whole

"Whole": every kind of file the pack has is read. (That a stack can carry a component of its own, P4, is inside other files and not counted.)

| Behind | Used by | Whole then | By downloads |
|---|---|---|---|
| `packs` + `loot`: functions, loot, predicates, modifiers, numbers | 88 | 15 | 30 % |
| P1 tags | 75 | 27 | 32 % |
| P3 advancements | 37 | 37 | 37 % |
| W1 + W2 structures and templates | 41 | 57 | 51 % |
| P2 recipes | 18 | 63 | 52 % |
| P5 enchantments, damage types | 12 | 66 | 59 % |
| P6 what a login tells | 16 | 77 | 63 % |
| P7 trades, trials | 4 | 79 | 65 % |
| W3 features, biomes | 22 | 92 | 83 % |
| W4 noise | 12 | 96 | 88 % |
| W5 + W6 dimensions, their types, timelines | 9 | 105 | 100 % |

What is inside them, as far as it steers the work:
- **Advancements** are mostly a way to run a function: triggers `tick` (22 packs), `inventory_changed` (19), `location`, `player_interacted_with_entity`, `impossible`
  (16), `using_item` (11); rewards: a function (29), experience (10), recipes (8), loot (3).
- **Structures** are jigsaws (922 of some 930), placed by `random_spread` (32 packs; rings 4). Pool elements: single, feature, legacy_single, empty, list. Processors:
  rule 27, capped 8, protected_blocks 7.
- **Components on packs' items:** consumable 7, damage_resistant 6, equippable 5, food 4, tool 3, use_cooldown 3. A stack here cannot carry these (P4).
- **Enchantments:** run_function (8 packs), all_of (7), location_changed (5), attributes, tick, post_attack (4).
- **Terrain** (16 settings with noise in 10 packs): 11 end in `add(..., beardifier)` as the jar's do; up to 15 interpolated functions, 51 caches, 54 noises, 250 to 650
  rows without splines' points. Heights: 576 (lithosphere), 448 (terralith), 2032 (one pack).
- 23 packs have overlays for this version, 3 a filter that takes something of the jar's away.

---

## 3. The mechanism

### 3.1 The jar's data, as files

`tools/mcgen/gen_vanilla_pack.py` writes `vanilla_pack.deflate`: for each kind the names and the compact JSON of its files, deflated as one piece, and an index in the header (kind, place, two lengths, count). Without the structures' NBT (2.6 MB deflated): those are rows already, and a template of a pack never needs the jar's. It is a generated file
as the others: in the lock - by what it unpacks to, for no two machines' zlib deflate alike -, not in git.

- `Resources` pushes `vanilla` like any pack (`packs/own.*`), and inflates a kind when the first file of it is read. The plain rule "the last of the stack counts" is all there is, and a filter over `vanilla` works by itself.
- `Resources::touched(kind)`: whether any pack but `vanilla` has a file there, a filter took one, **or a tag may have other members now that files of the kind name** - a changed `#planks` changes the jar's recipes. Which tags the files of a kind name is known to the generator, and it writes the list. It is the question "keep the generated table?", and asking too
  often costs only the milliseconds below.
- **With no pack on, `Resources` is not even made**: not a page of the blob is read.

Cost, measured with libdeflate and yyjson in a program of its own: 273 081 bytes; all kinds inflated 4.2 to 8.1 ms, all 8266 files parsed 11.5 to 21.6 ms, walked 5 to 9
ms (172 569 values). By kind to parse: advancements 4-6, recipes 1.4-5, loot 2-5, world generation 2-4, tags 0.4-0.7. Loot reads the blob: 632 KB of the same tables as
tags went for it.

### 3.2 Numbers

Vanilla sorts a registry by `Identifier.compareTo` (path, then namespace: `ResourceManagerRegistryLoadTask.load`), so a pack's `foo:apple` moves everything behind it by
one. It can afford that: its files hold names. Ours hold numbers, and our code has the jar's as constants. So:

- **The jar's entries have the numbers they have** (`reg::X::kFoo` stays a constant). **What packs add comes behind, in the order the world first saw it;** entries first
  seen together in vanilla's order.
- The world keeps the names of those: `world.json`, `"registries": {"minecraft:enchantment": {"jar": 43, "names": ["foo:vein_miner", ...]}}`, with how many the jar had when it was written. They are read ahead of the world and written before a file holds one of them. **A number on the disk is never given twice.** In memory the entries that are there stand
  dense; where one before them has gone, a table leads from the number on the disk to the one of this run.
- An entry of the jar's that a pack replaces keeps its number. So does one that a filter takes away: it has no name then, and is had by nobody. One whose file is there and *wrong* keeps its number and its name, and does nothing (3.6).
- Numbers are taken from the names of the files, before any file is read: readers may refer to each other in any order. What is written out inside another file (a feature
  in a placed one) has none.
- `proto/registries.hpp`: a `Registry` a registry - names, count, how many are the jar's -, `constinit` with the jar's. `reg::X::kCount` stays the jar's
  count (for tables of the jar's rows); `reg::X::count()` is how many there are, and replaces it wherever a number from outside is checked. `reg::find(registry, name)`.
- **Left by the jar's count, on purpose**, for the tables are the jar's and whoever makes them longer writes these lines anyway: clocks and timelines (`server/clock.cpp`, `kClocks`: arrays in games and in `world.json`; W6), what a structure's mobs are drawn from (`worldgen/mobs.cpp`; W3, P6), `worldgen::structure_*` and the byte a chunk's
  box has for its structure (W1), dimensions (W5: a player's and a map's file have an index, not a number of `reg::dimension`), biomes as `u64[2]` (W3).
- A client numbers what it is sent in the order it is sent (`NetworkRegistryLoadTask.load`: `registerElements` in the packet's order), so our order is as good as
  vanilla's. What a player may notice: a pack's enchantment, painting or trim stands last in a list, not between the others.

### 3.3 Four ways to keep a table, and which takes which

| Way | For | A read costs | Who may read while it changes |
|---|---|---|---|
| **A. In place** | tables by state, block, item, entity type, fluid, game event: registries of the program, which never grow | nothing: the same instructions, the same address | nobody: all stand (3.5). At the start: no thread runs |
| **B. By a base** | tables by an entry of a registry that a pack can add to (enchantments, damage types, variants, biomes, structures, ...), and all rows of world generation | one load of a pointer; the compiler takes it out of a loop. Counts likewise | set before the threads start. A few follow tags (below) and are changed as A is |
| **C. A part of the library** | recipes, advancements, tags by name, loot, functions, templates | the library's pointer and the part's: two loads, at places that are asked by an action, not by a tick | anybody: a game reads the one it has until it takes the next (`shared_ptr` a part) |
| **D. Beside the rows** | what the row's shape cannot say: an effect with a condition, a criterion with an unusual predicate | one bit test where the rows are asked, false without packs | as B or C, by the kind |

Measured on the code of a small file (GCC 16, `-O3 -march=x86-64-v3`): in place, a single read is 5 instructions and a loop 17, as with a constant
table. By a base: 6 and 18. By a thread's own pointer: 7, and only if it is `constinit thread_local`, else a call to its guard. One thing a constant table has that a
writable one has not: in a loop that stores bytes the compiler must think that a store may have changed the table, and reads the row or the count again. Where the row
stays the same, take it into a local ahead of the loop. (An index an element: 11 instructions either way.)

**A in detail.** The generator writes `extern constinit T kX[N];` in the header and the definition once, in `live_tables.inc`, which `proto/live.cpp` includes, in a
section `live_tables`. Not `inline`: GCC 16 under LTO drops the section of an `inline` variable, and the table lands among everybody's data (tried with both
compilers). No linker script: of a section whose name is a C identifier the linker says itself where it begins and ends (`__start_live_tables`, `__stop_live_tables`), and one
object in it that wants a page of its own has it begin on one; what shares the last page stays writable. `base/live.hpp`:

```cpp
struct LivePatch { void* at; const void* with; u32 bytes; };
// All that read stand, or none runs yet. apply() keeps what was there; undo() puts the program's own back, last first.
class LiveTables { public: void apply(std::span<const LivePatch>); void undo(); ... };
```

Outside of these two the pages are read-only (`mprotect`; Windows: not guarded). Pages nobody wrote stay the file's: no memory. What is changed is private, 4 KB a page;
if every table of 2.5 changed, 0.65 MB. As built, counted in instructions over every file that reads one of the 28 tables: 0 for most, +0.9 % for the path search
(`ai/path_type.cpp`, `walk_nodes.cpp`), +0.7 % for `region.cpp`, -0.2 % for collisions.

**B in detail.** `jar::kTypes[51]` stays `constexpr`; beside it `extern constinit base::Rows<Type> kTypes;` - where the rows are and how many - with the name the table had, so
that `kTypes[i]`, `std::size` and a range-`for` compile unchanged. What does not is found by the compiler: constant
expressions over them (`mobs/spawning.cpp:47,55`, `mobs/spawner_cats.cpp:25`, `item/food.cpp:378`, `server/clock.cpp:175`). The array a pack makes is owned by
`WorldInfo`. Rows are read once, but what some of them say of tags is not: which damage goes through armor, what an enchantment may be put on, what a trade set draws
from, a banner pattern's items, the timelines of a dimension type. So the bases lie in the section of A as well: a reload that touches such a tag makes that array anew,
and the patch is the pointer. World generation's bases are never patched. **It is no pointer chase:** the base is a word of the program beside its count, in a line of the
cache that hardly changes; where `lea table(%rip)` stands today, `mov base(%rip)` stands then, once a function. And what a tick asks for each entity of such a table, the
game keeps itself: `type_of(kDimensions[dimension_])` (25 lines, two loads one behind the other today) becomes a row of the `Game`'s own, and the parts of C that events
ask often - the criteria by item and by biome - are plain pointers in the `Game`, set as it takes over.

**C in detail.** `packs::Library` keeps `version` and becomes a set of parts: `functions`, `loot`, `tags`, `recipes`, `advancements`, `templates`, each a `shared_ptr` to
something immutable, and null where the generated tables hold. A reload that changes no recipe hands the old part on: its number stays, whoever caches by it keeps its
cache. The item layer, which knows no game, finds recipes and tags as it finds patches: a `constinit thread_local` pointer beside `item::t_patches`
(`item/components.hpp:171`), set by each game at the switch.

**What is worked out at first use** has to be made of what holds then: `item/recipes.cpp:37`, `mobs/spawning.cpp:47-63` (constexpr), `worldgen/climate.cpp:310`,
`material.cpp:155`, `item/food.cpp:378`, the default components in `item/codec.cpp:2033`, the names of tags (2.5). Each goes into the part it belongs to.

**Which table goes which way**, by header (`src/proto/gen/v777/`). What the ground has made of it stands in `BASES`, `LONGER` and `IN_PLACE` of `tools/mcgen/gen_live.py`; the package named fills it or, for world generation, enters it there.

| Header | Tables | Way | By |
|---|---|---|---|
| `block_data.hpp` | `state::kFlags`, `kHooks`, `kRandom`, `kRedstone`, `kConnect`, `kWallAbove`, `kSupport`, `kGrow`, `kHolds`, `kTree`, `kStand`, `kFluidFacts`; `fluid::kFlags` | A | P1 |
| | shapes, light, occlusion, signals, sounds | as they are: no file says them | - |
| `block_info.hpp`, `items.hpp` | `fire::kOdds`' flags, `ItemInfo::flags`; the lists (`sculk::kReplaceable`, `attached::kSand`, ...) | A; bitsets | P1 |
| `physics.hpp`, `mining.hpp`, `steps.hpp`, `poi.hpp`, `game_events.hpp` | `kState`, `kMaterials`; `kBlockSets`; the lists and flags | A | P1 |
| `mobs.hpp` and its like | `path::kState`, `kFloor`, `kWalk`; foods and lists | A; bitsets | P1 |
| | by biome: `kVillagerOf`, `kClimate`, `kFrogVariantOf`; minds, goals, memories as they are | B | W0, W3 |
| `spawning.hpp` | `kState`; `kSpawns`, `kEntries`, `kCosts`, `kCreatureChance`, `kOverrides` | A; B | P1; W0, W3 |
| `combat.hpp`, `damage.hpp`, `effects.hpp`, `riding.hpp` | sets and flags by entity type; `damage::kTypes`; the rows of the enchantments' effects | A; B; as they are, and D beside them (below) | P1; P0, P5; P5 |
| `food.hpp` | songs, instruments; foods by item as they are, their overrides by P4 | B | P6 |
| `loot.hpp` | `kItemSets`, `kEnchantable`, `kRepairable`; `kEnchantments`; tables: the row until it is touched, then `loot`'s evaluator | A; B; C | P1; P5; P0 |
| `recipes.hpp`, `recipe_book.hpp`, `advancement_tables.hpp`, `criteria.hpp` | all | C | P2, P3 |
| `trades.hpp`, `trials.hpp`, `timelines.hpp`, `dimension_types.hpp`, `registries.hpp` (names and counts) | all | B | P7, W6, W5, P0 |
| `worldgen*.hpp` | all but the tables by state | B | W0 |
| `blobs.hpp` | tags, registry data, `update_recipes`: frames made of the parts | C | P0, P1, P2 |

**A base only where a table is indexed by an entry's number** (decided 2026-12-27): `damage::kTypes[type]`, `loot::kEnchantments[e]`, `painting::kVariants[v]`, `kSpawns[biome]`... These a pack
makes longer. The lists that say which enchantment has an effect - `combat::kDamage`, `kProtection`, `kIgnites` and their like, some thirty, walked at every hit - stay constants, unrolled as they are: a pack's enchantment never comes
into them. It is way D whole: one word of bits says of each of the 31 components whether any enchantment of a pack has it, and a hook asks its bit. **Where a pack replaces one of the jar's, or a filter takes it away, the bits of the components it had are set
too, and a hook whose bit is set does not walk its rows at all but goes to the general evaluator, for all enchantments there are**: so a replaced one has lost its rows, and nothing is asked twice. Without such a pack that is one test at a hook (P5: `if (UNLIKELY(beside::components & kBit)) return ...`), and the evaluator is held to
the rows by the oracle of P5 anyway.

### 3.4 Tags

- **By number, for the program:** `tag::block::kFences` is a number the generator gives to every tag the jar has; its members are a bitset, 168 bytes for blocks, 208 for
  items, 24 for types - 50 KB, 49 KB and 1 KB in all, in place. A question is `(set[tag][block >> 6] >> (block & 63)) & 1`: one load more than a bit of a state, and no
  more than a comparison of `among`. A pack's new tags have a name only.
- **By name, for whoever reads a name:** the part `Tags`: of every registry the tags, sorted, each its members in the tag's order - which counts: item lists of recipes,
  trades and the client's packet have it. Both users of `tags_body()` ask it. Without packs it is made of `tags.bin` when a name is first asked for, as today; the
  generator adds the registries no client is told of (structures, trades).
- **What was baked is derived again.** For each table of 2.5 the generator writes rows `{table, mask, tag, how}` (`how`: any state of the block; or a rule with a name,
  where a state decides) into `tag_bits.hpp`, and `derive_tag_bits(tags) -> patches` runs them: only over the blocks whose membership changed. A unit test clears the bits
  of every table and derives them from the jar's tags: they have to come back to the bit. `tagged()` in all generators becomes one function that writes down who asked for
  what; a tag that is asked for and has neither a row nor a bitset fails the generation.
- **Lists asked with `among`** become the bitset; their users change by name, some 49 lines.
- **Tags that were one come apart:** where the generator holds two equal, the code asks each. `kSupport` has 16 bits, all in use: with equal tags apart it becomes
  bitsets, asked when a neighbour changes, not in a loop.
- **Physics' materials:** 32 of 32 are used, five bits of `physics::kState`. A pack that makes chains climbable needs a 33rd. `kState` becomes `u16` (8 bits of material):
  36 KB more, the same number of loads. To be measured (`bench phys`); if it costs, material 31 is "ask the side table" instead: one comparison at the 17 places that read
  a material.
- **Item facts** follow from the default components, which name tags: `ItemInfo::flags`, tool rules, `loot::kRepairable` are rows of the same derivation.
- **Loaded chunks:** the patch list says which states changed. A game walks its chunks: a section whose palette has none of them is left (some microseconds a chunk); of
  the others the masks, the random-tick counts and the heightmaps are made again (`world/chunk.cpp:66-170`). A chunk that a worker handed back before the switch and
  nobody has adopted yet carries the number of the tags it was read by, and is looked at as it comes in. Vanilla goes on with a section's old counts until it is loaded
  anew; nobody will see the difference.
- **Worked out once, of the tags of whoever asked first**, and wrong after a reload: `blocks/hives.cpp` `inhabits` (`#beehive_inhabitors`), `mobs/mob_hoglins.cpp` `repels_hoglins`. P1 makes them sets like the others.
- **What P1 finds built:** the tables in place (`IN_PLACE` in `gen_live.py`), `base::LiveRows` for the patches, `Library::tables` to hang them in - the start and the switch put them there -, `Packs::take_over` for the facts of chunks, a number for each set of tags (`proto::Tags::number()`), and the client's frame.
- **World generation keeps the tags it started with** until the server is started again (4.2).

### 3.5 The switch

What a reload replaces, in one go for the whole server (`docs/conventions/data-packs.md`, "The switch").

1. A worker reads: a `Library` whose untouched parts are the old ones, and in it the patches of the tables (`Library::tables`). A mistake: "Reload failed; keeping old data", as in vanilla.
2. The overworld's game takes it at the top of a loop and has all games stand by (`server/floor.hpp`, "All of them at once"): in the middle of nothing, so that no line is under way in any dimension, and none begins by the old and ends by the new. One that is at something long is not waited for at one go: all stand for a quarter of a second at the
   most, go on, and stand for twice as long the next time. When ten seconds have gone by nothing has happened yet: the reload fails and says so.
3. Where tables change it parks the workers: `WorkerPool::stand()` sets a flag that a worker looks at ahead of a task (one load), and waits until all have said that they stand. The longest task of a running server is an area of 16 chunks being decorated, some 25 ms (4.6 M cycles a chunk); a search (`/locate`) is cut into tasks of five.
   Games stand first, workers second: a standing game goes on taking what workers hand back (rule 2 of the floor), so no worker waits for ever.
4. What the last reload changed is taken back, and what this one does is put in.
5. Each game is given the library, one after the other: a pointer.
6. All go on. **The first thing each game does as it goes on, before it ticks or answers again,** is to take over: its thread's pointers, the facts of its chunks (P1), what its players are told (5). So all games work at once, and a command that needs another dimension waits for that one's next safe place, which
   lies behind this. The overworld's tick runs `#minecraft:load`.
7. The hub hears of it, and only then is it what the server has: which packs are on, what `world.json` says of them, what whoever logs in is told of the tags.

**At the start** there is nobody to stand. `read_packs`, ahead of `open_world`, takes the numbers, then the tags, for every other reader resolves its sets by them, then reads what is read once, then what a reload reads; the pool's threads are there and have had no task yet. An import finds a pack's entries by name, for they have numbers by then.

**Who else reads tables of way A and B:** nobody. The hub passes players' files on as bytes and names nothing of `item::`, `world::` or `gen::`; the reactors read the version's name and ids of packets. `tools/ci/checks.sh` looks after it.

**Tested** by three threads that are games and three that are workers, which read a table all the time while one of the games changes it two hundred times (`tests/unit/packs/standstill_test.cpp`): ThreadSanitizer sees nobody read it meanwhile.

How long it takes: all stand for the longest task and the patches. Then one loop of each game is longer: if states changed, by a look at the palettes of all its sections (60 000 chunks have 1.4 million: an estimate of some tens of milliseconds, measured nowhere yet), and by what each player is told, where the large frames are one for all.

### 3.6 What becomes of what is gone

Vanilla forgets: a stack loses the enchantment it does not know and keeps the rest (`TagValueInput.read` keeps `partialValue`), a chunk's biome becomes the default (`SerializableChunkData.parse`, `promotePartial`), an entity's variant is the default (`VariantUtils.readVariant` gives nothing) - and all that is written back, so that the pack's return does not
heal it. So it is here, for what is not there any more and for what a filter has taken: `docs/conventions/data-packs.md`, "What a pack leaves behind", has it kind by kind.

**An entry whose file is there and wrong, as the server starts, is not gone**: a comma too many in a file would else take an enchantment off every sword that is loaded that day. It has its number and its name, what carries it keeps it, and it is without substance: a row of its registry that does nothing, in no tag, never drawn, not suggested, refused by name
in commands. A client is told of it by the content of one of the jar's under its own identifier, for it has to have an entry of that number. With the file mended it is what it was. (Vanilla does not start with such a file.)

### 3.7 When something is wrong

- **A reload:** as vanilla. Nothing changes, the log says what.
- **The start, tags and registries of 2.2 and 2.3:** what is wrong is left out and named, the rest is there. An entry that is left out keeps its number and does nothing (3.6). A
  pack that cannot be read at all, or takes more than one may, and has something of the world's keeps the server from starting.
- **The start, world generation and dimensions:** the server does not start, says which file of which pack, and how to start without packs (`--safeMode`,
  which forgets what they had brought). A chunk made by half a pack is on the disk for good. As vanilla.
- **Limits for what a stranger wrote:** rows of a registry 65 535, a structure's reach and depth as vanilla's (`JigsawStructure`: 128 blocks, 20), splines 64 deep,
  density functions 100 000 rows after references are shared, a template no larger than its list of blocks can fill. The reader of each kind names its own.

### 3.8 The oracle

`tests/unit/packs/oracle.hpp`: `Resources` over the jar's pack alone, read with `whole = true`, against the generated table. A template `same_rows(made, jar::kX)` that
says which row differs first, by its name, and in which field. Each package writes one such test a kind; the generators stay as they are, because they are the second pair of eyes: two
programs in two languages by two authors that agree on 172 569 values. **A reader is done when its oracle passes, before it is ever shown a pack.** What the generator
folded away (inlined, merged, sorted) is folded by the reader too, or compared behind a function that folds; that is said in the test.

### 3.9 What everybody writes against

`packs/reading.hpp` (what the reader of a kind is given, and how it says what is wrong), `packs/record.hpp` (a record as vanilla's codec reads one), `packs/library.hpp` (what a reload replaces, in parts), `packs/once.hpp` (what is read once, and the rows made of it), `base/live.hpp` (rows and patches), `proto/registries.hpp` and `proto/tags.hpp`. "A kind of its own" in
`docs/conventions/data-packs.md` has a reader from its first line to its test.

Three things came out otherwise than they were drawn. There is one table of readers (`kinds.cpp`) and no file for a kind that nobody reads. There is no `struct Change`: the patches are a part of the library. And there is no `struct Generation`: what packs make of world generation's tables goes where all rows go that are read once (`Once::rows`), by a base each; what is worked
out of those rows belongs to the world that is made by them (`worldgen::Generation`, W0). The fingerprint of 4.2 comes with the first reader of such a kind: it is a hash of what was read.

Rules that keep the packages apart: a reader writes its own part and nothing else; it finds other registries by `numbers`, never by asking another reader; what it needs of another kind's *content* (a recipe of an item's components, a criterion of a loot condition) goes through a function that is there today; whatever is worked out of a part is worked out where the
part is made, not at first use.

---

## 4. World generation

### 4.1 What is data, what is code

All that the 18 kinds of 2.4 say is rows today, and for nearly all their types the code that walks them is there. Missing are types that no file of the jar's uses:
density functions (`pow`, `round`, `log`, `sign`, `sqrt`, `reciprocal`, gradients that repeat or mirror, slices along x and z, `shift_a`, `shift` in three axes, a form of
`lerp`); the biome sources `fixed` and `checkerboard`; `flat` and `debug` as a pack's generator; the placement `dimension_origin`; the processors `gravity`,
`blackstone_replace` and `nop` as entries of a list, and of a rule `append_static`, `clear` and `linear_pos`; block predicates by biome and `unobstructed`. Each package
begins by laying the jar's list of types beside ours. What is missing above all is what turned the files into rows: 6 900 lines of Python (`gen_worldgen.py` 1206,
`gen_features.py` 2023, `gen_structures.py` 972, `gen_templates.py` 669, `gen_jigsaw.py` 380, `gen_caves.py` 311, `gen_trees.py` 588, `gen_spawning.py` 788), and a dozen
limits.

| A pack brings | It takes |
|---|---|
| a structure of pools (nearly all) | rows of `st::`, `jg::`, `tpl::` behind the jar's; templates out of NBT; sets wider than 64 and 32; its biomes a tag, by way of P1 |
| a changed structure set | a row; which starts there are in a square follows |
| a feature, a placed feature | rows of `ft::`; what a block needs to stand is asked of the game's own rules (4.4) |
| a biome | a row in each table by biome; its place in a source; its features sorted among all (`FeatureSorter.buildFeaturesPerStep`), which moves the numbers features are seeded with, as in vanilla |
| a noise setting, density functions | the compiler (4.3); a row of `kPresets` |
| material rules | rows; conditions by biome over wider sets |
| a carver | rows; the list by biome, not by preset |
| a dimension | 4.6 |

### 4.2 The promise

"A generated chunk is a function of the seed and its place" (AGENTS.md, rule 12) becomes: of the seed, its place **and the generation data**, which is read once and does
not change while the server runs. That is why a reload leaves generation alone: vanilla's features ask the tags of the moment, so a chunk made before and one made after a
`/reload` may not fit; here both halves of a run fit, and the new tags count from the next start. Nothing else of the rule changes: rows are made before the first task,
no task writes one, nothing a pack brings can read a clock or a world. The hash of `bench "gen hash"` is the proof: the same with one worker and with eight, and for a
world without packs the same as today.

`world.json` gets a fingerprint of the generation data (a hash over the names and bytes of the files that were read). A start that finds another one says in the log that
new chunks may not meet the old ones. Vanilla says nothing; it costs nothing, and the question comes with every pack that is taken out.

**A pack's structures** appear in chunks made from then on, as in vanilla. The list `structures` in `world.json` stays what it is: which of *ours* a world was made with.
A structure of a pack is on when its set is.

### 4.3 Density functions: compile, not interpret beside

The rows of `kNodes[412]` are what vanilla's `DensityFunctionCompiler` makes of the files, and two walkers exist: `Sampler` (`worldgen/density.cpp`), a transliteration of
vanilla's samplers for any function; and `CellPlans` (`worldgen/cells.cpp:255-300`), the quick way, which takes a final density of the form the jar's have and says
`whole = false` otherwise. Then the chunk is filled block by block (`terrain.cpp:220`), its surface as well (`material.cpp:860`).

So a pack needs the compiler in C++, and it is small (`DensityFunctionCompiler`, `DfRewriteRule.SLICE_UNIFORM_AXES`): inline the references, share the caches, slice what
is uniform along an axis, then for each class what `compileSampler`, `range` and `rewriteChildren` do - constants folded, division by a constant made a product, `min` and
`max` of ranges that do not meet reduced to one side. Some 700 lines; the oracle is `kNodes` itself. A second interpreter would be a third way to be wrong, and slower
than the first two.

What it costs a pack, in thousands of cycles a chunk (`docs/architecture.md:4053`, the same machine): 12 000 the quick way in all, of which 2 980 densities; block by
block 28 400 for the densities, 22 900 for the surface, 21 100 for the climates. **A pack that falls off the quick way in all three generates six to seven times slower.**
11 of the 16 settings looked at have the jar's outer form; what else they need is more room: `kMostInputs` 8 (seen: 15), caches 18 (51), noises 64 (the jar's 64 and a
pack's 54). W4 reports for each of the ten packs whether its plans are whole, and widens until most are.

### 4.4 Features and what a block needs to stand

`worldgen/survive.hpp` and `shape.hpp` know the rules of the blocks that the jar's features place, as rows from `gen_features.py`. A pack places any block. The game knows
all of them (`Game::can_survive`, `update_shape`) but reads the live world. W3 puts a seam between: the rules ask a small view (state at, fluid at, light if known), which
a region under generation and the world both are. The rows stay for the blocks that have them. `mcgen.py worldgen` could write out vanilla's own answers for all blocks;
that runs Mojang's code, was agreed to for once (part 0), and is the oracle for the seam, not a replacement.

### 4.5 Templates that are old

Of 1971 templates out of the packs, 60 have this version's `DataVersion` (5023), 45 a newer one, the rest go back to 1.14 (1948); the most common is 1.20.1 (3465, 14
packs). `TemplateSource.readStructure` lifts each to the present with `DataFixTypes.STRUCTURE`: of vanilla's 343 fixes (`DataFixers`) some 212 are later than 1.14. What
they change in these files:

- in 71 %: at most the names of blocks and properties (`grass`, `chain`, `grass_path`);
- in 29 %: entities (457 of the 1971 files have some), a sign's text (160), items from before components (130), banners (102), beehives (51), jukeboxes, lecterns, old
  spawners, skulls.

An upgrader of our own does these and no more: a chain of steps by version, over the tag as it is read, each step named after the fix it follows. Its oracle is vanilla:
`/place template` of the same file on both servers. What it does not know it says once a pack, and goes on. A template that is newer than the server is read as it is, as
vanilla does.

### 4.6 Dimensions

A pack's `dimension/<name>.json` is a dimension type and a generator, and one that names `minecraft:overworld` takes the place of the world's own (`WorldDimensions.bake`:
the pack's wins; the order is overworld, nether, end, the others). Five of the seven packs with such files do only that (terralith, clifftree; nullscape, stellarity;
incendium): that part is worth more than new dimensions, and needs none of what follows but the preset table.

- **The table.** `server/dimensions.hpp`'s rows are made at the start: 0, 1, 2 as now, a pack's from 3 on, in the order they were first seen (kept in `world.json` like
  any number). `DimensionSet` is already how code walks "those there are"; its bits hold 32. `constexpr` users change by hand (some 105 lines).
- **How many.** A handle has two bits for it (`entity/store.hpp:75-78`: 24 for the slot, 27 for the generation, 2). W5 gives it eight of 64: 24, 32, 8. What bounds the number is what each takes - a thread, rings, memory -; more than W5 finds bearable, and sixteen at the least, are refused with a line in the log. No pack of the 105 brings more than two.
- **Threads.** One each, as the three have. A dimension without players and forced chunks has nothing to tick and wakes twenty times a second to count; `dims` measured 70
  to 90 ms of processor time a minute for a whole idle server. Rings between two of the new ones are 64 KB, not 1 MB (`server/mail.hpp:117`), a reactor's port 1 MB, not 8
  (`net/reactor.hpp:163`).
- **Directories.** `chunks/<namespace>/<path>/` beside `chunks/minecraft/<path>/` (`save/world_info.hpp:135`); an import takes `dimensions/<namespace>/<path>`.
- **Portals**, as vanilla: fire lights a nether portal in the overworld and the nether alone (`BaseFireBlock.inPortalDimension`); a nether portal in any other leads to
  the nether, with the scale of the two types (`NetherPortalBlock.getPortalDestination`); an end portal in any other leads to the end. People come there by `/execute in`,
  `/tp` and functions.
- **Only the overworld** has phantoms, patrols, cats, sieges and the wandering trader (`MinecraftServer.createLevels` gives the five spawners to it alone, the others an
  empty list). The dragon's fight stays the end's.
- **`overworld_caves`, `infiniburn`, beds, piglins**: attributes and fields of the type; the rows of `dimension::Type` say them and grow by a base (W6 for those that a
  timeline changes).

### 4.7 Height

`Chunk` is made for 24 sections (`world/chunk.hpp:18`), a mask of sections has 32 bits (`:261`), the pool has one size (`world/dimension.hpp:380`). A type of more than 384 blocks stops the start until W7, which builds two ways: masks of 64 bits, less a section of light above and one below, for up to **62 sections, 992 blocks**; and for what is taller, to
vanilla's 4064, masks of four words. Which of the two a dimension goes is asked once a dimension. The arrays by section go to the end of the chunk, as long as the dimension needs; each dimension's pool has its size. The three as they are must not grow by a byte that a tick reads: that is measured with `bench` before and after.

---

## 5. What a client is told

**As it logs in** (`SynchronizeRegistriesTask`): `select_known_packs`; `registry_data` a registry, in the order of the list; `update_tags`. An entry is sent without
content where client and server both have it from the same known pack (`RegistrySynchronization.packRegistry`), else with it, as a tag.

- Ours needs `minecraft:core` of this version; that stays. The jar's entries go by name; what a pack added or replaced, and what is wrong (3.6), with their content.
- The content is the file's own JSON as a tag (`packs/told.*`), less what only a server reads: a biome's `features`, `carvers` and spawns, a variant's `spawn_conditions`. Vanilla encodes the parsed object by the network codec, which leaves out the same; a client's codec passes over fields it does not know, so what remains is size, not
  correctness. **An entry that a client cannot parse disconnects everybody who joins:** so each kind is parsed by its reader first, whether or not the server has a use for it.
- One burst of bytes for all who log in (`packs/config_burst.*`), looked at once a login. A reload that changes a tag has a worker make another. A login that had the old tags and joins behind the switch brings their version along (`JoinInfo::tags`), and the game that takes it sends `update_tags` once more.
- `enabled_features` stays `vanilla`. A client asks nothing about data packs.

**As it joins:** `update_recipes` (property sets and the stonecutter's list), the recipe book, advancements: from the library's parts instead of blobs.

**At a reload** (`PlayerList.reloadResources`): advancements anew, `update_tags`, `update_recipes` and the book. Here a
player is told of what is another than they were told (`Packs::tell_some`). No registry is sent again: a changed biome or enchantment is there from the next start, in vanilla
as here. The commands' tree is not sent either. One frame of each packet serves all players of the server.

---

## 6. The packages

### 6.1 Order and seams

```
P0 ground ──┬── P1 tags ──────┬── P2 recipes   P3 advancements   P4 components   P5 enchantments   P6 login   P7 trades
            └── W0 widened ───┴── W1 structures   W2 old templates   W3 features, biomes   W4 noise
                                   └── W5 dimensions   W6 attributes   W7 height
```

- **P0 is built**, by one author alone, for it touches everything a little: each package finds a row for its reader, its part of the library, its registries and the oracle's frame. P2 to P7 are built on it.
- **W0 is built. P1 is beside it,** then all in the third row, in any order. W5 to W7 when W0 and W4 stand; what those three change has to be read together.
- What is left by its worth, in packs that are whole behind it: W1 with W2, W3, W4.

**Seams** (`src/server/packs/read/` has a file a kind, owned by one package):

| Seam | Between | Is |
|---|---|---|
| `packs/reading.hpp`: `Reading`, `void read_<kind>(const Reading&, Once&)` or `(const Reading&, Library&)` | P0 and all | what a reader is given; what it says is wrong is named with its file |
| `proto/tags.hpp`: the tags of every registry by name; `tag::block::k...` | P1 and all | there is a `Tags` of the jar's, less what a filter took; P1 reads the packs' |
| `Library::tables`: what a reload changes of the program's tables | P0, P1 | put in place by the switch; P1 makes it |
| `Once::rows`: the rows of world generation's tables, by a base each | W0 and W1, W3 to W6 | each adds rows to its own tables only |
| `worldgen/biomes.hpp`: a row a biome: climate, features, carvers, spawns, attributes, the client's tag | W3 owns; W4 reads the carvers, W6 the attributes, P6 sends the tag, P5 and P3 name biomes | read as one file by W3 |
| `loot`'s evaluator (`loot_context.hpp`, `predicates.hpp`) | P3, P5 | used, not changed; what is missing is asked of whoever holds `loot` |
| `worldgen::LooseTemplate` and `server/structures.hpp` | W1, W2, `game-tests.md` | W1 owns the type; structure blocks and tests write and save templates; W2 changes the tag before either reads it |
| `game.hpp`, `kinds.cpp`, `gen.py`, the generator of `registries.hpp` | nobody | a package that needs an edit there makes it as small as it can be |

### 6.2 How each is tested

1. **The oracle** (3.8), a kind each: first, and fast.
2. **Unit tests** of what the jar does not use: a file written by hand in the test, its rows by hand. Every type, every optional field, every limit; malformed files: no
   crash under ASan, and the message names pack and file.
3. **Scenarios** `packs_<area>_*` in `tests/integration/scenarios/`: a world with a pack written by the test, a client that sees it; one that is reloaded; one that is
   started again without the pack (what is gone, numbers).
4. **Against vanilla, with the same pack.** Kinds of a reload: `record_steps/packs.py` writes packs into the running world's `datapacks/` and says `/reload`, on both
   servers. Kinds that are read once: the pack has to lie in `<world>/datapacks/<name>/` before the first start, and a new world switches on what it finds
   there ("Found new data pack {}, loading it automatically": `MinecraftServer.configurePackRepository`, `initMode`). So there is
   `compare.py --pack DIR`: it makes the world's folder, lays the pack in and starts the server with `--world compare-probe-<stamp>`. `eula.txt` and `server.properties` are not touched and need not be; the world is removed with the server. **One pack `once` serves all
   packages** (`tools/vanilla/packs/once/data/probe_<area>/...`), so that a run costs one start of ten seconds, not ten. Terrain:
   `write_world(path, seed, pack, name, structures)` of `terrain_probe.py:112` writes a world's `level.dat` with a pack and a seed; `feature_probe.py` and
   `structure_probe.py` use it already and compare chunks block by block.
5. **The corpus.** The 105 packs, fetched by a script into `.cache/packs/` (never committed, never run by us but on our own server; each has its licence). A tool starts
   our server with each: it has to come up, name what it does not read, make 100 chunks, stop with code 0. Its table - whole, partly, refused - is what all of this is
   measured by. Not in the gate: network and minutes.
6. **Without packs nothing changes:** `bench` of what the package touched, `gen hash` the same, start and idle memory by `tools/idle_cost.py`.

### 6.3 The packages

Sizes are lines of C++ and Python without tests, which are half as much again. "Reads" are the classes to begin with, not all.

**P0 Ground** · built
- The jar's files in the program and `vanilla` a pack; numbers, `proto/registries.*`, `world.json`'s `registries`; the tables of 2.3 by a base and those of 2.5 in place; `Library` as parts; the switch; what a client is told, made as the server starts; `Reading`, `Record`, the oracle, `compare.py --pack`. Three kinds are read to see that it holds: paintings, what a wolf
  is one of, and enchantments but for what they do.

**P1 Tags** · 2500 · risk high (breadth) · behind P0
- *Scope.* 3.4 whole: `TagLoader` for all registries (the reader for functions' tags is there: `packs:server/packs/reader.cpp:124-149`), bitsets, `derive_tag_bits`, the
  hundred lists, physics' materials, equal tags apart, item facts, loaded chunks, the client's frame, names in commands and components, `tables_changed_by` for tables
  that name a changed tag, all tags of 2.5 written down.
- *Owns.* `packs/tags.*`, `packs/read/tags.cpp`, `tools/mcgen/gen_tag_bits.py`, `base/among.hpp` and its 26 users, `world/chunk.cpp`'s derived facts.
- *Reads.* `TagLoader`, `TagFile`, `TagEntry`, and per tag the class that asks for it.
- *Compared by.* A probe with a pack that changes twenty tags: chains that are climbed, a dirt that a wither cannot break, a fence that is none, food for a cow, `#curse`;
  each before and after a `/reload`.

**P2 Recipes** · built (`docs/conventions/data-packs.md`, "Recipes")
- *Scope.* All 22 serializers; results with components; the order they are tried in (the registry's: a pack's between the jar's by name, so matching goes by a sorted
  list, not by number); property sets and the stonecutter's list; displays and their numbers; the book: bits by the library's count, on disk by name (the old form is read
  once: 2048 bits and the jar's count); `Index`, the crafter, furnaces that burn as the recipe goes away.
- *Owns.* `item/recipes.*`, `records/recipe_book.*`, `packs/read/recipes.cpp`. *Reads.* `RecipeManager`, `RecipeMap`, `RecipePropertySet`, `Ingredient`,
  `ServerRecipeBook`, `world.item.crafting.display.*`.
- *Watch.* 12 packs give results components: with P4 not there a recipe whose result cannot be carried is left out and named. A packet that names a recipe by number may
  be older than the reload: it is checked, not trusted. *Compared by.* A step beside `record_steps/recipes.py`: a pack with a recipe of each serializer, made on both
  servers, before and after a `/reload`.

**P3 Advancements** · built (`docs/conventions/records.md`, "Of data packs")
- *Scope.* Files to rows: tree, display, layout (`TreeNodePosition`: the client is told where each stands), requirements, criteria of all 58 triggers. A criterion whose
  conditions fit the rows gets rows; else its predicate is kept (way D) and `loot`'s evaluator asks it behind the same `heard()`. Rewards: experience, loot, recipes, and
  a function (`AdvancementRewards.grant`: the player as source, gamemaster, silent). `State` sized by the library: words and times in one block; trees as words. A reload
  keeps what was earned by name (the files' hashes do it already) and tells each client anew.
- *Owns.* `records/advancements.*`, `conditions.hpp`, `criteria.*`, `packs/read/advancements.cpp`. *Reads.* `ServerAdvancementManager`, `AdvancementTree`,
  `TreeNodePosition`, `PlayerAdvancements`, `AdvancementVisibilityEvaluator`, `advancements.triggers.*`.
- *Watch.* `tick` and `location` with 22 and 16 packs: the function such an advancement runs takes it back, so it is a function a player a tick. That is the pack's price;
  the server's is `heard()` and a list, to be benched with 500 players. *Compared by.* `record_steps/advancements.py` and `criteria.py` with a pack: a tree of ten, each
  reward, twenty triggers with conditions the jar has none of.

**P4 Components a stack carries by itself** · built (`docs/conventions/item-stacks.md`)
- *Scope.* The 25 components a stack here cannot carry yet (`item/components.cpp`, `transcode`, where the default says `kUnsupported`; `attribute_modifiers` came with
  `loot`): both codecs, and what they do: consumable, food, use_remainder, use_cooldown, damage_resistant, tool, weapon, attack_range, equippable, repairable,
  death_protection, blocks_attacks, piercing_weapon, kinetic_weapon, the two animations, use_effects, damage_type, can_break, can_place_on, block_transformer,
  compostable, the two fuels, mob_visibility.
- *How.* `info()` answers for a stack without a patch, as now; the accessor of each component looks into the patch where there is one (`item/stack.hpp:163`, `equip_slot`,
  is the pattern: `UNLIKELY(patch_)`). No reader of `ItemInfo` elsewhere.
- *Owns.* `item/components.*`, `item/codec.*`, `item/stack.hpp`, `item/food.*`, `item/tool.*`. P6 needs lines there: P0 has made them. *Reads.* `DataComponents`,
  `world.item.component.*`, `Equippable`.
- *Order inside.* consumable and food, equippable, tool, damage_resistant, use_cooldown; then the rest. Each is a hand-over of its own. *Compared by.* `component_probe`
  (the codecs), `inventory_probe`, `mob_probe` and `swing_probe` with stacks that `/give` makes: no pack is needed.

**P5 Enchantments and damage types** · built (`docs/conventions/data-packs.md`, "What an enchantment does"); a pack's tags of either wait for P1
- *Scope.* Way D: an enchantment of a pack has its effects as read, by the 31 components of `EnchantmentEffectComponents`; a word of bits says which components any such
  enchantment has, and each hook asks its bit ahead of the rows (3.3: where it is set, the evaluator answers for all of them). The hooks are the static functions of `EnchantmentHelper`, some 30 (`modifyDamage`, `doPostAttackEffects`,
  `runLocationChangedEffects`, ...). Values, conditions, 15 kinds of effect on an entity and with an attribute 16 on a place, `run_function`, attributes; the enchanting table, anvil, loot and trades
  by rows with more room. A replaced one, or one that a filter took, has the bits of what it had set too: its hooks go by the evaluator. Damage types: rows by a base; scaling, effects, death messages (`DeathMessageType`); tags of damage by name in
  predicates.
- *Owns.* `item/combat.*`, `item/ammo.cpp`, `entity/damage.*`, `packs/read/{enchantments,damage}.cpp`, a new `server/entities/enchantment_effects.*`; `item/tool.cpp`'s
  rows by agreement with P4.
- *Tested by* the oracle twice: the rows; and the general evaluator run over the jar's 43 has to give what the rows give, for every level and hook. *Compared by.* The
  pack `once` with an enchantment for each of the 31 components, used once each on both servers; a damage type with each scaling and message.

**P6 What a login tells** · built (`docs/conventions/data-packs.md`, "What a client is told of, kind by kind")
- *Scope.* Readers for variants and their sounds (with `SpawnPrioritySelectors`: biome, structure, moon), paintings (size, `#placeable`), songs, instruments, trims,
  banner and pot patterns, archetypes, chat types, dialogs (with `show`), sounds written out by name; each parsed fully (5), used where the server uses it, told to the
  client.
- *Owns.* `entity/variants.hpp`, `entities/hanging.*`, `mobs/mob_{wolf,animals,sulfur_cube}.cpp` where a variant is drawn, `packs/read/` of these kinds. *Reads.*
  `world.entity.variant.*`, `PaintingVariant`, `JukeboxSong`, `Instrument`, `TrimPattern`, `BannerPattern`. *Compared by.* The pack `once`: `registry_data` entry by entry
  (6.4), what is spawned in each biome, a painting put up, a disc played.

**P7 Trades and what is like them** · built (`docs/conventions/trading.md`; `docs/conventions/data-packs.md`, "What is read")
- `villager_trade`, `trade_set`, `trial_spawner`, `enchantment_provider`, `block_transformer`. *Owns.*
  `items/trades.*`, `blocks/trial_config.*`, `items/transformers.*`. `trade_rebalance` works then but for its feature flag. *Compared by.* The oracle, and the pack
  `once`: a farmer who sells what the pack says, a trial spawner of the pack's, a hoe of its own transformer.

**W0 Widened** · built (`docs/conventions/world-generation.md`, "What can grow")
- What the four behind it find: every row of `wg::`, `ft::`, `st::`, `tpl::`, `jg::` is by a base but those by a block or a state and those that only the code names; a reader makes longer rows of the program's and hands them to `Once::rows`. Sets have any length (`base/bits.hpp`), and a set of a pack's is
  held by `LiveRows::hold` with its row pointing there. What is worked out of rows is `worldgen::Generation`, a world's. Structures have fifteen bits in a chunk's box. Names are identifiers in full. `tests/unit/worldgen_rows_test.cpp` has rows of a pack's kind by hand: copy from there.
- *Limits that are left.* W4: the caches of a preset's program (`kCacheCells` 18), `CellPlans`' inputs, flats, steps and veins (beyond them the plain way, not a mistake), a spline's coordinates and a select's samplers (`density.cpp`: 8, 16: a check is wanted), the octaves whose names are hashed (`kOctaveHash`: -16 to 1),
  carvers by the preset. W3: the layers of a column (16), an ore's size (64), the kinds of a dual noise (64) - vanilla's codecs bound the last two so. W1: one set in rings a world (`StructurePlacements::ring_set`), the processors of one placing (`TemplateSettings`: 8), a template's side (a byte). W7: `kMaxLevelHeight`.

**W1 Structures** · 2800 · risk high
- *Scope.* `structure`, `structure_set`, `template_pool`, `processor_list` read into rows; templates out of NBT (`StructureTemplate.load`): `template.cpp` reads a view
  that lies over the rows of the jar's, or over one that was loaded; all pool elements, processors, alias bindings; block entities and entities of a template, whose names
  and loot tables are packs'; tags of biomes for a structure; `/place` and `/locate` by full names; the world's `generated/` folder ahead of the packs.
- *Owns.* `worldgen/{structure,starts,jigsaw,template,template_pieces,placing}.*`, `packs/read/{structures,pools,processors,templates}.cpp`. *Reads.*
  `StructureTemplateManager`, `TemplateSource`, `JigsawPlacement`, `StructureTemplatePool`, `ConcentricRingsStructurePlacement`.
- *Loaded when needed.* A pack has up to thousands of templates of 5000 blocks each: read at the start they would be seconds and tens of megabytes. So a slot a template,
  filled by the first worker that needs it: it reads the file (`PackFiles::read` is `const` and reads at a place, `packs:server/packs/files.cpp:227-269`: several threads
  may, each with an allowance of its own), upgrades it (W2), and puts the finished thing there by one compare-and-swap; who comes second throws its own away. What is in a
  slot never changes, and is the same whoever made it. It is the one thing two tasks may both write, and goes into rule 10 of AGENTS.md as such, if that is
  agreed. `/place template` and structure blocks read the library's templates instead, which a `/reload` makes anew.
- *Watch.* What a stranger's pools can grow to: vanilla's limits on size and reach, and a budget of pieces a start with a line in the log. *Compared by.*
  `structure_probe.py` with two of the corpus's packs and one of our own, block by block.

**W2 Old templates** · 1200 · risk middle
- 4.5. *Owns.* `src/nbt/upgrade/*`: the walk, and a file of steps for blocks, one for block entities, items, entities. *Reads.* `DataFixers.addFixers`
  and the fixes from 1948 on that touch block states, block entities, items and entities. *Compared by.* The corpus's templates placed by
  `/place template` on both servers, each block and tag. It is also what an import of an older world would need, and what a stack in a pack's old NBT needs; those are not
  part of it.

**W3 Features and biomes** · 3500 · risk high (size); two pieces of work, features and biomes, if the seam `biomes.hpp` is written first
- *Scope.* 58 features, 18 placement modifiers, 10 state providers, 16 block predicates, 10 rule tests to rows; `FeatureSorter`, its cycles named as vanilla names them;
  what stands where (4.4); biomes: climate, carvers, features, spawns and costs, effects, attributes, the client's tag; growers, bone meal and `/place feature` by the new
  rows; spawns of any type that has a mind.
- *Owns.* `worldgen/{feature,tree,shape,survive,props}.*`, `mobs/spawning.cpp`, `spawn_rules.cpp`, `packs/read/{features,placed,providers,biomes}.cpp`. *Reads.*
  `FeatureSorter`, `levelgen.feature.*`, `levelgen.placement.*`, `BiomeGenerationSettings`, `MobSpawnSettings`. *Compared by.* `feature_probe.py` with a pack.

**W4 Noise** · 3000 · risk high (bit for bit)
- *Scope.* The compiler (4.3) with the samplers the jar does not use; noises, settings, routers, material rules and conditions, carvers by biome, the biome sources, the
  climate's tree (`Climate.RTree`), spawn targets; wider plans until most packs are on the quick way.
- *Owns.* `worldgen/{density,cells,noise,material,climate,carver,terrain}.*`, a new `worldgen/compile.*`, `packs/read/{density,noise,settings,rules,carvers,sources}.cpp`.
  *Reads.* `DensityFunctionCompiler`, `DfRewriteRule`, `RandomState`, `NoiseGeneratorSettings`, `MaterialRules`, `Climate`.
- *Compared by.* The oracle against `kNodes`, `kClimate`, `kMaterialRules`; `terrain_probe.py` with a pack of our own that uses each new type, and with one of the corpus;
  `WorldgenWays` over a pack's preset: both ways the same.

**W5 Dimensions** · 1800 · risk high (threads) · behind W4, `dims`, `engine`
- *Scope.* 4.6. Files `dimension`, `dimension_type`, `world_preset`, `flat_level_generator_preset`; the table at run time; handles of 24, 32 and 8 bits; rings and ports
  by the set; threads by name (15 characters); saves, borders, clocks, forced chunks by dimension; portals; `/execute in`, suggestions; `elaine.json`'s switches for the
  nether and the end over all of it.
- *Owns.* `server/dimensions.hpp`, `entity/store.hpp`'s handle, `server/mail.*`, `main.cpp`, `save/world_{info,setup}.*`. *Reads.* `WorldDimensions`, `LevelStem`,
  `MinecraftServer.createLevels`, `FlatLevelSource`.
- *Compared by.* A probe with a flat, a noise and a void dimension of a pack; every scenario of `dims` and `engine` again with five dimensions; ThreadSanitizer is not in the gate,
  so the hand-over of a player between seven threads is read by somebody else as well.

**W6 Attributes, timelines, clocks** · 900 · risk middle · beside W5
- *Scope.* The 25 or so of 51 environment attributes that a server reads (`EnvironmentAttributeSystem`: dimension, then biome, then timelines, then weather), a value a
  dimension where nothing varies, asked by a table otherwise; timelines with their tracks and eases; clocks beyond two; the number and the condition
  `environment_attribute` that `loot` left out.
- *Owns.* `server/clock.*`, `server/weather.*`'s levels, a new `server/attributes_of_place.*`. *Reads.* `world.attribute.*`, `world.timeline.*`, `ServerClockManager`.
  *Watch.* These are read by tick: the jar's answers stay what they are, constants and `clock.cpp`'s functions. *Compared by.* The pack `once` with a timeline of 200
  ticks that turns five attributes on and off, and a biome that says otherwise.

**W7 Height** · 700 · risk middle (speed) · behind W5
- 4.7. *Owns.* `world/chunk.hpp`, `chunk*.cpp`, `light*.cpp`, `section.cpp`, `gen_chunk.*`. 30 uses of `kMaxSections` in 16 files, the masks, heightmaps of 9 bits
  (`world/dimension.cpp:26-35`: 10 from 512 blocks on), the light's queue. *Done when.* `bench` of light, chunk and tick within noise; a client in a world of 576 blocks
  digs at the top and at the bottom; `terrain_probe.py` and a light probe there, against vanilla.

### 6.4 Where it can go wrong, and how that shows

| Risk | Shows as | Held by |
|---|---|---|
| A thread reads a table of way A while it is patched | a wrong block once in a thousand reloads | the rule of 3.5; three games and three workers under ThreadSanitizer (3.5), a scenario that reloads under load; `mprotect` tells who writes, not who reads |
| A client cannot parse what it is sent, and all who join are thrown out | nothing in our tests: the test client does not parse contents | parse before sending (5); a probe step that joins both servers with the pack `once` and compares `registry_data` entry by entry: whatever vanilla sends is in ours, field for field (vanilla leaves out defaults) |
| The server is slower without packs | a tick a few percent longer, noticed by nobody | `bench` before and after in each package that touches a table; no package is merged without its numbers |
| A chunk is not the same twice | seams at the edges of what was made on different days | `gen hash` with one worker and with eight, with a pack too; the fingerprint |
| Numbers get mixed up between two starts | a stack with another enchantment | numbers are written before anything that uses them; a scenario that takes packs away and puts them back in another order |
| A stranger's file takes memory or time without end | a start that hangs | limits a kind (3.7); the corpus, and the corpus with fields dropped and types changed, under ASan |
| Two readers fold the jar's data differently from the generator | a red oracle | that is what it is for; the difference is explained in the test or mended |
| The upgrader of old templates misses a step | a chest without its loot, a sign without its text | the comparison with vanilla over all templates of the corpus, listed by kind of difference |

### 6.5 What a person has to look at with a client

The one thing no test of ours shows. A short list for when P6, P5, W3 and W5 are merged, with one pack made for it: a pack's enchantment in a tooltip, in the
table and on the anvil; a painting, a wolf, a banner, a trim, a disc; a dialog; an advancement in its tab with its toast; a recipe in the book; a biome's fog and grass; a
dimension 576 blocks high; and a `/reload` in the middle of it.

### 6.6 All together

Some 32 000 lines. The most care: W4 and W5, which are bits and threads. A second pair of eyes - somebody with the code and without a conclusion - pays most for P1's derivation, W1 and W5.

---

## 7. What not to do, what differs

### 7.1 Cannot, or should not

- **`minecart_improvements`, `redstone_experiments`:** features of code, not of data. Not built, not switched on. (`trade_rebalance`, 104 files of data, comes nearly free
  with P7: only the flag is missing.)
- **Types of mods** (folders like `lithostitched`, seen in a few packs): a folder no vanilla knows is passed over, as in vanilla; a file that names a mod's type is wrong.
- **Vanilla's numbers.** Ours are the jar's and then the packs' (3.2). Nothing a vanilla client does shows the difference but the order in lists.
- **All of `DataFixerUpper`** (343 fixes): only what templates need (4.5).
- **World registries at a reload.** Vanilla does not, and a client could not be told but by sending it back into the configuration phase.
- **`/datapack disable vanilla`:** the program's own tables are the jar's data. It stays refused, as `packs` has it.
- **Terrain functions as machine code.** The quick way (`CellPlans`) is where speed is; a compiler at run time would be another project.
- **A map in place of a table, anywhere.** If a package finds that its table does not fit A or B, that is talked over first.

### 7.2 Differences from vanilla this design adds

What is built of it is in the list of `docs/conventions/data-packs.md`, "Where this differs from vanilla", to which nothing is added without asking (AGENTS.md, rule 7).

1. New entries stand last in a client's lists (3.2).
2. World generation keeps the block, biome and structure tags it started with until a restart (4.2).
3. At the start a mistake in a small registry leaves that entry without effect and the server starts; vanilla does not (3.6, 3.7).
4. As many dimensions as W5 finds bearable (4.6).

And the program one builds holds the jar's data as files, where it held tables and tags made of them. Both scripts of the README build it from the jar they fetch, so for them nothing changes; it is to be thought of wherever a program is given away ready built.
