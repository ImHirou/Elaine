# Mining and loot

`server/blocks/mining.cpp` is `ServerPlayerGameMode`, and it is right when a client that counts by itself
agrees: keep vanilla's fields, its order and its float expressions (`server/blocks/mining.hpp`), its oddities too (the delayed
destroy counts with the tick a block began at). How fast and with what is asked of `item/tool.*` - a block's destroy
time, the stack's TOOL rules - never of a list of blocks or items in code; what a block gives is `Game::block_drops` and
nothing else: the jar's table, compiled by `gen_mining.LootCompiler` (a condition, a function or an entry it has no word
for stops the generator - give it a row and a case in `server/items/loot.cpp`, written from its class, with a table of the jar
that uses it in `tests/unit/loot_test.cpp`, its draws written down). The tables of entities are run by the same evaluator and compiled by
the same compiler (`entity_table`): what one asks about who died and who killed it is a field of `loot::Who`, filled in
`Game::drop_death_loot` - and what nothing here keeps of a mob is as the mob is made, said in the generator. **What is fished**
(`kFishing`, one of `gen_mining.MOB_TABLES`) is the one table whose entries have a quality: what one weighs is asked with
`Context::luck`, and what weighs nothing is not among those that are drawn (`expand`, in `server/items/loot.cpp`). **The tables of
containers** (every table of the type `chest`: `chest_tables`, `loot::fill`) are the same rows, and `fill` is `LootTable.fill` whole - the
table's stacks, the empty slots shuffled, stacks parted while there is room, all shuffled, each into a slot - by a source that is the
caller's (of a seed: `LegacyRandom`). A function there shapes a whole stack (`Drop::shaped`: enchantments, wear, a name, a stew's
effect), and what it asks of an enchantment or of an item is a table of the jar's (`kEnchantments`, `kEnchantable`, a `HolderSet` in its
own order: `flatten_ordered`) - never a list in code. They are held to the jar by `tests/unit/chest_loot_test.cpp`: every table, a
hundred and fifty seeds each, slot for slot as text (`WorldgenLoot.java`; `WORLDGEN_GOLDEN=loot mcgen.py worldgen golden --emit` is four
seconds, and `WORLDGEN_TEXTS` / `LOOT_TEXTS` name a directory each side writes its stacks to) - a new function or condition is right when
that test says so, not before. Two enchantments on one stack are in vanilla in the order of a map by identity: compare such stacks as
sets, here they are by id. **What a mob is dressed from** (every table of the type `equipment`: `equipment_tables`) is compiled beside
them and is no container's: `loot::named_table` finds either by its name, and `Game::roll_table` runs what something names by itself - a
vault's reward, a trial spawner's, a mob's armour - by the sequence, the level's source or a seed (`LootDraws`), with an ORIGIN or without
one. Their tests are `Trials.WhatItsMobsWear`, by draws written down. In the game a container is filled in one place - `Game::unpack_loot`, before whatever looks into it or spills
it - and what it names until then is two entries of the tag it keeps (`LootTable`, `LootTableSeed`), never a field that a save could
forget; what reads a container's slots and is new (a hopper, a comparator) calls it first, as vanilla's `getItem` does. Held to a vanilla
server by `tools/vanilla/compare.py loot_probe` (half a minute: every table by a seed in a chest a bot opens, a double chest, a barrel, a
chest broken unopened; `-k tables|seeds|double|barrel|break`), and what the jar says a container holds is written into a scenario by hand
(`WORLDGEN_LOOT_AT="<table> <seed>"` has the golden script say it: `a_chest_is_filled_from_its_loot_table`, `a_structure_is_in_the_world`).
**A map out of a table** (`exploration_map`: `server/items/maps.*`) is made where vanilla makes it, in the filling - but where it leads is a
search (`worldgen::Search`, the one `/locate` runs, with what a map asks besides: a radius, the starts earlier maps were made to, the
start the container stands in), and a search is a worker's: `unpack_loot` runs the table dry to learn which maps it makes, answers false,
and the container is filled - and opens for who clicked, or spills where it stood - when the answers are back (`Game::MapWork`). Nothing
that fills a container may look for a structure on the tick thread. (Nor does a dolphin that was given a fish: it asks the same queue, by
`Game::queue_search_for` - an entity, and what is called with the answer -, and waits where it is.) A map is `MapItemSavedData` (`MapData`: its colours, its marks, who
carries it and what each has still to be told), kept in a file of its own (`<world>/maps/<id>.bin`), its number and the starts maps led
to in `world.json`; `tick_maps` is `Inventory.tick` and `synchronizeSpecialItemUpdates` for the maps a player carries - a world without
maps does not ask. A map is there for good, so whatever makes one asks a `MapThrottle` first: a container's loot table that of the player
who opens or breaks it (`unpack_loot`'s `by`; a hopper, a comparator, an explosion: the dimension's), before the search begins - and a
container that has to wait keeps its table: who clicks clicks again, and for who does not - a comparator reads a container when something
changes, and reads nothing of this one - it is begun when the dimension's count has room (`Game::begin_waiting_loot`), and tells them.
What a map shows is two functions with no game in them (`map_preview`, `map_draw`), and a block's colour is the
jar's (`world::map_color`) - but in the nether, where what is drawn is no block (`ceiling_color`). Held to a vanilla server in a world of
the same seed by `tools/vanilla/map_probe.py <exe>` (`-k treasure`, `-k camp`, `-k nether`): what the chest holds, the map's number, mark
and first picture point for point, all that is drawn in the nether and how a mark is turned there, and - of what holding a map draws
elsewhere - the points both servers drew. A block entity's part of a drop is asked before the
block goes: its name (`kCopyName`), or the components a table lists (`kCopyComponents`, of the lists in `gen_mining.READ_COPIES`) -
each asked of `Game::block_entity_component`, which is where a block entity that comes to be read says what it has; a list of a
block entity nobody reads stays in `UNREAD_COPIES`. A class with a hook that a player's breaking runs (`attack`, `playerWillDestroy`, `playerDestroy`,
`spawnAfterBreak`) is entered in `MINING_HOOKS` with what the server does for it. Whatever wears a stack goes through
`Game::hurt_and_break`; whatever changes what an entity holds or wears goes past `Game::equipment_changed` (it is where
the enchantments' modifiers come and go). The cracks of a block are told by `Game::destroy_block_progress(row, ..)`, whoever
breaks it - a player, a zombie at a door: to who is within 32 blocks, and not to who breaks it. What does not lie there when
who wore it dies (a curse of vanishing) is `loot::never_drops`. New behaviour gets its steps in the section `mine` of
`tools/vanilla/swing_probe.py` - the bot counts the server's ticks of mining and ends every case in the middle of a
stage of the cracks - and is compared with the vanilla server (`compare.py swing_probe -k mine`) before it is called done.
