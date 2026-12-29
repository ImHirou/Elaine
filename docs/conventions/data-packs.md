# Data packs: what a world's packs hold, who has it, and what a reload does

A world has a folder `datapacks/` of packs, each a folder or a `.zip`. **They are wanted whole** (the user, 2026-12-26), and every kind of file that vanilla 26.3 reads out of one is read here ("What is read"); what of a kind is refused or left out stands with
the kind, and under "Where this differs from vanilla". Why it is built as it is, and what was counted for it: `docs/data-packs-design.md`.

This file goes from what holds for all kinds to each by itself: which packs there are and what lies over what; when each kind is read, and how a reader is written ("A kind of its own"); the numbers of what packs bring, and what is left when a pack goes; tags; how the program's tables come to
say something else, and who may read them; a reload, and what clients are told. Then kind by kind: what a client is told of, recipes, enchantments, clocks and dimension types, dimensions, the ground, biomes. Other kinds have their place in another file: loot tables and what they are made of in `mining-and-loot.md`, advancements in
`records.md`, trades in `trading.md`, trial spawners in `spawning.md`, block transformers in `item-stacks.md`, what enchants a mob's things in `mob-ai.md`, tests and structure templates by name in `game-tests.md`, features and structures of world generation in `world-generation.md`, the attributes of a place in `time.md`. At the end: what all this costs, its limits, where it differs from vanilla.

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
| `src/server/packs/kinds.*` | **The table of kinds**: the folders vanilla reads, at which moment each, and its reader here, if it has one |
| `src/server/packs/reading.*`, `record.*`, `read/*.cpp` | What a reader is given and how it says what is wrong; a record read field by field; the readers, a file each ("A kind of its own") |
| `src/server/packs/templates.*` | Where the templates of `structure/` lie; read by whoever keeps them (`server/templates.hpp`, `game-tests.md`) |
| `src/server/packs/numbers.*`, `src/proto/registries.*` | Which number everything has that packs bring; the registries of this run ("Numbers") |
| `src/server/packs/once.hpp` | `packs::Once`, WorldInfo's: what the server's tables are with what is read once |
| `src/server/packs/told.*`, `config_burst.*` | `packs::Told`: what a client is told of the entries that packs bring ("What a client is told"); `packs::ConfigBurst`: the bytes that whoever logs in is sent |
| `src/server/packs/standstill.*` | How everybody stands while the program's tables are changed; `packs::InForce`: what has been changed of them ("The switch") |
| `src/server/packs/tags.*`, `named_tags.*`, `tag_tables.*`, `followed.*`, `of_the_start.*` | The files of a tag, resolved; tags of what a `/reload` reads anew; the program's tables by a pack's tags; what is read once and goes by tags that are read again ("Tags", "Four ways to keep a table") |
| `src/server/packs/environment.*`, `attributes.*`, `places.cpp` | The attributes of a place: what dimension types, biomes and timelines say of them (`time.md`) |
| `src/server/packs/enchantment_effects.*`, `src/server/entities/enchantment_effects.*` | What enchantments do: as their files say it, and at work |
| `src/server/packs/world_templates.*`, `src/server/loaded_template.*` | The templates that world generation may come to: their files, and one as rows (`world-generation.md`, "Structures of data packs") |
| `src/server/packs/fingerprint.*` | What packs say of world generation, in one word that a world keeps ("Biomes") |
| `src/base/live.*`, `rows.hpp` | Tables of the program that may come to say something else ("Four ways to keep a table") |
| `src/proto/tags.*` | `proto::Tags`: the tags of every registry by their names, and the packet of them |
| `src/proto/static_data.*` | What a client is sent as it is configured, made of the program's and of what packs brought: `build_config_burst` |
| `src/server/packs/allowance.hpp` | `Allowance`: what one reading may cost, in bytes read, bytes kept and steps of work; asked in every loop whose length a pack decides |
| `src/server/packs/reader.*` | `read_library`: what the start and every `/reload` make of a `Resources` |
| `src/server/packs/start.*` | The start: `find_packs`, then `read_packs`, both ahead of the world |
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
- **A kind is read when a pack touches it, and then whole** - the jar's files and the packs', by one reader, into what the table is for the program's own. `Reading::wants(folder)` is that question: a pack has a file of the kind, or a
  filter has taken one of the jar's, or a tag that the jar's files of the kind name holds something else than the jar's (`#planks`: its recipes; the generator writes down which each kind names, and what those are made of). Where the answer is
  no, the generated table holds and the reader has nothing to do. It says yes too often rather than once too seldom: that costs milliseconds, not a mistake.
- **So a reader is held to the generator**: given the jar's files alone it makes the generated table, row for row.
- They are deflated a kind at a time and unpacked when the first file of it is read. All of it: some 5 ms to unpack, 15 to parse; to lay all 9777 names among the packs' another 5 to 10. (Measured beside other work.)

## Two moments

Vanilla reads packs at two moments (`WorldLoader.load`), and every kind belongs to one of them (`kinds.cpp`: `When`):

- **Once**: `RegistryDataLoader.WORLD_REGISTRIES` and `DIMENSION_REGISTRIES` - what a world is made of and what a client is told of as it logs in: biomes and what makes them,
  dimensions, enchantments, damage types, variants, trims, dialogs, tests. A `/reload` does not touch them. What the readers make of it is `WorldInfo`'s to keep, for as long as the server runs (`WorldInfo::once`).
  What there is of them: "What is read".
  **What a file of these names it finds among what is read once and what the program has**: a predicate, an item modifier, a number, a loot table of a file is not there yet ("Registry does not exist"), and may stand in it written out alone.
- **With the start and with every `/reload`**: `ReloadableServerRegistries.RELOADABLE_REGISTRIES` (loot tables, predicates, item modifiers, number providers, slot sources, advancements, recipes), the functions, the
  tags of every registry, the templates. The place is `read_library`; what it makes is the `Library`.

**As the server starts both come ahead of the world, one behind the other** (`WorldLoader.load`; `packs::read_packs`, which `main` calls before `open_world`), of one `Resources`: a pack that is refused in either is in neither. For that, which
packs are on is known before the world is opened: `find_packs` looks for it in `world.json`, in the `level.dat` of a world that is to be imported, or in the settings. A `/reload` is the second alone, on the keeper's worker.

## What is read

`kinds.cpp` has the list that counts. At any depth, in every namespace:

| When | Kinds |
|---|---|
| with the start and every `/reload` | `function/*.mcfunction`; `loot_table/`, `predicate/`, `item_modifier/`, `slot_source/`, `context_int_provider/`, `context_float_provider/`; `recipe/`; `advancement/`; `structure/*.nbt`; `tags/**/` of functions, of every registry, and of what this row reads anew ("Tags") |
| once: small things | `villager_trade/`, `trade_set/`, `trial_spawner/`, `enchantment_provider/`, `block_transformer/`; `enchantment/`, `damage_type/`; `test_environment/`, `test_instance/`; and what a client is told of: the variants and voices of animals, `sulfur_cube_archetype/`, `painting_variant/`, `jukebox_song/`, `instrument/`, `trim_pattern/`, `trim_material/`, `banner_pattern/`, `decorated_pot_pattern/`, `chat_type/`, `dialog/`; `block_sound_set/`; `dispense_behavior/`; `world_clock/`, `timeline/` |
| once: what a world is made of (`Kind::refuses`: a mistake keeps the server from starting) | `dimension_type/`, `dimension/`; of `worldgen/`: `world_preset/`, `flat_level_generator_preset/`, `biome/`, `multi_noise_biome_source_parameter_list/`, `noise_settings/`, `noise/`, `density_function/`, `material_rule/`, `material_condition/`, `carver/`, `feature/`, `placed_feature/`, `block_state_provider/`, `structure/`, `structure_set/`, `template_pool/`, `processor_list/` |

All but functions and templates are `.json`.

**What several kinds have in them is read in one place**: a number that is drawn (`IntProvider`: `int_provider.hpp`; a loot table's, which asks its context as well, is `LootNumber`), a set of a registry's entries (`NamedSet`), a list by weights (`read_weighted`), a block state that is
provided and a question about blocks (`StateProvider`, `BlockPredicate`: `state_provider.hpp`), a noise by its parameters and a seed (`worldgen/normal_noise.hpp`). They know no game: what they ask is a `StateLevel`. **It has so much work to give** (`pay`: a unit is some fifty nanoseconds), and whoever answers a question or adds a kind pays for what it goes through - a layer of a noise, everybody who might be in the way -, not for having been asked. When that is spent, or where vanilla ends in an exception (`throws`: a number its property cannot be, a list of which nothing is possible, a number between ends that no int counts: `Draws::threw`), it is `over`, and nothing is made. **No number of a file is trusted to stay one**: a float that is multiplied may be infinite and what a noise makes of that is NaN, so an index out of it goes through `java_int` or is the first, as in Java. It has two pairs of heights: the level's, for what lies in the world, and what its generator fills (`gen_min_y`, `gen_height`), for a `VerticalAnchor`. All kinds there are of each are
there, though the jar's own files in these folders use four. (Features have rows of the same kinds, made by `FeatureRows`: `world-generation.md`, "Features of data packs".)

- **A function whose line is wrong is not there**, nor is a tag that needs it. Each line is read once with the server's commands (a registry of the reading's own:
  `Game::fill_commands`). The log has vanilla's words, and the line's number is that of the file. A macro's lines are held against `StringTemplate` alone: what they come to is known when they are run. A line that
  names a command, or a form of one, that this server lacks is wrong as well, and takes its whole function with it: the log says which.
