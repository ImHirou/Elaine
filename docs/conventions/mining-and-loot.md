# Mining and loot

`server/mining.cpp` is `ServerPlayerGameMode`, and it is right when a client that counts by itself
agrees: keep vanilla's fields, its order and its float expressions (`server/mining.hpp`), its oddities too (the delayed
destroy counts with the tick a block began at). How fast and with what is asked of `item/tool.*` - a block's destroy
time, the stack's TOOL rules - never of a list of blocks or items in code; what a block gives is `Game::block_drops` and
nothing else: the jar's table, compiled by `gen_mining.LootCompiler` (a condition, a function or an entry it has no word
for stops the generator - give it a row and a case in `server/loot.cpp`, written from its class, with a table of the jar
that uses it in `tests/unit/loot_test.cpp`, its draws written down). The tables of entities are run by the same evaluator and compiled by
the same compiler (`entity_table`): what one asks about who died and who killed it is a field of `loot::Who`, filled in
`Game::drop_death_loot` - and what nothing here keeps of a mob is as the mob is made, said in the generator. **The tables of
containers** (every table of the type `chest`: `chest_tables`, `loot::fill`) are the same rows, and `fill` is `LootTable.fill` whole - the
table's stacks, the empty slots shuffled, stacks parted while there is room, all shuffled, each into a slot - by a source that is the
caller's (of a seed: `LegacyRandom`). A function there shapes a whole stack (`Drop::shaped`: enchantments, wear, a name, a stew's
effect), and what it asks of an enchantment or of an item is a table of the jar's (`kEnchantments`, `kEnchantable`, a `HolderSet` in its
own order: `flatten_ordered`) - never a list in code. They are held to the jar by `tests/unit/chest_loot_test.cpp`: every table, a
hundred and fifty seeds each, slot for slot as text (`WorldgenLoot.java`; `WORLDGEN_GOLDEN=loot mcgen.py worldgen golden --emit` is four
seconds, and `WORLDGEN_TEXTS` / `LOOT_TEXTS` name a directory each side writes its stacks to) - a new function or condition is right when
that test says so, not before. Two enchantments on one stack are in vanilla in the order of a map by identity: compare such stacks as
sets, here they are by id. In the game a container is filled in one place - `Game::unpack_loot`, before whatever looks into it or spills
it - and what it names until then is two entries of the tag it keeps (`LootTable`, `LootTableSeed`), never a field that a save could
forget; what reads a container's slots and is new (a hopper, a comparator) calls it first, as vanilla's `getItem` does. Held to a vanilla
server by `tools/vanilla/compare.py loot_probe` (half a minute: every table by a seed in a chest a bot opens, a double chest, a barrel, a
chest broken unopened; `-k tables|seeds|double|barrel|break`), and what the jar says a container holds is written into a scenario by hand
(`WORLDGEN_LOOT_AT="<table> <seed>"` has the golden script say it: `a_chest_is_filled_from_its_loot_table`, `a_structure_is_in_the_world`). A block entity's part of a drop is asked before the
block goes. A class with a hook that a player's breaking runs (`attack`, `playerWillDestroy`, `playerDestroy`,
`spawnAfterBreak`) is entered in `MINING_HOOKS` with what the server does for it. Whatever wears a stack goes through
`Game::hurt_and_break`; whatever changes what an entity holds or wears goes past `Game::equipment_changed` (it is where
the enchantments' modifiers come and go). New behaviour gets its steps in the section `mine` of
`tools/vanilla/swing_probe.py` - the bot counts the server's ticks of mining and ends every case in the middle of a
stage of the cracks - and is compared with the vanilla server (`compare.py swing_probe -k mine`) before it is called done.
