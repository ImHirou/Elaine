# Data packs: what a world's packs hold, who has it, and what a reload does

A world has a folder `datapacks/` of packs, each a folder or a `.zip`. **They are wanted whole** (the user, 2026-12-26). The base is built for every kind of file: which packs
there are, what lies over what, and the two moments at which vanilla reads. Of the kinds themselves the first that are read are those that commands reach: **tests and their environments (`game-tests.md`), functions and
their tags, loot tables and what they are made of (predicates, item modifiers, slot sources, number providers), structure templates**. The others are a wave of their own; until then the log names them, pack by pack ("A kind of its own").

## Where things are

| Where | What |
|---|---|
| `src/server/packs/library.hpp` | `packs::Library`: what the packs that are on hold, whole, never changed once it is made. `Game::library_` |
| `src/server/packs/repository.*` | Which packs there are, which are on and in what order (`PackRepository`, `DataPackConfig`), what one is called in chat, which links may be followed |
| `src/server/packs/metadata.*` | `pack.mcmeta`: formats, overlays, features, the filter |
| `src/server/packs/files.*` | The files of one pack: a folder, an archive read by a reader of our own, or the program's own |
| `src/server/packs/own.*`, `tools/mcgen/gen_vanilla_pack.py` | The pack `vanilla`: the jar's own files, which lie in the program ("The jar's own") |
| `src/server/packs/functions.*`, `json.*`, `pattern.*` | A function's lines and the tags of functions; JSON, and the tag it stands for; Java's regular expressions |
| `src/server/packs/resources.*` | **`packs::Resources`: everything under `data/` of the packs that are on, laid over one another.** The one place that knows of order, overlays and filters |
| `src/server/packs/kinds.*` | The folders vanilla reads, at which moment each, and whether this server does |
| `src/server/packs/templates.*` | Where the templates of `structure/` lie; read by whoever keeps them (`server/templates.hpp`, `game-tests.md`) |
| `src/server/packs/allowance.hpp` | `Allowance`: what one reading may cost, in bytes read, bytes kept and steps of work; asked in every loop whose length a pack decides |
| `src/server/packs/reader.*` | `read_library`: what the start and every `/reload` make of a `Resources` |
| `src/server/packs/start.*` | The start: `find_packs`, `read_once`, `read_first` |
| `src/server/packs/keeper.*` | `packs::Keeper`, the hub's: one request after the other, a worker for each, and what came of it to every game |
| `src/server/packs/packs.*` | `Game::Packs`: a game's part - taking a library over, `load` and `tick`, lines that wait |
| `src/server/packs/timers.*` | `TimerQueue`: what `/schedule` has put off (`Shared::timers`) |
| `src/server/commands/datapack.cpp`, `schedule.cpp` | `/datapack`, `/reload`; `/schedule` |

## Whose it is

- **What there is and what is on is the hub's** (`Keeper`), and every game has the same `Repository`, as it was when it was last looked at: that is what
  a command answers by. `world.json` keeps which are on (`data_packs`: vanilla's `DataPacks` of `level.dat`, from where an import takes it), and which were
  there and off: a pack in neither list is new to the world, and is switched on.
- **The Library is one for all games**, by a `shared_ptr` to what nobody writes. Nothing in it is a thread's own: a stack's components are bytes there, never an
  `item::PatchId`. It has a number (`version`): whoever keeps something worked out of one compares that.
- **What `/schedule` puts off is the server's one**, behind a mutex of its own, for any game may write it; the time it goes by is the overworld's, and the overworld's
  game runs it. A tick asks one number whether anything is due, and takes the mutex only then.

## What lies over what

`packs::Resources` answers, for any folder of any kind, "all that is under `data/<namespace>/<folder>/`": `each(folder, ending, fn)` calls `fn(id, stack)` for every identifier, `stack` being
the files that say something of it, the lowest first, and `read` has the bytes of one. **Whoever reads a kind asks this and nothing else of a pack**: no other code knows of order,
overlays or filters.

- The packs that are on lie over one another, the last on top. Of anything but a tag the last of a stack is the one that counts (`stack.back()`); a tag is what the whole stack
  says, from the last on that says `replace`.
- Within a pack its overlays for this version lie over it, the last on top: a pack has one file of a name.
- A pack's `filter` takes away what the packs *below* it have, whatever kind it is, never its own.
- Identifiers come in the order of `Identifier.compareTo`: by the path, then the namespace.
- **The jar's own files lie among them**: they are the pack `vanilla`, which has its place in the order like any other. What a pack below it says of a name the jar has does not count; what a filter over it takes away is
  not there. `own(resource)` says of a file that it is the jar's. (A loot table, a predicate, a number that is the jar's still has its name in the `Library` and nothing behind it, and is
  read when somebody asks for it: `mining-and-loot.md`.)