- **What a line may do is `function-permission-level`, and is asked while it is read, never when it is run** (`CommandFunction.fromLines` parses with the reading's rights; `ExecuteCommand` asks nobody). It is
  `Functions::level`: every line of every function is parsed with it, a macro's too when it is called. Who *runs* a function is another matter: `load`, `tick` and what `/schedule` put off are run by a gamemaster (2),
  whatever the level, and a function that somebody calls by that one.
- **A table, a predicate or a modifier that is wrong** is a registry that cannot be loaded: a reload fails ("Reload failed; keeping old data"), and all stays as it was. At the start it is left out
  and named; vanilla does not start then.
- An item modifier or a slot source that is a list is wrong, though what somebody types may be one (`LootItemFunctions.TYPED_CODEC`, `SlotSources.TYPED_CODEC`).
- **A structure is listed and not opened** (`Library::templates`): it is read when somebody first asks for it, out of its file as that is then, whatever version wrote it (`game-tests.md`, "By name"). So one
  that is broken fails no reload, and an archive with structures stays open for as long as the library that has them. World generation has its own, as they were when the server started (`world-generation.md`, "Structures of data packs").
- **An advancement** may name a predicate, a loot table, a recipe that it asks for: those have to be there. A parent, a function it runs and a recipe it gives need not
  (`records.md`, "Of data packs"). An icon with a component that this server does not read is shown without any, and the log says so. One that asks whether
  somebody is in a structure of which chunks keep no boxes is there and is told no; the log names it (`records.md`, "What is left out").
- **What these name has to be there**, in a pack or in the jar (`loot_problems`): a table that names one that is not, or that comes back to itself by others, fails the reload as a mistake in it does, and so does a table that asks for what its
  `type` does not give (26.4: a chest's whose count goes by the tool's fortune; a condition that asks for a tool there is only never so: `LootValidation`) - also one of the jar's, by what a pack has put in the place of what it names. So does a filter that
  takes away what one of the jar's own still names.
- **A line of a function may name what the same packs hold** (`loot spawn ~ ~ ~ loot my:table`): the registry the lines are read by has the library that is being made (`cmd::Registry::names_of`), never a game's - which is
  why the functions are read last.
- JSON becomes the tag that `JsonOps` over `NbtOps` makes of it, and is read by what reads the same thing typed as SNBT: `read_loot_table`, `read_loot_condition`,
  `read_item_modifier`, `read_slot_source`, `read_loot_number` (`mining-and-loot.md`).

**Packs with a feature.** `minecart_improvements`, `redstone_experiments` and `trade_rebalance` are there as in vanilla. A world has the features it was made with (`Config::features`; `data_packs.features` of `world.json`, `enabled_features` of a `level.dat`), for good: those
that the packs of `initial-enabled-packs` ask for as it is made. The pack that holds one is on then and cannot be switched off; in any other world it cannot be switched on ("required flags are not enabled in this world"). **`trade_rebalance` is nothing but files**, which lie in the program (`trade_rebalance.deflate`,
`packs::feature_files`) and are read like any pack's; nothing in the code asks for the flag, and a client is told of it (`update_enabled_features`). The other two are features of code that are not built: no world is made with them here, one of vanilla's that has them goes on without, and the log says so
(`kFeaturesThereAre`, metadata.hpp). `vanilla` cannot be switched off: what it holds is in the program.

## A kind of its own

**To read a kind is to have a reader in its row of `kinds.cpp`** (`Kind::reload`, or `Kind::once`: whichever its moment is). There is no other list: from then on it is called at that moment, the jar's files of the kind lie among
the packs', the entries that packs add to its registry have numbers - and it drops out of the warning. A row without one is counted in a line a pack ("The data pack file/x holds what this server does not read yet: 12 of advancement,
3 of tags/block"), and nothing of what the packs have of it is anywhere to be seen.

A reader is one function, in a file of its own under `src/server/packs/read/`, declared in `read/readers.hpp`. It is given a `Reading` (`reading.hpp`) - the files, the numbers of every registry, the tags, and where to say what is
wrong - and what it makes goes into the one thing it is handed: a part of the `Library`, or rows of `Once` in the place of the program's.

```cpp
void read_songs(const Reading& r, Once& out) {
    if (!r.wants("jukebox_song")) return;                      // no pack touches it: the program's rows hold
    const Numbers::Of& songs = r.numbers.of("jukebox_song");
    auto rows = r.rows<food::JukeboxSong>("jukebox_song", food::jar::kJukeboxSongs);  // by number: the jar's as they are, and for
    r.each("jukebox_song", [&](const Element& e, std::string& why) {                  // each that packs add one that does nothing
        Record song(r, e, why);
        song.sound("sound_event");                             // by its name, or written out: how a pack has a sound of its own
        const float seconds = song.number("length_in_seconds", kAboveNought);
        const i32 signal = song.whole("comparator_output", 0, 15);
        song.shown_text("description");                        // every field the codec has, those too that nothing here uses
        if (!song.good()) return false;
        rows[songs.find(e.id)] = {ticks(seconds), static_cast<u8>(signal)};
        return true;
    });
    out.rows.take(food::kJukeboxSongs, std::move(rows));
}
```

**`tests/unit/packs/example_test.cpp` is that one whole**, with its oracle and its packs: a copy of it is where the next begins. **It reads every field the codec has, those too that nothing here uses**: a file that vanilla refuses is refused.

- `each` goes through the entries in vanilla's order, the jar's among them (`e.own`), reads each, and enters what `fn` says is none (`Problems::wrong`) with its pack and its file; so it does with a file that is no JSON. What is wrong of no one
  file - two that name one another - the reader says itself: `r.problems.wrong("recipe", why)`.
- **A field is read by `Record`** (`record.hpp`): by its name, with what may stand there, as vanilla's codec takes it out of JSON - `true` is no number, a field that is null is not there - and says it in vanilla's words. A reader asks for all it needs and looks once whether it is
  good. For what somebody else's reader takes - a predicate, a text, a stack - it has the same field as a tag.
- **It writes what it makes and nothing else.** What another registry has it finds by `r.numbers` and `r.tags()`, which are there before the first reader runs, never by asking another reader: so files name one another in whatever order they are read.
- **Of a registry whose kind has no reader it finds the jar's entries** (there is none such today; the next version may bring one), by their names, their numbers and their tags (`Numbers::of`), and of what a pack has nothing: who names that is told that there is none, as of any name there is not. It asks `r.numbers`, never `reg::registries`, which has no
  names of a registry that no client is told of until somebody reads it. And two kinds that name one another in one pack - a biome and what grows in it - are readable with the second of them, not with the first.
- **Its rows begin as `r.rows(folder, the program's, none)`**: of the jar's entries the program's own - constants name them, and one that a filter took keeps its row -, and behind them, for each that packs add, `none`: what an entry is that does nothing.
  For an entry whose file is wrong has its number all the same ("What becomes of what is wrong"), and that is its row. Say what `none` is with care: a painting of no size, a song that never ends are worse than nothing.
- **A field may take an entry's name, or the entry itself, written out where it stands**: `RegistryCodecs.holder(registry, codec)` in the class, `Record::holder` here - and `Record::sound` for a sound event, which is the one most kinds have. Only `RegistryCodecs.holder(registry)` is
  `Record::entry`, a name and nothing else.
- What follows from its rows it works out where it makes them, not when somebody first asks: a `static` that is filled once is made of what held then.
- A part that says what the last one said (`r.last`) is handed on as it is: whoever keeps something worked out of a part compares pointers, and a client is told of what is another.
- A loop that a file decides the length of asks `r.files.may()` ("Limits").

**What becomes of what is wrong**: a `/reload` fails, and all stays as it was. As the server starts it is left out and named, and the rest is there - but of what a world is made of (`Kind::refuses`: world generation, dimensions
and their types) nothing may be wrong, or the server does not start and says which file of which pack it was: what is generated is there for good. (`read_once` reads again without what is left out, for another file may have named it.)
**That is of the packs' files. One of the jar's own that is read once and is wrong stops the start**, for nobody else says what is in it: a filter that takes an enchantment away takes the tags with it that name it, and by those go what armorers sell and what a mob's things are enchanted with. A vanilla server does not start then either ("Unbound values in registry
minecraft:enchantment: [minecraft:knockback]"), and not even where the pack says the two tags anew, for two of its loot tables name it; here those are left out and named, and the server runs (scenarios `enchant_one_of_the_jars...`, `enchant_a_filter...`; vanilla tried by hand, 2026-12-27).

- **What is read once and is wrong is not gone.** Its file is there: it has its number and its name, and whatever has it keeps it - a sword its enchantment, a wolf its coat -, in every file it is written to, until somebody has mended it. Meanwhile it does nothing: it is in no tag, nobody
  is offered it or draws it, and who names it - a command, another file - is told that there is none (`reg::has` says no, `reg::carried` yes; `Numbers::Of::wrong`). Only what a mob or a stack is said to be in a tag of its own may name it, for a saved one is read the same way.
- **A pack that is left out whole** - it is over a limit, it is an archive that cannot be opened, a folder that nobody may read, a `pack.mcmeta` with a mistake in it - is looked through by the names of its files (`goes_without`, start.cpp): with one of a kind that `refuses` among them, or one that the world has given
  a number to, the server does not start, and no more does it where that cannot be told. A pack that somebody has taken out of `datapacks/` is gone, as in vanilla; so is one that is there and that the world never had on.

**The oracle.** `Reading::whole` has a reader read the jar's files though no pack touches them, and what it makes then has to be the generated table, row for row: two programs in two languages that agree on every value.
`tests/unit/packs/oracle.hpp` has the frame - `oracle::Jar`, `oracle::same_rows`, which names the first row that differs and what in it does -, and **a reader has its oracle before it is shown a pack**. What the generator folded - inlined,
merged, sorted - the reader folds too, or the test does and says so. **It asks twice**: of the jar's files, and of the same files as a pack's (`oracle::Twice`: `x:13` beside `minecraft:13`), whose rows have to be the jar's once more. The first question alone is answered by a reader that reads nothing, for its rows begin
as the program's. And **what no file of the jar's says no oracle sees**: a field that none of them has, an entry written out where all of them name one. That is a list at the head of the reader's test, with a pack for each.
In both frames, `oracle.hpp`'s and that of a pack by hand (`PackNumbers::run`), the registries are as the server has them (`takes_entries`): what a pack brings has a number once its kind has its reader in `kinds.cpp`. (`run_all` numbers every kind: it is for the tests of the numbers, not for a reader's.)

## Numbers

Everything that has a name in a registry has a number, by which our tables, packets and files know it.

- **An entry of the jar's has the number it has in `proto/gen`**, a constant: `reg::enchantment::kSharpness`. What packs add comes behind the jar's, without a gap. A client numbers what it is told in the order it is told
  (`NetworkRegistryLoadTask`), so our order is as good as vanilla's; a player may notice that a pack's painting stands last in a list and not between the others.
- **Whoever checks a number from outside asks `reg::enchantment::has(n)`**; who goes over all there are takes `reg::each`, or goes to `count()` and asks `has()` of each - not every number has an entry to be had -; who draws one takes `reg::to_draw` and `reg::drawn` (`Game::random_entry`); who wants a name looks into
  `names()`, who has one asks `reg::find`. `kCount` and `kNames` are the jar's: the length of the program's own tables. A count is a load; where a hook runs with every entity, take it once.
- They are taken from the names of the files, ahead of all reading (`make_numbers`), for the registries whose kind has a reader, and put in place before the world is opened; a `/reload` changes none.
- One of the jar's that a pack's filter takes away keeps its number and its row - constants name them -, but has no name and is not there: `has` says no. (A client is told of it all the same, for numbers must not move: one entry more in its lists than vanilla's. A stack that it sends with one comes without it, and nobody is
  thrown out for that.) A tag of the jar's that names it is none ("Couldn't load tag {} as it is missing following references": `read_tags`).
