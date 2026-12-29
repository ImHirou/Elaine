# Mining and loot

`server/blocks/mining.cpp` is `ServerPlayerGameMode`, and it is right when a client that counts by itself
agrees: keep vanilla's fields, its order and its float expressions (`server/blocks/mining.hpp`). A block that its client said
was done too early is counted on by itself (`delayed_start`) for the ticks since it was begun, and breaks when they are enough. How fast and with what is asked of `item/tool.*` - a block's destroy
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

## Tables that are read while the server runs

There are two evaluators of loot, and which of them runs is decided in one place each time.

- **The rows** (`gen::loot`, `server/items/loot.cpp`; all of the above) are the jar's tables compiled: what the game draws from by itself.
  They know the contexts those tables ask for and no more, and draw nothing a table does not.
- **The evaluator of what is written** (`server/items/loot_context.hpp`, `loot_table.hpp`, `item_modifier.hpp`, `predicates.hpp`) runs a tree a codec
  has read: out of a line, out of a data pack - and out of the jar, where a line or a pack names one of its tables
  (`jar_loot.hpp`: the jar's own files are in the program, `packs/own.hpp`, each read when somebody first asks). It has every entry, function,
  condition and number of 26.4, and draws what vanilla draws, in vanilla's order: `ChestLoot` holds both
  evaluators to the same golden file. Nothing it has read is a thread's own: a stack's components are bytes (never an `item::PatchId`), a name
  stays a name until it is asked for.

**It asks the world through `LootLevel`** and nothing else. The game's is `Game::Tables::Level` (`loot_level.cpp`), a test's `tests/unit/loot_world.hpp`:
a new question is a virtual function there with an answer for "there is no such thing", and a new kind of condition, number or function
a case in the reader and one in the evaluator, with a line in `tests/unit/commands/loot_test.cpp` and one in the probe. What a kind does not know it says
by its name as it is read ("... is not read by this server yet"), never when it runs.

**A context is `Game::Tables::Asked`**: it has the level, the source - `draws_of(table, seed)`: a seed that is not nought, else the table's
`random_sequence` (`Shared`'s: taken out until the context is gone), else the level's own -, who pays for it (`kTheLine`, `kTheGame`) and the parameters of the caller. A place that draws by a
name or a row says them in `loot::Params` - ORIGIN, who is THIS_ENTITY, TARGET_ENTITY, INTERACTING_ENTITY, the tool, the luck: those vanilla's caller
gives its `LootParams.Builder`, read there and no others. Who needs a context makes one: `holds` (`execute if predicate`), `selects` (a selector's `predicate=`), `loot`,
`compute`, `/item`.

**A pack's table in the place of the jar's.** Wherever the game draws from a row it asks `Tables::in_place_of` (by the jar's table),
`in_place_of_row` (by the row) or `named` (by a name a tag has) first. While no pack changes any of the jar's that is one comparison: which are
others (`tables_changed_by`: those that are replaced, and those that lean on a table, a condition or a number that is) is worked out by whoever makes the
`Library`, and lies in it (`packs::Loot::tables_changed`). A new place that draws
from rows asks too, and hands on who breaks, kills or opens: a pack's table may ask what the jar's never did. A mob with a `DeathLootTableSeed` goes by
the jar's table as it is written, too: what a seed gives is vanilla's to the last draw, and the rows do not draw as it does. A block that a player mines
is asked for its table while it stands, for its block entity - and who asks about its place is told what is left there (`gone`: vanilla has removed it). A name that is neither a
row's nor a pack's is run as the jar has it (a chest whose `LootTable` is a block's).

**What the packs have of loot** is `packs::Loot`, a part of the `Library`: of each of the six registries that a pack touches *all there is*, by its name - what a pack
says, or nothing behind the name where it is the jar's still. So what is not in such a list is nowhere (a filter took the jar's away), and of a registry that is not
`touched` the jar's hold. Nobody asks it by hand: `named_loot_table`, `named_condition`... and `loot_name_there` know both, and who draws asks `drawn_loot_table`, which gives
one that makes nothing where there is none (`LootTable.EMPTY`). The packs' tags of these are in it as well (`Loot::tags`): who reads a set of them does it by `each_of_set`,
to which "#x:maps" is the list of what that tag holds (`data-packs.md`, "Tags").

**What it may cost.** Vanilla goes on for as long as a table takes. A line of a few hundred letters says one that takes days, and so do four small
files that name one another a thousand times each - so all that is done is paid for where it is done, in units of some fifty nanoseconds, out of a
purse the level has (`LootLevel::work`, a `LootWork`; `LootContext::pay`): a condition and each part of a predicate, a number that is worked out (one
that is written down is free), two draws of a binomial, a roll, an entry, each stack that is made, a name that is looked up (4). A function that
writes a component pays 32 and one for each 16 bytes of what the stack has and of what it lays on it, and 6 for each element of a list (`price_of`);
what somebody is saved as, a storage, a text that is resolved by what they come to (`LootLevel`'s own functions pay, so whoever asks them need not).
**What is new pays as well**: a case that can be made to do more by what is written in it, or by what lies in the stack, has that in its price - and a
unit that counts it (`LootWork.*`), never a clock.

- **A line has `kWorkOfALine`, 2^18 units.** Of the worst lines that were found a roll of nothing takes 8 ms for all of them, nine hundred conditions
  5, `set_components` 19 (-O2, beside other builds; without an end they were 0.3 s, 90 s and three minutes). One for all it asks: in all of its stages,
  by its command, for each of its sources, of however many entities, by however many names and in whichever dimensions. It is the run's
  (`Game::Run::Purse`, in the queue: filled as a line is come to, and put by with what waits of that line while a function runs lines of its own);
  `Game::loot_work_` points at it, every `Asked` of `kTheLine` and every `predicate=` of a selector pays from there, and `Game::have` hands it to the
  game that does something for the line. (A line that has waited is no part of a run, and has a `Tables::Line`; what is only being typed, whose selectors
  are asked for what is offered, has one of a draw's worth. Whoever calls `Game::select` outside of a line makes one, or each entity has a line's worth.)
  What comes to the end is refused -
  whatever a handler fails of then, `Invocation::fail` says that; `Run::command` and `Run::modify` say so where nobody has, once for all of the
  sources -, and nothing is done by half of it (`Tables::come_to_an_end`): a selector that was not asked to the end names nobody, in no dimension, a
  condition holds neither for `if` nor for `unless`, a stage ends its line, `/item modify` tries on copies with half of it first, `/loot` pays for
  putting the stacks down before the first is. Sources that had their turn before that have had it.
- **What the game draws by itself has `kWorkOfTheGame`, 2^15: an eighth of that, one to two milliseconds.** Each block, mob and chest for itself, in a
  line or out of one. What is behind the end is not made, and nobody is told. The dearest table of the jar's costs 1 205 units (`chests/ancient_city`,
  of two hundred rolls of each).
- A table that comes back to itself ends there (`visited`), as in vanilla. Of a pack `loot_problems` tells what names what there is not, what goes
  round in a circle, what asks for a key that its table's type does not give, and what costs more, each name as often as it is named, than a line has: such packs are not taken.

**Nothing is held while a table runs.** Its sequence is taken out of `Shared` and put back when it is done (`take_out`, `put_back`); who asks for the
same one meanwhile is of another dimension, and draws from a fork of it. With one dimension asking at a time that is vanilla's sequence to the bit;
with two in the same moment vanilla has an order here that it has not on several threads anyway.

**Maps** (`exploration_map`). Where one leads is a worker's search, as for the rows. A line that makes one, and a container that a pack's table
fills, are put off until the answers are back and then carried out again from the beginning (`Tables::wait_for_maps`, `wait_for_chest`; the table's
sequence is not moved on by what was only tried) - no more than sixteen maps each and sixty-four that wait. **A line whose result somebody takes** (`Invocation::wanted`: `execute store`, `return run`, a command block's count)
does not wait: its maps are looked for here and now, as in vanilla and as `/locate` does it, and the handler is run again with their places (`Invocation::again`, `Game::act`). The places are looked for one after
the other: with `skip_existing_chunks` what one map leads to is passed over by the next. A container asks the `MapThrottle`, as for the rows, and opens for who clicked
it. Anywhere else a map is as where there is no such place: what it was - which the jar's tables, with a filter behind every map, throw away -, and the sequence goes on.

**A stack without a count** (`set_count` to nothing) is nothing to who asks it, and keeps what is set on it: a function reads by `value_of(w, ..)` and
writes `w.one`, and only the five that ask `isEmpty()` in the jar are passed over. What is drawn is drawn.

Held to a vanilla server by `compare.py records_probe -k loot_command` (and `loot_tables`, `loot_conditions`, `loot_modifiers`, `loot_numbers`,
`loot_items`: `tools/vanilla/record_steps/loot.py`): tables, conditions and numbers whose outcome is no matter of chance. What a draw comes to
is the golden file's.