## The jar's own

What the jar's data pack holds this server has as tables, made of it by `tools/mcgen`. It has the files themselves as well: `vanilla_pack.deflate`, all of its JSON in 276 KB of the program, and the structures by their names.

- **Without a pack nobody looks at them**: there is no `Resources` then (`Opened::resources` is null, `read_library` is handed none), and not a page of them is read.
- **A kind is read when a pack touches it, and then whole** - the jar's files and the packs', by one reader, into what the table is for the program's own. `Resources::touched(folder)` is that question: a pack has a file of the kind, or a
  filter has taken one of the jar's, or one of the two is so of a tag that the jar's files of the kind name (`#planks`: its recipes; the generator writes down which each kind names, and what those are made of). Where the answer is
  no, the generated table holds and the reader has nothing to do. It says yes too often rather than once too seldom: that costs milliseconds, not a mistake.
- **So a reader is held to the generator**: given the jar's files alone it makes the generated table, row for row.
- They are deflated a kind at a time and unpacked when the first file of it is read. All of it: some 5 ms to unpack, 15 to parse; to lay all 9777 names among the packs' another 5 to 10. (Measured beside other work.)

## Two moments

Vanilla reads packs at two moments (`WorldLoader.load`), and every kind belongs to one of them (`kinds.cpp`: `When`):

- **Once, before the world is opened**: `RegistryDataLoader.WORLD_REGISTRIES` and `DIMENSION_REGISTRIES` - what a world is made of and what a client is told of as it logs in: biomes and what makes them,
  dimensions, enchantments, damage types, variants, trims, dialogs, tests. A `/reload` does not touch them. The place is `packs::read_once` (`start.cpp`), which `main` calls ahead of `open_world`: it
  has the `Resources` in its hand (`WorldInfo::packs.resources`), and what it makes is `WorldInfo`'s to keep. For that, which packs are on is known before the world is opened: `find_packs` looks for it in
  `world.json`, in the `level.dat` of a world that is to be imported, or in the settings.
  Read of them today: the tests and their environments (`packs::read_tests`).
- **With the start and with every `/reload`**: `ReloadableServerRegistries.RELOADABLE_REGISTRIES` (loot tables, predicates, item modifiers, number providers, slot sources, advancements, recipes), the functions, the
  tags of every registry, the templates. The place is `read_library`, which the start (`read_first`) and the keeper's worker call with a `Resources` each; what it makes is the `Library`.

## A kind of its own

A reader is a function that asks a `Resources` whether its kind is `touched`, and if so goes through the folder and makes something of each file. To add one: write it (`reader.cpp` for what a reload reads, called from `read_library` in vanilla's order; a file
of its own, called from `read_once`, for what is read once), put what it makes where its games find it - the `Library`, or `WorldInfo` -, and set the `read` of its row in `kinds.cpp`: that takes it out of the
warning. A row that is there and not read is counted in one line a pack ("The data pack file/x holds what this server does not read yet: 12 of recipe, 3 of tags/block").

## What is read