- One whose file is wrong has its number and its name, and is not to be had either: "What becomes of what is wrong".
- A registry has 65 535 entries at the most in one run, and of what a mob is one of 254 (`entity::Cold::variant` is a byte). In a file as many again may have come and gone; of structures 32 768 in all (a chunk's box has fifteen bits for one).

**In a file of ours an entry keeps the number that the world has given it, for good.** `world.json` has the names of all that packs ever added (`registries`: of each registry how many the jar had, and the names in the order they came), written before
anything else can hold a number; one is never given twice, whatever goes and comes. So a file's number and this run's part as soon as a pack is gone that another came behind:

- who reads a file asks `reg::from_file(registry, n)`: the number here, or `kGone` - of what was a pack's that is gone, and of a number that the world has given to nothing: its world.json is older than the file then, which the log says once;
- of a file that an older version of the game wrote the number is that version's: `older::now` first (`what-is-kept-on-disk.md`, "Files of an older version"), which ends in `reg::from_file`. What packs brought stands there behind as many entries as the
  jar had then, and `registries.jar` is moved to this version's as the world is opened (`packs/start.cpp`);
- who writes one asks `reg::to_file(registry, n)`. `reg::apart` says whether any registry differs at all: who writes a lot asks that once. Where no pack has gone all three are the identity, a comparison.

**The places that do**, and there are no others: a chunk's biomes and the boxes of its structures (`world/chunk_io.cpp`), and stacks in chunks and players' files (`item::read_kept`, `item::write_kept`, by the one decoder of components). All else is
kept by its name: variants, paintings, and the stacks that lie in a tag - what a mob wears, a frame shows, a cart carries, an offer sells, and everything of an imported world (`item::stack_from_nbt`). Who writes the number of a registry's entry into a file goes this way - and looks whether `in_files` (`numbers.cpp`) has
the registry among those that keep none.

**A world with such numbers is of a `format` of its own** (`kWorldFormatWithNumbers`): a server from before there were any would find a chunk's biome 67 to be none, make the chunk anew and write it. One that never had a pack which adds to a registry stays what it was, and any server opens it.
`world.json` is on the disk before anything else can hold a number of it (`write_meta`), and the world is locked before it is read (`hold_world`).

## What a pack leaves behind

As in vanilla, **what is gone is forgotten**, and is written back so: the pack's return brings nothing back. **It takes nothing else with it**, at any depth and in both forms a stack is kept in - by numbers (`item::read_kept`) and by names (`stack_from_nbt` with `partial`). What a reader makes of `kGone`, or of
a name that is none, is what vanilla's codec makes of a name it does not know:

| Gone | becomes | in vanilla |
|---|---|---|
| an enchantment of a stack, a layer of a banner, one of several patterns in `provides_banner_patterns` | that one is gone, the rest stays | `BaseMapCodec`, `ListCodec`: the entries that could be read |
| something of a stack that lies in a stack: a sword in a box in a bundle | the sword loses it, and lies where it lay | the same, `ItemContainerContents.CODEC`, `ItemStackTemplate.CODEC` |
| what a component names as the one thing it is: a trim's material or pattern, an instrument, a song, a variant, a tag | the component is gone, the stack keeps the rest | `DispatchedMapCodec` of `DataComponentPatch`, `TagValueInput.read` ("`error.partialValue()`") |
| what a component need not say: the blocks of a `can_break`, whom a hat is for, what goes by a shield | it does not say it: such a `can_break` is one of any block, the hat is anybody's (`tools/vanilla/gone_probe.py`) | `RecordCodecBuilder`, `optionalFieldOf`: the partial result |
| a biome of a chunk | plains, each entry of a section's palette by itself | `PalettedContainerFactory.defaultBiome`, `ExtraCodecs.orElsePartial` |
| a structure of a chunk's boxes | the box is gone | - |
| the variant of an entity, a painting | the default of its kind | `VariantUtils.readVariant` |

**`--safeMode` is a start without packs, and forgets like any other: copy the world first.** What is read then - who joins, the chunks about them - loses all that packs have brought, for good; the log says so where the world has any of it.

(A stack in a text - what a hover shows -, or in a lock, that names something gone takes that component with it; vanilla may keep more. What a vault has to throw out is a list that is none with one mistake in it, as in vanilla.)

## Tags

A pack may say of any tag what it likes, and with a `/reload` something else. There are three questions of one, and each has its own answer:

| Who asks | What | How |
|---|---|---|
| whoever has a **name** in his hand: a command, a predicate, a component, a packet, a recipe | `proto::tags()` | by the registry and the name; sorted, each with its members in the tag's own order, which a client is told and some data counts by |
| the game, of a **number**, now and then: is this what a cow eats, does a wither break that | `tag::item::kCowFood` (`tag_sets.hpp`) | `world::is(state, set)`, `base::among(set, id)`: a bit of a set in the program's own memory, two shifts and a load whatever the tag holds |
| what is asked **with every tick**: is this block a fence, does a path keep away from that | a bit of a table by the block state, the item, the entity type | as ever: the table is read, and the tag has written its bit there |

**By name.** `read_tags` (`read/tags.cpp`) makes the tags of every registry of the files: `TagLoader`, a cycle and all; one that names what is not there is none, with its line in the log. They are the first that a reading makes, before any other kind, and with the entries of this run: an entry whose file is wrong is in none, one of a kind that nobody reads is left out of
the tag, which stays. The jar's are the program's (`Tags::of_the_jar`, unpacked when a name is first asked for), and a world whose packs change none has those: null in the `Library`, number 0 (`Tags::number`). `proto::tags()` is this thread's (`t_tags`: a game sets it as it takes a library over, `Packs::finds`; while packs are read they are those of the reading, `ThreadTags` in `read_kinds`).
A registry that is left without a single tag at a reload keeps what it had (`TagLoader.loadPendingTags`).

**By number.** A generator that made a table of a tag no longer does so by itself: `tools/mcgen/gen_tags.py` does, in one of three forms, and the server makes the same of a pack's tags (`tag_tables.cpp`), by the same steps, as patches of the program's tables (`Library::tables`):

- a **set**: `tags.named("kLoved", "item", "piglin_loved", why)` writes `inline constexpr tag::Item kLoved = tag::item::kPiglinLoved;` into the generator's header. What the C++ asks by itself, with no table beside it, stands in `gen_tags.CODE`;
- a **column**: the part of a state's (a type's, an item's) bits that a tag has a say in, as steps of which the first that holds says the value: `tags.column("path::kState", 0x1F, [where(air, OPEN), ("block", "trapdoors", TRAPDOOR), ..., (None, None, OPEN)], keys)`. The generator fills its table by it. **Write it down from the method in the jar, line for line**, with all that is no tag's as well: what a state is when
  the tag has gone is in the steps behind it. What vanilla's method answered of every state (gamedata) is held against it;
- a **copy**: words of a set in the middle of some other table's rows.

A tag that a generator asks for in none of these ways stops the generation, unless `gen_tags.ELSEWHERE` says who sees to it. Two tags are never one because the jar has the same in both, nor is a class (`block_kind::kFire`) asked where vanilla asks a tag (`#fire`): packs take them apart. A block that a tag has brought need not have the property that vanilla reads of it then:
`world::property_value` says so.

- **A tag that is gone** - its file names what is not there, a filter has taken it - has nobody in it, and what was read once and names it goes on. That holds a `HolderSet.Named`: the tag's name, and a list that a reload fills anew where the tag is there and leaves alone where it is gone. So there are two ways to go by one, and the jar says of each user which is its own
  (`proto::Tags::Use`, an argument of all that reads such a set: `Tags::find`, `read_entries`, `read_set`). **Asked** - `contains`, `state.is(set)`, `stack.is(set)`, which are `holder.is(key)` - it has nobody: what an enchantment goes on and does not go with, a tool's rules, whom a saddle fits, a dimension's `infiniburn_*`, nearly all that a condition says, every bit and set of the tables here.
  **Gone through** - `stream`, `iterator`, `size`, `getRandomElement` - it has who last was in it: the trades of a set, the enchantments a provider or `options` draws from, a random block, whom an effect summons, what `remove_effects` takes, and of the predicates `enchantments` and a jukebox's `song`. `tests/unit/packs/gone_tags_test.cpp` has a row for each: who reads another set enters it there, with the method that says so.
- **Without some a reload fails**: those that the components every item has by itself are made of anew (`#is_fire` of netherite, the pattern items' tags; since 26.4 also a tool's blocks, what mends an item and whom gear fits - so nobody can do without `#rails`, which `#mineable/pickaxe` names): `missing_for_items`.
- **Loaded chunks**: a section's masks (what breaks a fall, what a path keeps away from) and its counts of random ticks were made by what the tables said. `world::StateTables` has which states are something else since when, of the masks and of random ticks apart; a game goes through its chunks as it takes a library over (`Dimension::follow_state_tables`: of a chunk the sections whose palettes have one of those are made anew, and the others are left), and one that a worker read before
  is looked at as it is adopted. Heightmaps stay until a block changes, as vanilla's do - but one that is loaded again has them made of its blocks by the tags of then, where vanilla reads them from its file. Whatever rested is woken.
  All in one loop of that game (`bench reload`, terrain): 0.4 us a chunk whose palettes have none of it, 0.9 where most of its sections come to break a fall, 14 where grass spreads to something else - 8, 18 and 280 ms for 20,000. Everybody stands for the tables themselves, 1.3 ms with every tag of the game emptied.
- **The world is generated by the tags the server started with** (`Once::tags`), for as long as it runs: a chunk is a function of the seed (AGENTS.md, rule 12).

**Of what a `/reload` reads anew** - loot tables, predicates, item modifiers, slot sources, numbers, recipes - a pack may have tags as well, and they are another thing (`named_tags.hpp`): the registry is made with every reload and its tags with it, so none is ever gone, and
an entry has no number but a name. A tag is there the list of its names, and whoever reads a set of these reads "#x:maps" as if that list had been written out: `each_of_set(r, tag, LootRegistry::kTable, ...)`, which is the one way to read one - of a table's `loot_table` entry, `sequence`, `any_of` and `all_of`, `group`, the numbers made
of `inputs`, an advancement's `loot_tables`, `recipes` and reward, in a file and in what somebody types (`LIST_CODEC` of each). Where a modifier or a slot source may be a list it may be a tag. `Loot::tags` has them, for lines too; those of recipes are there while the advancements are read.
An entry that such a tag has to have and nobody has **fails the reload** ("Unbound values in registry"), as does a name of a tag that is none: vanilla asks for both while the registry is open, and cannot close it. (Of a registry that is not read anew the tag is none, and that is all.) At the start the tag goes without, and what names
a tag that is none is left out. One reading opens tags of 65,536 entries at the most, and a pack's are paid for.

## Four ways to keep a table

| Way | For | A read costs |
|---|---|---|
| **In place**: the table itself is changed | tables by what no pack adds to: a block state, a block, an item, an entity type | nothing: the same instructions as ever |
| **By a base**: a word of the program says where the rows are | tables by an entry of a registry that packs add to; the rows of world generation | one load, ahead of the loop; how many rows there are, likewise |
| **A part of the `Library`** | recipes, advancements, loot, functions, tags by name, templates | the library's pointer and the part's, where an action asks |
| **Beside the rows** | what no row can say: an effect with a condition of its own | one bit test where the rows are asked, false without packs |

`base/live.hpp` has the first two: `LiveRows` is what a reader makes - rows, and the patches that lead to them -, `LiveTables` puts them in place and takes them back. The registries themselves are a table in place.

**By a base.** Every generated table that is indexed by the number of an entry of such a registry stands in `BASES` of `tools/mcgen/gen_live.py`, with the registry, how many rows an entry has and how many stand ahead of the first. The generator writes it into the namespace `jar` of where it stood
(`damage::jar::kTypes`, a constant as ever, for constant expressions and for the jar's own), and `damage::kTypes` is a `base::Rows<T>` (`rows.hpp`): where the rows are and how many, read like the array it stands for - `kTypes[n]`, `for (const Type& t : kTypes)`, `std::size(kTypes)`. So:

- who reads one row needs to know nothing of this, and pays a load. Who goes through all of them in a loop that writes bytes takes the base ahead of it (`const auto types = damage::kTypes;`), or the compiler loads it anew each time around;
- what does not hold for a pack's entry - "row 3 is the overworld's" - is asked of `jar::`, in a `static_assert`;
- a new table by such a number is entered there in the change that brings it. **One that is not is read beyond its end by the first pack that adds an entry.** One that is entered and that nobody fills is found as the server starts: `tables_by_entry` (`proto/live.hpp`) says how many rows each needs, and `read_once` refuses to go on.
- **the rows of world generation are reached so as well**, all but those by a block or a block state and those that only the code names (`WORLDGEN` in the same file; `world-generation.md`, "What can grow"): of a biome, a structure, a set of structures and a noise by their numbers, the rest by whichever row points there;
- a game has its dimension's type at hand (`Game::dim_type_`).

**What a tag says of something that is read once** is of the last reload, though the thing is not read again (in vanilla a `HolderSet.Named` is bound anew). It is a part of the `Library` then, made from what was read at the start and the tags: `Library::trades`, `providers`, `transformers`.
What is read once and becomes *rows* - what an animal is one of, what a block makes of a sulfur cube - is read again out of what was kept of its files (`OfTheStart::files`), by the tags of now, and lies on what the start has made: `followed.cpp`, where a new kind of that sort is entered.
**A new kind that is a tree** has a member in `OfTheStart` (`of_the_start.hpp`), a reader that can be given the jar's files alone (`Reading, bool`), a `with_tags(what there is, tags, may)` that hands back the same thing where no tag of its is another and has what it keeps counted (a tag that a thousand entries name may come to hold a thousand), and a line in
`follow_tags`, which `read_library` calls behind all readers. Null is "the program's rows", there as everywhere: no pack says anything of the kind, and no tag that the jar's files name is another.

**In place.** The tables by what no pack adds to - a state, a block, an item, an entity type -, of which some value is a tag's to say, stand in `IN_PLACE` of the same file: `world::state::kFlags`, `physics::kTagged`, `tag::block::kSets`... The header has `extern constinit T kX[N];`, and the rows are defined once, in `proto/live.cpp`:
the same array at one address, read by the same instructions as the constant it was - but it is none, so nothing of it stands in a `static_assert` or a `constexpr`. One value of it is changed by `LiveRows::set(kFlags[state], value)`, a stretch by `set(kFlags + first, span)`; `tag_tables.cpp` makes those patches, for all the tables that a tag has a bit in ("Tags").
A new table with a bit that is a tag's is entered there in the change that brings it, and made with `gen_tags`.

**What the jar's enchantments do** (`combat::kDamage`, `kProtection`...) are constants that a hit walks, and stay so: what a pack's enchantment does stands beside them (the fourth way), and one of the jar's that a pack has changed is asked there as well ("What an enchantment does").

## Who may read what

What a data pack may change in place - the tables of both kinds above, and the registries (`proto/registries.hpp`) - is read without a lock and without a question, so nobody may read it while it is changed. It is changed at two moments: as the server starts, by the thread that starts it, before a game or a worker has anything to do; and at a `/reload`, while every game and every worker stands.

- **A game and a worker** read what they like: they are the ones that stand. A task that runs for long has all of them wait for it: a search is cut into tasks of some milliseconds for that too.
- **Whoever reads packs** - the hub's reader, a worker or a thread of its own ("Whose thread it is") - reads the tables as well. It is through before a library is put in force, and the next is begun behind that (`Keeper::tend`).
- **No other thread reads what a reload may change**: not a reactor, nor who asks Mojang, the consoles, the lists of who may come in. `tools/ci/checks.sh` looks through their files for the names of the tables and for the headers that lead to them - by name alone: what a function behind them reads it does not see. What one of them has to know - the bytes a client is told the registries and the tags by - is made for it by who starts the server or reads a reload, and handed over whole.
- **The hub reads what the start alone changes**: whose clock a dimension has and whether it has weather (`timeline::kDefaultClock`, `dimension::kTypes`), what a biome is called (`reg::registries`), as it writes `world.json`. So none of these may be a reload's to change: `proto::gen::read_by_the_hub` names them, and `InForce::put` stops a build with `DCHECK`s that does. Whoever has the hub ask for more enters it there.
- What is worked out of such a table and kept - a cache, a mask of a chunk, a list by name - is worked out again when it has changed, or hangs in the part of the `Library` it came from. `static const auto x = [] {...}();` over one of them is a mistake: it is of what held when somebody first asked.

**They lie in pages that cannot be written** (`LiveTables::seal`, as the server has started; `LiveTables` opens them while it writes): a stray write stops the server where it is made, and not a week later in another place. All of them are in one section (`LIVE_TABLE`), of which the linker says where it begins and ends; the last page may be something else's as well, and stays writable. (Linux. On Windows they are ordinary data.)

## A reload, in its order

1. `/reload` (or `enable`, `disable`) answers in vanilla's words and asks the hub (`PackRequest`). A line returns what vanilla's returns.
2. The hub has a worker do it: look at the folder again (`/reload` alone), work out which are on, lay them over one another, read what a reload reads. One request at a time.
3. It failed: the game that asked says so. Else the new library goes to **the overworld's game, which puts it in force** at the top of its next loop, for all of them at once ("The switch"), and tells the hub that it is.
4. The hub has it from there on: which packs are on - what `world.json` says of them, too - is what it was until then. It tells every game, answers the one that asked, and has the next request begun. (What players are told: "What a client is told".)
5. The overworld's next tick - of a game that runs - begins with `#minecraft:load`, then `#minecraft:tick` (`ServerFunctionManager.tick`, the first thing of `tickChildren`), at
   `getGameLoopSender`: the world's spawn, a gamemaster's rights, nobody told. (A server that nobody is on - `pause-when-empty-seconds` - runs neither, as in vanilla; what its console asks of the packs is done.) What `/schedule` put off runs right behind the overworld's game time (`ServerLevel.tickTime`).

**The switch** (`Packs::put_in_force`, `server/packs/standstill.hpp`). In vanilla one thread does it between two of its ticks. Here:

1. The overworld's game **has every other game stand by** (`command-execution.md`, "All of them at once"): each goes on to its next safe place where no line of its own is under way, and stands there. A line that has begun, wherever it reaches, ends as ever - whoever stands by answers it, and so does the one that waits -; so when all stand no line is under way
   in any dimension, however many of them want one another with every tick.
2. If the program's tables say something else with the new packs (`Library::tables`), **it has every worker stand** between two of its tasks (`WorkerPool::stand`), for as long as the longest of them takes - an area of chunks, some 25 ms. The games first and the workers second: a worker comes to no end with a task while its owner takes nothing back, and a game that stands goes
   on with that.
3. It takes back what the last reload changed of the tables, puts in what this one does, and hands each game the library, which is a pointer. All go on.
4. **The first thing a game does then is to take it over** (`Packs::take_over`; `FloorEnd::Behind`): before it ticks, sleeps on, or answers whoever asks for it next. So all of them do that at once, and what a `load` function does in another dimension finds the same packs there. **Whatever a game keeps that was made of the packs - a frame, a number by a
   library's order, a fact of a chunk that is a tag's - is made anew there**, with the library before still at hand (`follow_recipes` is the pattern).

So whoever reads a library or a table asks nobody and locks nothing, and no line, wherever it is run and whichever dimensions it reaches, finds the old packs in one and the new in another.

**Nobody stands for long because one is at something long** (`Tries`, `standstill.hpp`): a tick of seconds, a slow disk. All that have come stand for a quarter of a second at the most; then all go on for as long, and stand twice as long the next time. A dimension that has not looped for longer than that is not tried with at all. When ten seconds have
gone by since the first time the reload fails, nothing has changed, and the log says which dimension it was, or that it was a worker. Where nothing of the tables changes the workers are left alone.
Tests: `Standstill.*`, `InForce.*`, which prove something under ThreadSanitizer - three games, five and sixteen whose lines want one another at any time, and workers that read a table all the while.

**Lines that wait.** Vanilla stands still while it reads (`MinecraftServer.reloadResources`: "managedBlock(result::isDone)"), and reads packets and the console's lines between two ticks: whatever anybody types behind a
`/reload` is done with the new packs. Here everything goes on. So the lines of whoever asked, and every line by whomever that is about packs or names something they hold (`about_packs`: `function`, `loot`, `place`...,
`execute ... run function`, `if predicate`, `[predicate=...]` - **who brings a kind that a line may name enters it there**), wait in that game until the answer is there, and are run in their order, each as if typed then
(`Packs::waits`). `/stop` waits for nothing, and **a line that is not about packs for two seconds at the most**: a `/ban` does not hang on what somebody has put into a pack. A player has 32 waiting at the most, the
console a thousand. Who goes to another dimension has its lines with it (`send_along`): they are done there when the hub says that all that was asked before is (`PackRequest::kWait`). Those of a player who has left
are not done, and the log says so; what still waits when the server stops is done or named as every last line is (`Game::run_last_lines`).
`/place template` of a large structure that is not in memory waits in the same way, for the worker that reads it (`Packs::reads_first`), and what the same source types behind it waits for the line.
**Whoever has another way in for typed lines asks `Packs::waits` first, and runs them by `Packs::run_typed`** (a line may wait for who is on the way between two dimensions, too: `command-execution.md`). What comes by RCON waits for nobody's reload: it is a task in vanilla, and those are done while the server stands still (`BlockableEventLoop.managedBlock`),
with the packs there were. (Behind a `/reload` of its own a connection sends nothing before that is answered: it has one line at a time.)

`/datapack list` and `create` ask the disk, so they are answered when a worker has looked: a loop or more later. What they return is what was known when they were run. Where nobody is shown the answer (a function that
runs by itself) `list` returns that and asks nobody.

**Whose thread it is.** A reading is seconds: to the workers it is worth more than all they have to do (`kNobodyBehind`), so nothing goes behind it while there is another for what is long. A server with one such worker
(a machine of two processors) has a thread made for each reading, which gives way to every other. **A stop waits for none**: `Keeper::stop`, called as the hub hears of it, sets the flag that every `Allowance` looks
at, and the reading ends within a line or a file.

## What a client is told

**As it is configured, of the registries** (`RegistryDataLoader.SYNCHRONIZED_REGISTRIES`, thirty-two of them): a packet for each, with its entries in the order of their numbers, which is where a client has its numbers from. A client has the jar's in its own copy of the game (`select_known_packs`: whoever has not is not let
in) and is told their names; what a pack has brought, or has put in the place of one of the jar's, it is told whole. `proto::build_config_burst` makes the bytes once, as the server starts, and every client is sent the same (`packs::ConfigBurst`, `Shared`'s: a login looks at it once).

