# Mining and loot

`server/mining.cpp` is `ServerPlayerGameMode`, and it is right when a client that counts by itself
agrees: keep vanilla's fields, its order and its float expressions (`server/mining.hpp`), its oddities too (the delayed
destroy counts with the tick a block began at). How fast and with what is asked of `item/tool.*` - a block's destroy
time, the stack's TOOL rules - never of a list of blocks or items in code; what a block gives is `Game::block_drops` and
nothing else: the jar's table, compiled by `gen_mining.LootCompiler` (a condition, a function or an entry it has no word
for stops the generator - give it a row and a case in `server/loot.cpp`, written from its class, with a table of the jar
that uses it in `tests/unit/loot_test.cpp`, its draws written down). The tables of entities are run by the same evaluator and compiled by
the same compiler (`entity_table`): what one asks about who died and who killed it is a field of `loot::Who`, filled in
`Game::drop_death_loot` - and what nothing here keeps of a mob is as the mob is made, said in the generator. A block entity's part of a drop is asked before the
block goes. A class with a hook that a player's breaking runs (`attack`, `playerWillDestroy`, `playerDestroy`,
`spawnAfterBreak`) is entered in `MINING_HOOKS` with what the server does for it. Whatever wears a stack goes through
`Game::hurt_and_break`; whatever changes what an entity holds or wears goes past `Game::equipment_changed` (it is where
the enchantments' modifiers come and go). New behaviour gets its steps in the section `mine` of
`tools/vanilla/swing_probe.py` - the bot counts the server's ticks of mining and ends every case in the middle of a
stage of the cracks - and is compared with the vanilla server (`compare.py swing_probe -k mine`) before it is called done.