`function/*.mcfunction`, `tags/function/*.json`, `loot_table/*.json`, `predicate/*.json`, `item_modifier/*.json`, `slot_source/*.json`, `context_int_provider/*.json`, `context_float_provider/*.json`, `structure/*.nbt`, at any depth, in every
namespace.

- **A function whose line is wrong is not there**, nor is a tag that needs it. Each line is read once with the server's commands (a registry of the reading's own:
  `Game::fill_commands`). The log has vanilla's words, and the line's number is that of the file. A macro's lines are held against `StringTemplate` alone: what they come to is known when they are run. A line that
  names a command, or a form of one, that this server lacks is wrong as well, and takes its whole function with it: the log says which.
- **What a line may do is `function-permission-level`, and is asked while it is read, never when it is run** (`CommandFunction.fromLines` parses with the reading's rights; `ExecuteCommand` asks nobody). It is
  `Library::level`: every line of every function is parsed with it, a macro's too when it is called. Who *runs* a function is another matter: `load`, `tick` and what `/schedule` put off are run by a gamemaster (2),
  whatever the level, and a function that somebody calls by that one.
- **A table, a predicate or a modifier that is wrong** is a registry that cannot be loaded: a reload fails ("Reload failed; keeping old data"), and all stays as it was. At the start it is left out
  and named; vanilla does not start then.
- An item modifier or a slot source that is a list is wrong, though what somebody types may be one (`LootItemFunctions.TYPED_CODEC`, `SlotSources.TYPED_CODEC`).
- **A structure is listed and not opened** (`Library::templates`): it is read when somebody first asks for it, out of its file as that is then, whatever version wrote it (`game-tests.md`, "By name"). So one
  that is broken fails no reload, and an archive with structures stays open for as long as the library that has them. World generation places the jar's still.
- **What these name has to be there**, in a pack or in the jar (`loot_problems`): a table that names one that is not, or that comes back to itself by others, fails the reload as a mistake in it does. So does a filter that
  takes away what one of the jar's own still names.
- **A line of a function may name what the same packs hold** (`loot spawn ~ ~ ~ loot my:table`): the registry the lines are read by has the library that is being made (`cmd::Registry::names_of`), never a game's - which is
  why the functions are read last.
- JSON becomes the tag that `JsonOps` over `NbtOps` makes of it, and is read by what reads the same thing typed as SNBT: `read_loot_table`, `read_loot_condition`,
  `read_item_modifier`, `read_slot_source`, `read_loot_number` (`mining-and-loot.md`).

**Packs with a feature.** `minecart_improvements`, `redstone_experiments` and `trade_rebalance` are there as in vanilla and cannot be switched on: "required flags are not enabled in this world",
which is what vanilla says in a world that was not made with them. None is made with them here, for none of the three is built; a world of vanilla's that has one goes on
without, and the log says so. `vanilla` cannot be switched off: what it holds is in the program.

## A reload, in its order

1. `/reload` (or `enable`, `disable`) answers in vanilla's words and asks the hub (`PackRequest`). A line returns what vanilla's returns.
2. The hub has a worker do it: look at the folder again (`/reload` alone), work out which are on, lay them over one another, read what a reload reads. One request at a time.
3. It failed: the game that asked says so. Else the new library goes to **every game but the overworld's**; each takes it over at the top of its next loop and
   says that it has it. (What its players are told of it: "What a client is told".)
4. When the last has said so, **the overworld's game takes it over**: it is the one that runs functions, so what they do in another dimension finds the same packs there. (A
   game that stands is not waited for.)
5. Its next tick of a game that runs begins with `#minecraft:load`, then `#minecraft:tick` (`ServerFunctionManager.tick`, the first thing of `tickChildren`), at
   `getGameLoopSender`: the world's spawn, a gamemaster's rights, nobody told. (A server that nobody is on - `pause-when-empty-seconds` - runs neither, as in vanilla; what its console asks of the packs is done.) What `/schedule` put off runs right behind the overworld's game time (`ServerLevel.tickTime`).