- **What it is told is what vanilla tells it: what the registry's codec writes for what was read, not what somebody typed.** `Record` writes that as it reads - each question appends its field: a whole number as an int, a name in full, a text as vanilla writes one, a list of one as that one, and nothing for what is as if it were not there -, and `Reading::each` hands it over (`packs::Told`).
  So a reader has nothing to do for it but to **ask for every field its codec has**, those too that this server has no use for: what nobody asks for is not told, and **an entry that a client cannot read throws out everybody who joins.** Who reads otherwise than by a `Record` says it: `Element::says` for the whole (a dialog), `Record::say` for a field (a style). What a reader takes
  as it stands (`json`, `tag`, `elements`) is told as it stands: the state providers of a block transformer, the environments within a test. Then a number that a client would make another of than the server did is a mistake (`same_to_a_client`).
- **An entry is no more than a client takes**: it reads each by itself, 2 097 152 bytes as `NbtAccounter` counts them, 512 deep. One that is more is a mistake in its file, named in the log, and inert like any other.
- `PackSaidOracle` holds this to the jar: its files are what vanilla's own codecs wrote, so each, read as a pack's, has to be told as it stands, field for field. Whoever makes a kind readable that clients are told of enters it there.
- What the codec that a client is told by does not have - `NETWORK_CODEC` beside `DIRECT_CODEC`: the `spawn_conditions` of a variant - is left out: `kServersOwn` in `told.cpp`. Whoever makes a kind readable that has the two enters the difference there. It is a matter of bytes, for a client passes over a field it does not know.
- One of the jar's that a filter took is told of by its name all the same, or all numbers behind it would be others. One whose file is wrong is told of as of the first of the jar's in its registry, by its own identifier and without what that one does: a client may be shown a stack that has it.
- An entry with no word of what it is cannot be told of, and the server does not start: that is a kind whose reader went past `Reading::each`.

**At a reload**: vanilla tells every client everything with every reload (`PlayerList.reloadResources`): its advancements anew, all tags, what its screens ask about recipes, its recipe book. **Here a client is told what is another than it
has**: `Library::parts` has of the tags, the recipes and the advancements the version of the library that last changed them, a player what it was last told (`Player::packs_told`, which goes along to another
dimension), and `Packs::tell_some` tells it: **the tags to everybody in the loop that takes them over**, for a client moves by them - what it climbs, what it swims in - and is held to the new ones from then on; the rest to two players a loop, until all have it. Who logs in is told of the tags as it is configured: of those that are in force then, for a reload that changes one brings other bytes for that, and `JoinInfo::tags` says which they were - who was told of the last ones and plays when there are others is told once more. Of advancements that is all a player has, anew; it is counted in the new ones' numbers when the library is
taken over (`records.md`, "Of data packs"). A part that is the same object as before is told to nobody (`parts_of`,
`library.cpp`): whoever reads one of them hands the last one on where what is *sent* of it is the same, whatever the files say, and has `tell` send the library's.

**Who waits for its turn with the recipes has a client that counts as before**, for twelve seconds with 500 players, and nobody is told out of turn: a pack that has `recipe give @a` in what it runs as it is loaded would have all of them told in one
tick. So a player's book knows whose numbers its client has (`RecipeBook::client_of`, `client_waits`), and both sides go by that until then: what a client says is read by those numbers (`display_of_client`: a click in its book), a
stonecutter lists by them what it cuts, and what it learns meanwhile is owed (`owe`) - it comes behind the book, each with its toast, as it would have if it had been told at once. A new packet that names a recipe or a display
asks the same. (What is on its way from a client as it is told is read by the new numbers, as in vanilla.)

What it costs then (500 players, measured with nothing else running): the tags are 16 KB a player and one frame for all of a dimension (`Packs::tags_frame`: 8 MB are copied in that loop), the recipes 2 KB; the book and the advancements are each player's own, 15 to 35 KB, put together
and deflated for it alone - 1.4 ms of the tick for one with 300 criteria met, 3.4 ms for one with 1000. All in one tick that is 0.7 to 1.7 s, which is why it is two a loop: 3 to 7 ms, and twelve seconds for all.

## What a client is told of, kind by kind

(Read from the jar, held to the generated tables, and compared with a vanilla server entry by entry: `records_probe -k login_`, "Compared by".)

What an animal is one of and sounds like, what a block makes of a sulfur cube, paintings, songs, instruments, trims, the patterns of banners and pots, chat types, dialogs: all read once, each by a reader that has the whole of its codec
(`read/{variants,voices,archetypes,paintings,songs,looks,words}.cpp`), and used where the server has a use for it.

- **Which variant an animal comes as** (`entity/variant_choice.hpp`; `VariantUtils.selectVariantToSpawn`). The jar's own conditions come to one table a kind, by the biome, and those are asked as long as no pack touches the kind (`entity::variant_choice[kind]` is null). Else
  the choice is made of all there are, as `PriorityProvider.pick` makes it: of the conditions that hold where the animal stands those of the highest priority, one of them by a draw; a variant is there once for each of its conditions that holds. They stand in vanilla's order, so the same draw is the same variant.
  Where none holds nothing is drawn, and it is what its kind is made as. **Who makes such an animal asks there**: `Game::choose_variant` in the game, `Finalizing::variant` (`worldgen/mobs.cpp`) for one that a structure places.
- A condition may ask for a structure (`StructureCheck`), and a chunk has the boxes of those alone that somebody asks for: so what conditions name is kept by the chunks that are made from then on (`worldgen::structures_asked`). A chunk that was there before has no such box, and an animal in it does not come as that variant.
  **A piece that finds its ground as it is placed has its box there** (`finds_ground`, `standing`: pyramid, temple, hut, igloo, wreck, ruin, treasure; `Placing::stands_at` writes the note, ahead of any mob that the piece makes): who writes another such piece says so there. Of the structures whose boxes chunks keep without a pack the hut alone is one, and its box was always right.
- What one is made as where a filter has taken the jar's default is the first there is (`Variants::made_as`; `VariantUtils.getDefaultOrAny`), and is said to clients: they have the jar's still.
- **A sound that a pack has written out** (`{"sound_id": "x:growl", "range": 40}`, which is how a pack has a sound of its own) has a number behind those of the registry (`proto/sounds.hpp`), so a row of a table has a sound in two bytes whichever it is. A reader takes it by `sounds_of(out).of(record, key)`;
  who sends one writes it by `put_sound` and asks `sound_range` how far it is heard. `cb::Sound` and `cb::SoundEntity` do.
  A field that need not be there (`Optional<Holder<SoundEvent>>`: what an animal's variant and an archetype say) is taken by `if_there`: without it it is `kSilent`, and whoever plays one asks (`mob_play_sound`, `make_sound` do).
- **How a block sounds** (`block_sound_set/`, `read/block_sounds.cpp`; 26.4): which set a block has is code (`gen::block_sound::kOf`), what is in a set is a row (`kSets`) of up to five sounds, a volume and a pitch. **Whoever plays one asks `world::sounds_of(state)`** (`world/block_sounds.hpp`); a sound that
  is not there - a set may leave out any, and some blocks have no set - is `kNoSound`, over which `Game::play_sound` passes. A client is told of the sets and plays what it breaks and hits by itself. One whose file is wrong is heard as nothing.
- **What a dispenser does** (`dispense_behavior/`, `read/dispense.cpp`; 26.4): `redstone.md`. A client is told of the lists, though the server alone goes by them. An entry whose file is wrong is a list of nothing, and its items stay in the dispenser with a click.
- **A block may be of several archetypes of a sulfur cube**, and a cube takes what all of them say. Such an item has a row of its own, behind those of the registry. Whether a cube swallows it is the tag's to say (`Swallowed::swallowed`), and what is swallowed may be of none.
  What it gives the cube's attributes goes the way of what is worn (`change_worn_modifiers`), under the bound that all have who give an entity any (`entity::Attributes::kMostWeight`): an archetype over it is a mistake, and so is the one with which an item comes to be. (Of `scale`: a client shows the cube so large, and to the server it is as large as ever, as with a stack that gives it.)
- One of these whose file is wrong: an animal looks like the first of the jar's and sounds like the classic one; a song is over at once, a horn is silent; a chat type reads as a player's word does; an archetype is of no item; a dialog is none that anybody can name.
- Chat types: the seven that code names are used, whatever a pack says of them; one that a pack adds nobody speaks by, in vanilla either.

## Recipes

`read/recipes.cpp` reads every serializer there is (`RecipeSerializers`: 22) into `item::Recipes` (`item/recipe_tables.hpp`), a part of the `Library`: the rows that `item/recipes.cpp` matches by - the same structs as the generated ones -, what each recipe is
by its number, its displays as a client is sent them, `update_recipes` whole, and two indices, by item and by name. Without a pack that says something of recipes the part is null and the generated tables hold (`Recipes::the_jars`).

- **Whoever makes something asks `item/recipes.hpp`** and never the tables: it goes by its thread's (`item::use_recipes`, which `Packs::finds` calls). A row, a recipe's number, a display's: all three are other numbers after a reload. In one tick they may be handed
  on; what is kept for longer is a name, or goes along - a player's book, what made the result in its menu and what a furnace, a brewing stand and a campfire found last do, in `Game::follow_recipes`; a new place that keeps one is entered there. What the generated tables of the advancements say of a recipe is its place among
  the jar's (`recipe_of_the_jar`, `place_in_the_jar`).
- **The order is the registry's**, by the files' names, a pack's among the jar's: the first that matches wins, a stonecutter's buttons and the displays are numbered so. So the numbers are vanilla's, and the probe compares them.
- **An open stonecutter keeps its list** (`Menu::cuts_by_`): in vanilla it is made as another item comes to lie there and by nothing else, on both sides, so a reload in between changes neither what a button means nor what is cut - by a recipe that is
  gone, too. So a table that is no longer the thread's may still be asked (`item::stonecut(.., of)`), by whoever holds it.
- **A furnace, a brewing stand and a campfire ask the recipe they found last before all others** (`RecipeManager.createCheck`; `item::cooking(.., last)`, `item::Brewer`): of two that take one item each stays with the one it has. No two of the jar's do, packs' may.
- What a recipe makes is one of three things in vanilla, and the difference shows: `ItemStackTemplate.create()` - its components without those the item has anyway -; `apply(components)`, where the recipe's own lie over what was worked out (a rocket, a pot);
  and a `set` behind either, which has the last word (a star, a colour, a map). A template that makes no stack (two swords) is a recipe that matches and makes nothing: its row has a count of nought.
- A tag that holds nothing leaves a recipe in the book that nobody can lay, and takes it out of `update_recipes` ("Recipe {} can't be placed due to empty ingredients and will be ignored").
- `crafting_special_repairitem` is one object for all files of its kind, and a registry has a thing once: a second one is a mistake, in vanilla too.
- **Left out and named, and no mistake**: a result with a component that a stack cannot carry here (`item/components.cpp`), and a trim's pattern written out in the recipe (`RegistryCodecs.holder` takes one; a stack's `trim` has a pattern by its number alone).
- **One of the jar's recipes that a filter takes away while an advancement asks for it** is a mistake, as in vanilla: "Unbound values in registry ... recipe: [minecraft:torch]", and a reload fails of it (`recipe_unlocked` and `recipe_crafted` hold theirs). A pack
  that is right takes the advancement away too. It is the advancements' reader that asks (`read_advancements`), for packs as well that touch recipes alone. What an advancement only *gives* need not be there.