**Lines that wait.** Vanilla stands still while it reads; here everything goes on. So that a line that is typed behind a `/reload` finds what the packs hold then, the
lines of whoever asked, and every line about packs by whomever (`reload`, `datapack`, `function`, `schedule`), wait in that game until the answer is there, and are run in their order, each as if typed then
(`Packs::waits`). `/stop` waits for nothing, and **a line that is not about packs for two seconds at the most**: a `/ban` does not hang on what somebody has put into a pack. A player has 32 waiting at the most, the
console a thousand. Who goes to another dimension has its lines with it (`send_along`): they are done there when the hub says that all that was asked before is (`PackRequest::kWait`). Those of a player who has left
are not done, and the log says so; what still waits when the server stops is done or named as every last line is (`Game::run_last_lines`).
`/place template` of a large structure that is not in memory waits in the same way, for the worker that reads it (`Packs::reads_first`), and what the same source types behind it waits for the line.
**Whoever has another way in for typed lines asks `Packs::waits` first.** (What comes by RCON is the console's, and is answered when its line is done: its listener waits with it.)

`/datapack list` and `create` ask the disk, so they are answered when a worker has looked: a loop or more later. What they return is what was known when they were run. Where nobody is shown the answer (a function that
runs by itself) `list` returns that and asks nobody.

**Whose thread it is.** A reading is seconds: to the workers it is worth more than all they have to do (`kNobodyBehind`), so nothing goes behind it while there is another for what is long. A server with one such worker
(a machine of two processors) has a thread made for each reading, which gives way to every other. **A stop waits for none**: `Keeper::stop`, called as the hub hears of it, sets the flag that every `Allowance` looks
at, and the reading ends within a line or a file.

## What a client is told

Vanilla tells every client everything with every reload (`PlayerList.reloadResources`): its advancements anew, all tags, what its screens ask about recipes, its recipe book. **Here a client is told what is another than it
has**: `Library::parts` has of the tags, the recipes and the advancements the version of the library that last changed them, a player what it was last told (`Player::packs_told`, which goes along to another
dimension), and `Packs::tell_some` tells two players a loop until all have it. Today none of the three comes from a pack, so nothing is told. Whoever reads one of them out of packs sets its version in
`parts_of` (`library.cpp`) where what is *sent* of it differs, and has `tell` send the library's.

What it costs then (500 players, measured with nothing else running): the tags are 16 KB a player and one frame for all, the recipes 2 KB; the book and the advancements are each player's own, 15 to 35 KB, put together
and deflated for it alone - 1.4 ms of the tick for one with 300 criteria met, 3.4 ms for one with 1000. All in one tick that is 0.7 to 1.7 s, which is why it is two a loop: 3 to 7 ms, and twelve seconds for all.

## What it costs

- No pack: a listing of an empty folder at the start; one test of a flag in the overworld's tick (`functions_tick_`), a store and a comparison of a number (`TimerQueue::due`). No file of the jar's is unpacked, listed or read.
- A start (release, a flat world, a laptop with other work on it; the middle of nine): without a pack the server listens after 42 ms (the fastest 23) with 23 ms of processor time behind it and has 31 MB in memory; with one
  of 5000 functions of 20 lines and a tag of all of them after 1.3 s (0.9), 0.75 s of processor time, and 42 MB. Nearly all of it is the lines, each held against the commands there are: some 7 us a line. A reload of the same
  pack is as long, on a worker.
- A reload costs no tick anything but the taking over, a pointer; what clients are told of it is above.
- `load` and `tick` are places in the library: no name is looked up for them, and a line of theirs is read when it is first run and kept (`command-execution.md`, "Read once").

## Limits

What stands in a pack is somebody else's number, so each has an end. **All packs of one reading together** (`Allowance`, `allowance.hpp`): 512 MiB read, as it lies there and as it is unpacked; 256 MiB of memory kept of
them; 2000 million steps of work, which are some twenty seconds of one processor. Five thousand functions of twenty lines with tags of thousands of entries are a fortieth of the steps, a fifteenth of the memory and next to nothing of the bytes.
Whoever writes a reader says to it what each thing costs *before* doing it, in every loop that a pack decides the length of, and stops where it is refused.

**A pack that goes over one is refused**: the one that took the most of what ran out, and the log says what that was. A reload fails then, and all stays as it was; at the start the packs are read again without it - with
a third that is refused none is read but the program's own.

One by one: a file 16 MiB, JSON 8 MiB and as deep as a tag (512), a `pack.mcmeta` 1 MiB, an archive's list 32 MiB, 250 000 files a pack, a name 1024 bytes, folders 64 deep (a folder with more in it than that is no
pack), a line 2 000 000 characters (vanilla's), a regular expression 20 000 steps and two million tries a name, what is put off 100 000 and 64 MiB of names, what one game has asked of the hub and has no answer to 32.

**Memory at its worst: 800 MiB** beside what the server has: 256 of the packs that are read, 256 of those they take the place of, and up to 250 while one file is unpacked, made JSON and a tag.

A name in an archive that would leave the pack (`..`, an absolute one) is none. No link is followed, and a pack that has one is none, unless `allowed_symlinks.txt` beside the world's folder allows its target
(`DirectoryValidator`; prefixes, `[glob]`, `[regex]`): then a link *to* a pack is one, and links within a pack are passed over.

**A file of the world's that is there and cannot be read stops the start** (`world.json`, of an import `level.dat`): it says which packs are off, and without it every one would be on again, and be written so.

## Where this differs from vanilla

- Between a reload and its end the game goes on. A line of the *same function* or command block tick behind a `/reload` still finds what was there before; in vanilla it finds the new.
- The games take a new library over one after the other, each between two of its ticks: for a loop a command that reaches into another dimension may find the other's there.
- A reload tells a client only what is another than it has, today nothing ("What a client is told"). What a player could see of vanilla's: an advancements screen that is open is emptied and filled again, and loses
  the tab that was chosen; here it stays as it is.
- A line that is typed behind a `/reload` and has nothing to do with packs is done after two seconds at the most, whether they are read or not.
- A pack that takes more than there is for a reading is refused ("Limits"); vanilla reads it for as long as that lasts, or dies. No more than 100 000 functions can be put off at a time.
- `/datapack list`, `create`: above. `vanilla` cannot be disabled.
- A pack with a mistake in a table, a predicate or a modifier does not keep the server from starting.
- An overlay called `..` is a mistake (vanilla's pattern lets it through, and it is the folder of all packs).
- A filter's regular expression that refers back (`\1`, `\k<name>`), has a flag of `(?m)` or `(?x)`, or a class such as `\p{L}` is refused (`pattern.hpp` has the list): then that pack's *whole* filter is not applied, and
  the log says which expression it was. One that takes more than two million tries matches nothing.
- `true` and `1` are one thing in a tag, and what reads a file is given a tag: `"add": 1` or `"chance": true` is taken, where vanilla says "Not a boolean", "Not a number", and does not reload. What vanilla takes is taken.
- A macro's variable may be called by any character that is not ASCII; in vanilla by letters and digits (`Character.isLetterOrDigit`): `$say $(a–b)` is no function there, and here is one that nobody can call but
  with an argument of that name.
- Of a world that is only read (`saving.world`) the packs are read, and `/datapack create` fails.
- While a tag of functions is put off, vanilla suggests nothing for `/schedule clear`; here the functions are suggested.
- A link that is not absolute is followed from where it lies; vanilla looks from where the server was started.

## Compared by

`compare.py records_probe -k packs -k datapack -k schedule` (`record_steps/packs.py`, which writes packs into the folder of either server's world); scenarios `packs_*`; unit suites `Pack*`, `Packs`,
`TimerQueue`. (`Packs.AViewHasWhateverLiesUnderData` holds the layering to kinds that nobody reads.) The Python of the tests makes its archives with `zipfile`, the unit tests theirs byte by byte.