- What is asked with every tick is answered by a table (does the furnace's item cook) or remembered (does the reagent make something of a bottle: `brewable_now` asks anew where one of the four stacks is another, or the recipes are). A brewing recipe
  that asks for effects (`PotionsPredicate.effects`) has a `ComponentTest` beside its row (`Recipes::tests`); all that a stand asks at once is paid for out of one small purse (`item::Brewer`), and with nothing left none of them holds.
- **Left out is not as it was**: where a pack's file of one of the jar's recipes is left out for what this server lacks, the jar's is not there either, and the log says so. (A *mistake* is another thing: a reload with one fails, and at the start the file is
  passed over and the jar's holds.)

Its limits, beside the reading's: 65 534 recipes, different ingredients and different components of results; a display 64 KB (an ingredient that lists forty thousand items is refused), all of them 8 MB, what is cut 1 MB of `update_recipes`. A grid is held
against the recipes that name the item which the fewest name, one after the other - so **no item may be named by more than 2048 recipes of a grid, and no reagent have more** (of a hundred packs that are to be had none has more than 506 for one). The game's own are counted with them, and are never the ones that are refused. What a grid
takes is counted (`item::recipe_steps`): where it is more than any of the jar's ever is, whoever laid it pays for it as for heavy stacks (`Menu::looked`), a shift-click ends at what one click may take, and the crafters pay out of the dispensers' purse.

## What an enchantment does

`effects` of an enchantment - the thirty-one components of `EnchantmentEffectComponents` - is read whole (`read/enchantment_effects.cpp`) into `packs::EnchantmentEffects` (`enchantment_effects.hpp`): six kinds of value, sixteen effects, what each asks first. That is a part of the `Library`: read once, and with the tags of the last `/reload`.

- **The rows are asked, or this is, by the component.** `Game::beside(component)` is one bit of a word of the game's. It is set for a component that a pack's enchantment has, and for one that one of the jar's had which is not there as the jar has it: another stands in its place, a filter took it, its file is wrong. A hook whose bit is set
  asks `Game::Enchants` (`server/entities/enchantment_effects.hpp`) of every enchantment there is, and no row; one whose bit is not set is what it is without packs. So nothing is asked twice, and a new hook begins with the bit.
- **What a stack's enchantments have is a table by number** (`combat::kDoes`, by a base): whether a stack may be taken off, or falls where its wearer dies, asks that (`item::enchantments_do`) and no list of curses.
- **The general way is held to the rows** by a test that needs no game: of each of the jar's forty-three, at seven levels, every hook has to say what the rows say (`OfTheJar.*`, `tests/unit/packs/enchantment_effects_test.cpp`). Who changes a row or a value sees it there.
- **The order is the stack's**, by number; in vanilla it is that of a map by identity, another in every run. In a component the effects are run in the file's order, each asked behind what the one ahead of it has done.
- **What the block in a sulfur cube does where the cube goes** (`location_based_effects` of its archetype) is read by the same reader and run by the same code, as the `location_changed` of an
  enchantment of level one: `EnchantmentEffects::cubes`, by the archetype's number, all of them once a pack says something of any archetype (`Enchants::of_cubes`). Without a pack it is a row
  (`kPlaces`: the disk of ice of blue ice), run by `SulfurCubeCode::acts` like a frost walker's. What of it is at work is kept beside that of what is worn (`Kept::of_the_block`).
- **What an effect does is done where vanilla does it** - in the middle of the hit, of the tick - but a **function**: that may do anything, so it is owed (`Enchants::owe`, `RewardOwed::call`) and run at the next place where a command may be, behind the packet, the entities' ticks, or the command that it is a part of, in the order in which they were owed, with what
  advancements give. It runs as whom the effect is about, where that stood, with a gamemaster's rights and in silence; one that is gone by then is nobody, and `@s` finds none. Its name was looked up when the library was taken over.
- **What a hit takes away at once** - an armor stand, a crystal, a boat - is remembered for as long as the hit (`Enchants::gone`), for vanilla has the object still: a blast at its victim is where that stood.
- **Where a wearer goes**: `Mover::boots` says whether anything of what it holds and wears has `location_changed` or `tick`, and only then is it looked at. What is at work of it (`Enchants::AtWork`) is by slot, enchantment and effect, and two effects that are written alike are one, as records are in a set. One that has `tick` does not rest.
- **What a pack's do is paid for, by whoever has the stack** (`Enchants::Purse`, `share_of`), in the units of loot (some fifty nanoseconds): a condition and a value by what is walked, an effect by what it costs. A player or a mob has 2^13 of them a tick and saves up to 2^16, which is what one hook has at the most; what cost more than there was - a wide blast - is
  taken off what comes. All of a dimension have 2^18 together in a tick: 8 to 13 ms of its thread where all of it is conditions, 2 to 7 where it is blasts, disks or particles (measured with a hundred pigs, on a machine with more and with less to do). What there is nothing for is not done, and the log says so once a minute. So nobody's stack takes from another's, and no client from anybody by what it sends. **Every hook is told whose stack it asks**: `kNone` is nobody's, a dispenser's.
- **The jar's own never ask a purse** (`EnchantmentDoes::of_the_jar`): where a component is asked here for the sake of a pack's, they do what they do without one, whatever the pack's cost. They are not left to the rows then, which would have to leave out those that a pack replaces.
- **What is walked is what is charged**: the points of a blast's rays, its lines of sight by their length, each block it breaks; the rows of a disk, whether or not anything of it is near enough; what is told, by its bytes and by who hears of it; the stacks that are asked to take what drops; a context for each effect that is asked. What is known only behind it is owed. The worst of one thing done at once is
  a blast of radius 32 in soil, some 20 000 blocks broken, once in 160 ticks for one who has it: 20 ms where one in thirty-two drops, 33 ms for as many panes of glass, its rays 3 to 5 of them (measured 2026-12-27 on a busy machine, as all of these). Where each block drops it was 220 ms, most of them the gathering of the drops - 80 to 185 by itself -, which takes 0.3 to 0.6 since (`Gathered`, `server/entities/gathered.hpp`); that blast whole has not been measured again.
- Functions have a quarter of `max_command_sequence_length` commands in a tick of a dimension, 16 384, and those of one who has the stacks a sixty-fourth, saved up to that quarter; one that has begun runs as far as any function. **That is the dearest there is**: all of them take 6 ms of a tick where each adds to a score, 25 where they ask for a block, read an entity's data and tag it.
- **An effect moves things**: it makes entities, and takes some away. Behind `after_hit`, `after_stab`, `spawned`, `hit_block`, `tick`, `run` a row is asked for anew, and nothing that points into a mob's things (`equipment`, `Cold`) is held across one.
- **And by number**: a blast has a radius of 32 at the most, a disk one of 64, nobody is thrown by more than a hundred blocks a tick, a bow shoots a thousand arrows at a time, a block or a mob is worth a million points. What is no number does nothing, nor does a shot fly along one; of damage it is the most there is, as in `LivingEntity.hurtServer`. An enchantment has 4096 effects and values in all, nested 64 deep, a blast 64 clouds and 8 KiB of options, a particle 1 KiB.
- A damage type's `message_id` has 1024 letters at the most. A condition that asks for one by a tag goes by the tags as they are now, and so do the sets that an enchantment or an effect names. **What the game asks of a hit by the bits of its row** (`damage::Type::tags`: what goes past armor, what is fire) the reader leaves at nought for a type of a pack's: `tag_tables.cpp` puts the tags' bits over all rows, with the start and with each `/reload`.

*Compared by*: `compare.py records_probe -k enchant_ --pack tools/vanilla/packs/once`: each component and each kind of effect; scenarios `enchant_*`.

## Clocks, timelines, dimension types

`world_clock/`, `timeline/`, `dimension_type/` (`read/timelines.cpp`): how time is counted, what goes by it, and what a dimension is. Read once, whole, with every field the codecs have; what the game makes of the attributes they and the biomes speak of is `time.md`, "The attributes of a place" (`Once::environment`).

- **A timeline runs where a dimension's type names it**, by itself or by a tag (`#in_overworld`), by the tags of the start: a level's attributes are put together once. Its time markers are its clock's: `/time set` moves to them, one of a name a clock.
- **A type may be replaced, and what it says is what holds**: its attributes and timelines, `infiniburn` (a set of its own is asked by its tag as that is now: `Game::burns_for_ever`), how dark a monster wants it (any `IntProvider`), its scale, its clock, how high a portal may be built, whether a dragon is fought there.
  How high it is as well (`dimensions.md`, "How high one is"): one of the three may begin and end anywhere, and its terrain is then the settings' as they lie in such a level (`Generators::in_another_level`), up to the 4064 blocks that a type may have.
- With a mistake in a type the server does not start (`of_the_world`); a clock or a timeline that is wrong is left out, does nothing, and is told to clients without its tracks and markers. A pack's marker that the jar's timeline has for the same clock, and that comes ahead of it by its file's name, makes the jar's the wrong one: no start, as in vanilla.
- A client is told a timeline without the tracks that are the server's alone, and so a type's attributes (`isSyncable`).
- Limits: 256 clocks; 4096 time markers; 1024 tracks that run in one dimension; 256 things that its timelines say by turns of what spawns.

*Compared by*: `PackEnvironment.*`, `PackMetadata.*`; scenarios `timelines_*`; `compare.py records_probe -k timelines --pack tools/vanilla/packs/timelines`.

## Dimensions

`dimension/*.json` (`read/dimensions.cpp`): what a dimension is of - a dimension type - and what makes its chunks. A file that names `minecraft:overworld`, `the_nether` or `the_end` takes the place of what the world was made with, for as long as the pack is on: that is how packs of terrain say their biomes. Any other is a dimension more, with a game and a thread of its own (`dimensions.md`, "How many dimensions": the table, the numbers, what is left of one whose pack is gone).

- **`noise`**: its settings and its source of biomes are read by `Generators` as any others ("Worlds of noise", "Biomes"), into a preset of its own; one of the three has the preset of its number, so that whoever asks for the overworld's finds the pack's.
- **`flat`**: its layers and its biome (`FlatLevelGeneratorSettings.CODEC`). A biome or a list of structures that is wrong is as if it were not there - plains, and all structures there are -, which is vanilla's (`lenientOptionalFieldOf`). What grows and stands in it is made as in any world (`world-generation.md`, "A world that no noise makes").
- **`debug`**: every state of every block, over a floor of barriers. Not for the overworld, where it would make the whole world one of those (`WorldDimensions.isDebug`: frozen at every start, at noon, with rules of its own and everybody a spectator). Vanilla has structures start in it, and places none: here none start, so `/locate` finds none.
- **What a tree that grows there asks of a world of noise**, where none makes the chunks, is the overworld's, in the dimension's heights and with its one biome.
- Its type is named, never written out: there is no number by which a client could be told of it, and a vanilla server throws out whoever comes there.
- With a mistake in any of them the server does not start; so too with more than thirty-one in all, and with a name that no folder can have (one that leads elsewhere, `x:../a`, or has a part of more than 200 letters).
- **A new world is made of a preset** (`worldgen/world_preset/`: the dimensions it has), the one that `level-type` names - a pack's or the jar's, `minecraft:normal` where it names none - and a pack may say `normal` anew, which is how packs of terrain reach a world that is made with them. **`made_with.{hpp,cpp}` says what the world is of, and nobody else looks at `level-type`**: a pack may have made a world of noise of `flat`.
  The world keeps what it was made with (`WorldKept::made_with`; `dimensions` in `world.json`, as `world_gen_settings.dat` does in vanilla), and reads it at every start **as if it were a pack that lies beneath all others** (`Pack::texts`): so a pack's `dimension/` is ahead of it, its names have numbers, and there is one reader. No filter takes anything of it, and the world's word of
  generation has its names alone, for it stays what it is.
  **It keeps what was read, not what stood there** (`Once::settles`, `made_with`; `settle`): of layers what the codec would write - a biome that is none is `minecraft:plains` for good, as in vanilla -, and what a pack's `dimension/` is ahead of is read as well (`read_beneath`), for the pack may go. What this server says in its own words is not written there: the jar's `normal` and `flat`, and a nether and an end as `normal` has them.
  A world that has nothing else has no `dimensions` and is of format 1 or 2, as ever; else it is of format 4, and an overworld is always among them - `"generator"` where it is what `generator` says above. A preset without a nether or an end makes a world without (`"minecraft:the_nether": null`; `WorldInfo::without`), until a pack brings one. **A file of format 4 that has lost its `dimensions`, its overworld or its `registries` is
  refused**: what would be made from then on would not be what is there. (Format 3 was written for a few days, with `registries` only where there were any and no word of an overworld that is this server's own: it is read as that, and written as 4.)
  `generator-settings` says of `minecraft:flat` what it is of (a pack of its own above the preset's, `Pack::spare`). Of that vanilla takes what there is of it (`resultOrPartial`): a layer that is none is left out, and what lies above the 4064th block, and `lakes` that is no boolean is not said; where `layers` is no list the world is as `flat` is without; each time the log says so. Where it is no JSON object the server does not start (`settings.cpp`), and in vanilla neither.
  **What a world was made with is never left out**: where it and the packs are together more than is read (`Allowance`), and it is the most of that, the start is refused (`without_refused`). The other presets, and those of flat worlds, which are a client's to offer, are read all the same: with a mistake in one vanilla does not start.
- **A vanilla world that is taken over keeps the dimensions it was made with** (`take_over`: `dimensions` of `data/minecraft/world_gen_settings.dat`): one more than the three goes on as a pack's would, one of layers goes on with its layers and with what grows and stands on them, a nether or an end that is not named there is not. The three of the game end where they were explored if noise made them, as they always have in an import; where such a
  one has a dimension type of another name than its own, that is not taken, and the log says so. A file of that name that cannot be read stops the start: the seed is in it.
- A `/reload` does not look at them. A pack that comes or goes with a dimension changes the world's word of generation, and the log says so at the next start - though a new dimension has no old chunks.

*Compared by*: `PackWorlds.*` (`tests/unit/packs/worlds_test.cpp`), scenarios `worlds_*`; the ground of worlds of layers by `structure_probe.py ported --pack=tools/vanilla/packs/layers_plains` (`layers_sea`, `layers_void`, `layers_air`: `world-generation.md`); `compare.py records_probe -k worlds_ --pack tools/vanilla/packs/worlds`; what a client is told of a tall one by `-k tall_ --pack tools/vanilla/packs/tall`. Presets of worlds are read from the jar, and compared with no server.

## Worlds of noise

(`NoiseGeneratorSettings`, `DensityFunctions`, `DensityFunctionCompiler`, `NormalNoise`, `MaterialRules`, `Climate`, `BiomeSource`, `WorldCarver` of the jar; `read/{density,noises,rules,generation,sources,carvers}.cpp`, `src/worldgen/{functions,compile,interval,bounds,cost}.*`.)

`noise_settings/`, `noise/`, `density_function/`, `material_rule/`, `material_condition/`, `carver/`, `multi_noise_biome_source_parameter_list/`: what the ground of a world is, how high it lies, where which biome is, what digs in it. **Read once, and the ground is vanilla's to the bit**: a world that a data pack makes here is the world it makes there.

- **The way of a function.** A file is a graph of functions in which what is equal is one (`worldgen::Functions`; a name is a node of its own, for vanilla's caches tell it from what it names). `worldgen::Compiler` does with it what `DensityFunctionCompiler` does - the ranges by which it leaves a branch out (`Interval`, method by method, exceptions and all), the order it folds in, which caches are one -, and out come rows of `wg::kNodes` behind the jar's own, which the same `Sampler` walks.
  Its oracle is the jar: out of the jar's own files it has to make the program that vanilla's compiler made (`PackGeneration.*`). **A new type of function** goes into `Function`, the reader, the compiler, the interval, `Sampler` (by value and over a volume: two methods in vanilla, and not the same bits), `Bounds` and `Costs`.
- **A world is a row of `wg::kPresets`** (`Generators::preset(settings, the level's bottom and height, out, why)`) and its source of biomes (`BiomeSources::source`): the three of the game have the rows of the jar's, said anew. `out.gen_depth` and `out.height` are two things (`WorldGenerationContext.getGenDepth`, `NoiseSettings.clampToHeightAccessor`), which one a rule, a carver or a placement counts by is vanilla's to say.
- **The jar's rows stay where they are**, for constants name them; whatever is made anew stands behind them. What is worked out of rows is the world's (`Generation`, `NoiseWorld`), never `static`.
- **A mistake in any of these files keeps the server from starting**, whether a world goes by it or not, with the pack, the file and vanilla's words. So does what vanilla says only as a chunk is made, or never: a function or a rule that is made of itself; a noise that is written out where a function names one ("No value present"); a range that is no number; and what has no end (next).
- **What it may cost** is one sum a chunk, of all that a chunk of that world asks (`worldgen/budget.hpp`), in nanoseconds of one core and at the most: its functions, over the volumes and at the places where they are asked (`worldgen::Costs` goes through each as a sampler would, with the caches it would find); its ore veins; its surface in the biome that has most to say, every rule for every block and each noise once a block or a column; and what the carvers of its biomes dig, by how many begin and how wide they are (`CarverArea::digging`, asked in `biomes_are_whole`, when the biomes are there).
  **Over a thousand milliseconds the start is refused, and says what of it is dearest.** The dearest of the packs' worlds that were looked at comes to 480 (tectonic's overworld, most of it for the aquifers' level), the next to 163 (clifftree's), the jar's overworld to 80, which it takes in about a tenth of that by the plain way: the sum is of a block that meets everything. What is let through takes under a second (measured without `-O3`: caves nine thousand blocks wide 0.76 s, a surface of five noises of thirty-two layers 0.36).
  Beside it: 64 MiB of numbers at once for a function, as much for all ore veins of a world, as much for what is dug; five seconds to find where a world begins, which is looked for at 940 places; a thousand functions one within the other, a curve within a curve among them; 65 535 nodes, layers of noise, rules and splines in all; of a carver 256 caves at once and nothing wider than ten thousand blocks. **A new kind of question that a chunk asks pays into the sum** (`reckon`), or a pack has a way round it.
- **Which way a chunk is made** is said once, by `NoiseWorld::quick()`: see `world-generation.md`, "Quick, and the same". A pack's world goes the quick one as the jar's do, whatever its functions are and however high it is: 68 of the 78 worlds of the packs that were looked at. What stands against it is said by `not_quick()`: a function whose last bit hangs on what a chunk was asked for before (`Bounds::steady`: nine of those worlds, the overworlds of
  tectonic, clifftree and continents among them), or that may be no number at a corner of its cells; something that is divided by what may be nought (which of the two noughts it is nobody keeps); a cache that is asked further out than it can tell places apart, at y 4096; a structure's say in the aquifers, which chunks share; a block that is no stone, a sea that is no fluid;
  numbers beyond all measure. Such a world is vanilla's to the bit too, and takes several times as long.
  A world that may go either way is not always the quicker by its cells: what has no way of its own there is sampled for each cell that is looked at closely, where vanilla samples it once. One with anything of the kind in it (`CellPlans::sampled`) is tried as the server starts, a few chunks each way, and goes the way that took less (`NoiseGenerator::take_the_quicker_way`). **Where a rule of what a function can come to is doubtful, the world is not a quick one**: `Bounds` says so, and nobody else.

*Compared by*: `GenerationEdges.*` (worlds that once came out with another block than vanilla's: a new one for whatever is found wrong), `GenerationPack.*` and `PackNumbers.TheSettingsOfTheJarAreVanillas` (what vanilla's own classes made of the jar's seven settings and of a pack that has every type of function, rule, carver and source, `tests/unit/data/worldgen_pack.json`: written down once by `mcgen.py worldgen_packs`, which is Mojang's code: ask before it is run), `PackGeneration.*`, `GenerationRefused.*`; scenarios `noise_*`; `compare.py terrain_probe --pack <folder or .zip>`.

## Biomes

(`Biome`, `BiomeGenerationSettings`, `MobSpawnSettings`, `EnvironmentAttributeMap`, `FeatureSorter` of the jar; `read/biomes.cpp`, `attributes.*`, `src/worldgen/biomes.*`.)

A biome is a row in each table by its number: its climate, its features by step and its carvers (`worldgen/biomes.hpp`, for whoever generates), what bone meal grows in it, what spawns there and what that costs (`spawning.md`), and what it says of the attributes that are a yes or a no and that the game asks by place
(`proto::gen::environment::says`: whether a fire burns out sooner, a golem melts, a patrol comes). Which biome stands where is its source's to say: of the overworld and the nether the lists of climates that packs may say anew (`multi_noise_biome_source_parameter_list/`; the tree over them is built as vanilla builds it, `worldgen/climate_tree.*`). One that no source has stands where `/fillbiome` puts it, or is a flat world's.

- **A mistake in one keeps the server from starting**, with the file, the pack and vanilla's words. **What vanilla passes over is passed over**, with a line in the log ("Spawn data: ", "Features: ", "Carver: "): an entry of what spawns that is none - a mob of a mod's -, a feature or a carver that is written out and is none, a whole step that is no list (those behind it move up). **Such an element goes whole**; vanilla keeps what of it could be read (`ListCodec`'s partial result): a feature that is written out with one bad modifier among its placements is placed without that one. A name that there is nothing of is none of
  these: `Record::unbound` tells the one from the other.
- **The features of a generator's biomes have one order** (`worldgen::FeatureOrder`), and where two biomes have two features the other way round there is none: the start says "Feature order cycle found, involved sources: [...]" (`biomes_are_whole`, asked when all rows are in place, of the overworld's, the nether's and the end's biomes whether or not this world has those; vanilla asks of the generators a world has). It misses a biome that a source names and a filter took as well. Of one that no source has nobody asks.
- **An attribute is read by the codec of its type** (`read_attributes`), whether a server asks it or not: a value, or `{modifier, argument}` with what the type's library has. `proto::gen::environment::kAttributes` says of each what it is, between which ends, who is told of it, whether a biome may speak of it. **Three of those that are a yes or a no have a row by biome** (`ASKED` in `tools/mcgen/gen_biomes.py`; `says(biome, which, the dimension's own word)`, a modifier over that): what the jar's biomes say. Where a pack's biome says something of another - beds, piglins, a raid, a villager's day -
  the general way answers, for all of them (`Game::places_`; `time.md`, "The attributes of a place").
- **A biome names features and carvers, and their readers say which row that is** (`read/world.hpp`): by a name, or for one that is written out where it is named, which is a row of its own each time. (A placed feature's is `FeatureRows`' to say: `world-generation.md`, "Features of data packs". A carver's is its number, and one that is written out stands behind those: `CarverRows`, `read/carvers.cpp`.)
- **A world keeps one word of what packs say of generation** (`fingerprint.hpp`; `generation` in `world.json`): a hash over the names and the bytes of the files of those kinds, and over the tags that generation goes by and that hold something else than the jar's - those its files name, and those its code asks (`tags_of_generation`), whoever says them: a pack that changes a tag alone changes the word. A start that finds another one says in the log that new chunks may not meet the old ones. (Not in it: a tag that a block asks as it is put somewhere, and those of a dimension type - which timelines run there.)
- **Its carvers are those of the biome at a chunk's corner** (`CarverArea::carvers_at`), as vanilla has it: what begins in a chunk is said there, and where it comes to is dug whatever the biome is. (Where every biome of a source has the same nobody asks which it is.) **The random they begin with is the chunk's that asks**, for all of the 289 around it in their order: what is left of a pair of gaussians outlives the seeds that are set, so a carver that draws one (terralith's canyons) goes another way for this chunk than for the next, in vanilla as here. A square of chunks follows it once for each number they come to it with (`CarverArea::begin`), and the others once for all. What they dig is reckoned with the rest of a chunk ("What it may cost").
- **What a biome has is asked by what a feature says** (`hasFeature`: a set of records), and in which order by which it is: two entries that say the same are placed each, and at the border of their biomes both in both (`ft::kPlacedSame`; whoever appends a row of `kPlaced` fills it). **To say the same word for word is not enough**: a height, nearly every block predicate, a weighted number, an ore, a tree is of a class without `equals`, and what is made of one is equal to itself alone (`ft::kWithoutEquals`, which the generator reads from the jar; `one_of_a_kind` in `read/feature_rows.cpp`). No two of the jar's are the same.

*Compared by*: `PackBiomes*`, `Biomes.*` (the two oracles: the program's rows out of the jar's files, and vanilla's own order of the jar's features), `FeatureOrderOfPacks.*` (what vanilla made of the biomes of our own pack, `worldgen_packs_mine_order.json`: a source's biomes, the order, `hasFeature`, bone meal, carvers, by name; and of the packs of `.cache/packs`, where they and vanilla's answers are), `PackSaidOracle`; scenarios `biomes_*`; `compare.py records_probe -k biomes_ --pack tools/vanilla/packs/once`.

## What it costs

- No pack: a listing of an empty folder at the start; one test of a flag in the overworld's tick (`functions_tick_`), a store and a comparison of a number (`TimerQueue::due`). No file of the jar's is unpacked, listed or read.
- A start (release, a flat world, a laptop with other work on it; the middle of nine): without a pack the server listens after 42 ms (the fastest 23) with 23 ms of processor time behind it and has 31 MB in memory; with one
  of 5000 functions of 20 lines and a tag of all of them after 1.3 s (0.9), 0.75 s of processor time, and 42 MB. Nearly all of it is the lines, each held against the commands there are: some 7 us a line. A reload of the same
  pack is as long, on a worker.
- A reload costs every dimension a moment in which it stands (the log has it with `--debug`): a few words between threads where no table changes, the longest task of a worker where one does. Then each takes over what it keeps of the packs; what clients are told of it is above.
- World generation by a base, no pack in it: +0.17 % instructions for a chunk of the overworld over all its steps (`bench "gen stages"`, 2026-12-27: density +0.7 %, decoration +0.2 %, biomes and carvers a little less than before), cycles within what two runs of one build differ by.
- `load` and `tick` are places in the library: no name is looked up for them, and a line of theirs is read when it is first run and kept (`command-execution.md`, "Read once").

## Limits

What stands in a pack is somebody else's number, so each has an end. **All packs of one reading together** (`Allowance`, `allowance.hpp`): 512 MiB read, as it lies there and as it is unpacked; 256 MiB of memory kept of
them; 2000 million steps of work, which are some twenty seconds of one processor. Five thousand functions of twenty lines with tags of thousands of entries are a fortieth of the steps, a fifteenth of the memory and next to nothing of the bytes.
Of one kind: 4096 conditions of an animal's variants, all of which are asked as one spawns; 64 archetypes that one item is of, and 8192 bytes of attribute modifiers that they give together; 65 534 sounds with those of the registry, a written one's name of 256 bytes.
Of a biome: 255 steps of features, and of all biomes together features enough for 64 MiB of sets; no more than 1024 of a mob come at a time, and a new chunk's herds have 4096 places tried in it, whatever its chance ("animals until a draw says no": of a chance of 0.9999999 vanilla tries ten million groups).
Whoever writes a reader says to it what each thing costs *before* doing it, in every loop that a pack decides the length of, and stops where it is refused.

**A pack that goes over one is refused**: the one that took the most of what ran out, and the log says what that was. A reload fails then, and all stays as it was; at the start the packs are read again without it - with
a third that is refused none is read but the program's own. (Where the world cannot do without it the server does not start: "What becomes of what is wrong".)

One by one: a file 16 MiB, JSON 8 MiB and as deep as a tag (512), a `pack.mcmeta` 1 MiB, an archive's list 32 MiB, 250 000 files a pack, a name 1024 bytes, folders 64 deep (a folder with more in it than that is no
pack), a line 2 000 000 characters (vanilla's), a regular expression 20 000 steps and two million tries a name, what is put off 100 000 and 64 MiB of names, what one game has asked of the hub and has no answer to 32. Advancements: 65 534 of them and of their criteria, 1024 stacks, victims or
names that one criterion asks for, 32 loot tables that one gives of, a million conditions of all criteria of one trigger, and no more to be shown than a client takes in one packet (8 MiB).

**Memory at its worst: 800 MiB** beside what the server has: 256 of the packs that are read, 256 of those they take the place of, and up to 250 while one file is unpacked, made JSON and a tag.

A name in an archive that would leave the pack (`..`, an absolute one) is none. No link is followed, and a pack that has one is none, unless `allowed_symlinks.txt` beside the world's folder allows its target
(`DirectoryValidator`; prefixes, `[glob]`, `[regex]`): then a link *to* a pack is one, and links within a pack are passed over.

**A file of the world's that is there and cannot be read stops the start** (`world.json`, of an import `level.dat`): it says which packs are off, and without it every one would be on again, and be written so.

## Where this differs from vanilla

- Between a reload and its end the game goes on. A line of the *same function* or command block tick behind a `/reload` still finds what was there before; in vanilla it finds the new.
- A reload fails where within ten seconds there is no moment at which every dimension and every worker can stand for it ("The switch"); vanilla has one thread, which waits for itself.
- A reload tells a client only what is another than it has, and not every client in one tick ("What a client is told"). What a player could see of vanilla's: an advancements screen that is open is emptied and filled again, and loses
  the tab that was chosen; here it stays as it is.
- A line that is typed behind a `/reload` and has nothing to do with packs is done after two seconds at the most, whether they are read or not; somebody else's at once. One that names a tag, `#a:b`, waits for the packs.
- A pack that takes more than there is for a reading is refused ("Limits"); vanilla reads it for as long as that lasts, or dies. No more than 100 000 functions can be put off at a time.
- Recipes, advancements and time have an end in number: 65 534 recipes, and 2048 of a grid that name one item; 65 534 advancements; 256 clocks, 4096 time markers, 1024 tracks that run in one dimension. Vanilla counts none of them.
- `/datapack list`, `create`: above. `vanilla` cannot be disabled.
- A pack with a mistake in a table, a predicate, a modifier, a recipe or an advancement does not keep the server from starting (a filter over a recipe that an advancement asks for is one: the recipe is gone then, and the advancement is there); nor does one in what is read once, but for what a world is made of: its entry is there and does nothing until it is mended (vanilla does not start: "Failed to load datapacks, can't proceed with server load").
- A pack that the world has on, that lies there and cannot be read - an archive that is none, a `pack.mcmeta` with a mistake in it - keeps the server from starting where it holds something of the world's, or may; vanilla starts without it, and forgets what it brought.
- **Of biomes**: what is wrong in a list that goes on without it goes whole, where vanilla keeps what of it could be read. A number of a mob at a time, the places tried for a new chunk's herds, the steps of features have an end ("Limits"). A temperature beyond a float is the greatest there is, and not infinite.
- A trade whose template makes no stack is not offered, and what one set draws has an end (`trading.md`, "Trades of packs").
- What a pack's transformers ask of the blocks about them has an end, for all clicks of a game's tick together (`item-stacks.md`): behind it a click makes nothing of its block. Vanilla asks a `volume_match` in a `volume_match` in a `volume_match` 46 million million times.
- **Of features of world generation**: what one may cost has an end, and so has what all of a chunk's may (`world-generation.md`, "Features of data packs"): behind it that feature is over, and what stands by then stays. Vanilla goes on for as long as a file says, or ends in an exception and the server with it: a draw below nought, a circle of features that place one another, which here is a mistake of the file. More than 64 features one within another, 255 placements of one,
  255 targets of an ore are not read; of what bone meal may grow out of one feature 4096 are known. `/reload` changes none of them, nor the tags they go by: in a level a sapling or bone meal places what the server started with, by the tags it started with.
- Where vanilla ends in an exception - a `randomized_int` whose number the property has not, a `dual_noise` of a `slow_scale` so great that a place is no number any more - a click makes nothing; there whoever clicked is thrown out of the game.
- More than thirty-one dimensions keep the server from starting, and so do one whose type is written out in its file, and an overworld of `minecraft:debug` ("Dimensions").
- A world of which one chunk is reckoned to take more than a second keeps the server from starting ("Worlds of noise"); vanilla makes it for as long as that lasts.
- Where the packs say something else of world generation than when the world last ran, the log says so as the server starts; vanilla says nothing.
- A world is made without the features `minecart_improvements` and `redstone_experiments`, which are code of the game and not data, and the log says so.
- A world whose noise settings begin under its dimension is dug higher than its noise is, for the carvers count from the dimension's bottom up as far as the noise is long. Vanilla's aquifer knows nothing of what lies there: the first such block ends its server (ArrayIndexOutOfBoundsException). Here such a block is left as it is, which is air.
- A registry's entries stand in another order: the jar's, then what packs add, by when the world first saw it; in vanilla all by their names. A player sees it in lists (an enchantment book, a painting, a trim of a pack stands last), a
  client in the packet; and where vanilla takes the first there is (`Registry.getAny`: a painting without a variant) it may be another.
- One of the jar's own entries that a filter takes away is told to a client all the same ("Numbers").
- An animal comes as a variant that asks for a structure only in chunks that were made since there was such a pack ("What a client is told of, kind by kind").
- A function that an enchantment runs is run behind the packet, the tick or the command that brought it about, not in the middle of it ("What an enchantment does"); so is what that function does to the rest of the same hit.
- Of what an enchantment does a client is told as its file has it, not as the codec would write it: a default that is written out, a list of one, a colour as three numbers. It reads the same of either.
- What enchantments of packs ask and do has an end in a tick, and so have a blast's radius, a disk's, a throw's. Vanilla goes on for as long as they say.
- A block is replaced where its chunk is loaded; vanilla loads it.
- A sulfur cube blows up with no more power than 254, whatever its archetype says: vanilla's rays go on for as long as they carry.
- **Of tags**: `minecraft:empty` in a tag of fluids has no effect (a section without a fluid is one that nobody looks into for one). A body is in water and in lava by what the fluid is (`fluid_family`), is burnt by the one and put out by the other, and carried by either, whatever the tags say; by a tag go how deep it has to be for a jump, a float or an item to rise (`phys::fluid_height_of`), the breath it holds (`#water`) and what one can swim in (`#swimmable`): as in vanilla. What a pack puts into `#redirectable_projectile` is sent back by a blow and by an explosion, and by nothing else that flies. A
  structure that it puts into `#cats_spawn_in` has cats only if it says itself what spawns in it. What a state lacks that vanilla asks of a block in the tag is an exception there, and here the block is none of them (but one of `#pale_oak_logs` without an axis lies along any, as there since 26.4). World generation goes by the tags of the start; vanilla's by those of the last reload.
- A dialog, a style or a text with something in it that this server does not read is left out, and so is one with more than 1024 columns (`item/dialog.hpp`).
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

Tags: `compare.py records_probe -k tags_names -k tags_asked -k tags_loot` (`record_steps/tags.py`: what is known by its name and told; what is drawn by tags of loot tables and what they are made of, and which of them fail a reload; and a pack that changes two dozen of them, what blocks, mobs, hits and stacks ask of each before it, with it, with tags that are gone and behind it), scenarios `tags_*`, unit suites `PackTags*`, `PackTagTables.*` (that the tables are what the jar's tags say, and what any others would).

`compare.py records_probe -k packs -k datapack -k schedule` (`record_steps/packs.py`, which writes packs into the folder of either server's world) and `-k pack_recipes` (a recipe of each serializer, shown and made, before a reload and after it, and some that
are none: a pack with one mistake is taken by neither server, and then both agree on everything - so its `anew` looks whether it was taken); scenarios `packs_*`; `-k login_ --pack tools/vanilla/packs/once` (an entry of each kind that a client is told of, told and used: the pack lies in the world of both servers from the start); scenarios `login_*`, `trades_*`; unit suites `Pack*`, `Packs`,
`TimerQueue`; `PackProviders.*`, `Provided.*` (`tests/unit/packs/providers_test.cpp`: the three small kinds, each kind of number, provider and predicate; their steps on both servers are those of `-k pack_trades`). (`Packs.AViewHasWhateverLiesUnderData` holds the layering to kinds that nobody reads.) What a client is told of the registries the test client has as `join(...)["config"]["values"]`, by registry and name; a unit test reads the bytes back (`told_test.cpp`: `heard`). The Python of the tests makes its archives with `zipfile`, the unit tests theirs byte by byte.
