# Protocol data and the vanilla server

The details of the data pipeline (`tools/mcgen`) and of the reference server (`tools/vanilla`). The rules that
always hold are in AGENTS.md ("Protocol data").

Never write a packet layout, id, or registry value from memory or from a wiki: 26.x differs from 1.21.x in
places nobody documents (examples already hit: `login_finished` gained a session UUID, play `login`
gained `onlineMode` and encodes game modes as VarInts, chunk sections gained a fluid count,
`accept_teleportation` echoes the position, light masks are `BitSet` byte arrays instead of long arrays). Since 26.1 Mojang ships unobfuscated jars, so the answer is
always one command away — use the `mc-reference` skill.

`tools/mcgen/mcgen.py` downloads the official jars (sha1-checked) into `.cache/` and generates
`src/proto/gen/v<protocol>/`. Steps that only read the jar (`fetch`, `find`, `javap`, `codec`, `packets`,
`pseudo`, `data`, `generate`, `check`) are safe to run freely. `generate` leaves a file whose content did
not change as it was and names the ones it rewrote, so the build after it recompiles only what includes those.

**The generated directory is not in git; its lock is.** The tables are Mojang's data, so every clone makes
them from the jar (`./install.sh`, or `mcgen.py setup`), and `src/proto/gen/v<protocol>.sha256` says what
they must be (of a `.deflate` what it unpacks to: two machines' zlib make other bytes of one thing). `generate` rewrites the lock - when it changes, commit it with the change of the generator that
moved it (`PORTED_BLOCKS`, a new table) - and every build begins with `mcgen.py check`: tables that are not
what the lock says stop it (after a pull: `mcgen.py setup`). Never commit anything under `src/proto/gen/v*/`,
the jars, or anything else from `.cache/`.

**`mcgen.py reports` executes Mojang's data generator (the downloaded server jar, needs Java 25).
Ask the user before running it**, and likewise `blockdata`, `gamedata` and `worldgen` — these four are the mcgen
steps that run downloaded code — and `setup` and `./install.sh`, which run them (each only when its
output is missing or older than the jar and the extractor: `.cache/mc/<version>/stamps/`). `reports` produces `registries.json` and `blocks.json`, without which
there are no static-registry ids: no tags, no block ids. Never substitute ids from memory, guesses or
third-party mirrors.

`tools/mcgen/cdiff.py --old <version> <class>...` says what another version changed in a class: the pseudo-code of the
two jars as a diff, with the numbers of labels, jumps and lambdas taken out and each jump named by the statement it lands on -
where nothing but that is another, the method still does another thing (`--codec`: the wire codec; `OldName=NewName`:
a class that was renamed; `--names --from <file>`: one line a class of a list - the same, changed, new or gone). It reads the
jars and runs javap, so it is as safe as `pseudo`. A class that is "changed" is read: most differences of a new version are
mechanical, and the ones that are not look like them.

`mcgen.py blockdata` (`tools/mcgen/extract/Extract.java`) writes what the per-state tables are made of: light,
fluids, occlusion, and every collision shape twice - as boxes, and as the grid of cells vanilla holds it as
(`collision_grids`: an entity collides with the cells and steps up to the grid's heights, so the grid is not
rebuilt from the boxes).

`mcgen.py gamedata` (`tools/mcgen/extract/GameData.java`) loads the game as a server does before it
creates a world - no world, no server, no network - and writes everything else that exists only at
runtime into `.cache/mc/<version>/gamedata/`: every shape and predicate per block state, which class
overrides which hook, what each block/item/entity type was constructed with, default attributes,
synchronized entity data, all static registries, enums, static tables, menu slots. Read it with
`mcgen.py data` before porting a block, an item, a mob or a menu. It is a reference so far: generated
C++ takes from it what `gen.py` / `gen_game.py` have been taught to, table by table - so far: block classes
and the hooks they override, block entity types, loot table names, speed and bounce factors, crafting
remainders, which states conduct redstone - and `generate` stops without it.

`mcgen.py worldgen` (`tools/mcgen/extract/WorldgenRef.java`) loads the game the same way and writes what
world generation is once vanilla has built it, into `.cache/mc/<version>/worldgen/`: `program.json`, the
overworld's density functions as vanilla *compiled* them (`RandomState.getSampler`: a graph of sampler
objects, field by field - a division by a constant is a multiplication there, a `min` whose ranges do not
overlap is gone, and that is what decides the bits), and `climate.json`, the biome parameters with the
R-tree they are searched by. It compiles for two seeds and stops if anything but a noise's permutation and
offsets differs. And `math.bin` (`WorldgenMath.java`): the JVM asked for `Math.sin` and `Math.cos` of every angle a
feature can make of a float, and where its answer is not the one `src/worldgen/jmath.cpp` computes. And `survive.json`
(`WorldgenSurvive.java`): `BlockState.canSurvive` of every block the data names, run against every block state there is
wherever it asks about one block only - a set of states, with nothing ported - and the class of the block where it asks
more. And `structures.json` (`WorldgenStructures.java`): the structures in the order of the registry - a structure's
place among those of its decoration step seeds its random source, and those of the other dimensions count - the
biomes each one's tag comes to, and the structure sets of the overworld in the order a chunk tries them; with
`beard.bin`, the kernel the ground gives way to a structure by, as the JVM's `Math.pow` made it - and the types of structure
piece and the loot tables the game's code names, each by its constant. `features.json` has `BlockState.rotate` and
`BlockState.mirror` of every state that either changes (a piece mirrors and turns what it sets). The JSON under
`data/minecraft/worldgen/` in the jar says what a world is made of; these
files say what vanilla made of it, and the tables of `src/worldgen` are generated from both.

`mcgen.py worldgen_packs` (`tools/mcgen/extract/WorldgenPacks.java`; it runs Mojang's code too: ask first) loads the game with a data pack in it and writes what vanilla makes of that: the program it compiles of the pack's
functions, its trees of climates, what each function answers, chunks step by step, the order of features (`WorldgenOrder.java`), the pieces of jigsaw structures (`WorldgenPackStructures.java`) - of our own pack
(`tests/unit/data/worldgen_pack.json`) and of the jar's settings that no dimension goes by, which `--emit` copies into `tests/unit/data`, and of strangers' packs in `.cache/packs` (`--corpus`), which stay in `.cache`. Without a pack it asks every
block whether it can stay and what shape it takes (`WorldgenBlocks.java` -> `worldgen_blocks.bin`). No table is made of any of it: it is no step of `setup`.

The same extractor decorates chunks (`tools/mcgen/extract/WorldgenFeatures.java`): vanilla's `features` status
run without a server - the real `WorldGenRegion` over proto chunks made by the steps above, on a level, a
chunk source and a server that are made without their constructors and answer only what a region and the
features ask. `mcgen.py worldgen census` decorates chunks of every biome and counts what a generator needs
a rule for (reads beyond the nine chunks a decoration may write to, refused writes, questions about light);
`mcgen.py worldgen replay` decorates in an order it is given (`tools/vanilla/feature_probe.py` writes it).

And it runs the statuses before `biomes` (`tools/mcgen/extract/WorldgenStructures.java`): what starts in a chunk
(`ChunkGenerator.createStructures`), what a chunk refers to (`createReferences`), the terrain that gives way to a
structure (`Beardifier.forStructuresInChunk`) and the pieces a decoration places - a chunk's references kept in the
order of the registry, where vanilla's map of them goes by where the JVM put its structures. `mcgen.py worldgen
structure_census` is the census of that: starts of every structure of the overworld it finds around the origin, the chunks
they stand in decorated in the order of `world/gen_pipeline.hpp`, and what the pieces did that a generator needs a rule
for - reads beyond the nine chunks, entities, draws from the region's own random source (`WorldGenRegion.getRandom`: a
mob that is made draws from it too), and every field of a piece that a decoration changed (a piece is one object for
all the chunks it stands in). A level that makes a structure's mobs has more to answer than one that grows trees
(`FakeLevel`), and a template swallows what its entity throws: the census makes one of each kind first and says what
it could not.

### The vanilla server as a reference

The vanilla server runs only where Mojang's EULA has been accepted in `.cache/vanilla-server/eula.txt` -
by the person at that machine, themselves. Where it has been, use the
vanilla server to check behaviour against the real thing: diff its packets against ours with
`mcproto.py`, make reference Anvil worlds, time block entities with `/setblock` and `/data get`,
upgrade old worlds before importing them. Rules:

- Run it only from `.cache/vanilla-server/`, with the cached official jar and Java 25:
  `cd .cache/vanilla-server && /usr/lib/jvm/java-25-openjdk/bin/java -jar ../mc/<version>/server.jar --nogui`
  (on Windows the probes take the JDK mcgen finds, and reach a console through a relay where Linux has a FIFO:
  `tools/vanilla/host.py`, `docs/conventions/platforms.md`).
  The probes in `tools/vanilla/` (`entity_probe.py`, `inventory_probe.py`, `swing_probe.py`,
  `component_probe.py`, `container_probe.py`, `loot_probe.py`, `command_probe.py`, `shot_probe.py`, `cart_probe.py`, `mob_probe.py`, `ride_probe.py`, `mount_probe.py`, `records_probe.py`) record one scripted session on a server and its console (`refusal_probe.py`
  a connection for each packet that should end it, and what the client is told; `entity_probe.py -k steps` every sound one bot is
  sent of another that walks, move by move - what hangs on how many loops a server had between two moves, a jump or a ladder, it asks
  only as a whole);
  `tools/vanilla/compare.py command_probe component_probe` starts both servers, records
  each probe on the two side by side, diffs and stops them (`-k give -k nbt`: only those parts of a probe; `--noise`:
  all of it twice, and each server against itself - what differs there is the probe's noise, not a difference). A probe
  waits for no clock: it freezes the game (`/tick freeze`) and lets it take the ticks its script asks for
  (`tools/vanilla/pace.py`: `Lockstep.sync()`, `run(k)`, `tick()`, `chunks(bot)`), so a recording is the same script at the
  same ticks on either server - all seven probes on both servers in about two minutes, where they took ten. A new step
  says how many ticks it wants, never how many seconds; what no tick brings (chunks, a file) is waited for by its event.
  The session's vanilla runs in a world of compare.py's own (`--world compare-probe-<stamp>`), new every time, and on a port of
  its own (`--port`). A vanilla server is ten seconds in starting and four in stopping, so a run does not wait for its server
  to stop and leaves the next run's starting behind it, held by a process of compare.py that stops it when nobody took it for
  twenty minutes and removes its world (`compare.py --stop`: now; `--no-spare`: leave none). With `--pack DIR` both servers have that data pack
  from their first start on, for what is read of one once, ahead of the world (`data-packs.md`, "Two moments"); `tools/vanilla/packs/once` is the one all such
  steps share - a start is ten seconds, so there is one pack and not ten -, each area in a namespace of its own (`probe_<area>`). `world_probe.py` starts the servers itself: `build <name>` has vanilla make a world of that name
  (`--world <name>`: beside the other probes' world, `server.properties` untouched) and build a fixture in it, `vanilla` and
  `ours` record how each server sends that world once it is read from disk - ours from a copy, which it imports.
  `terrain_probe.py` (`compare.py terrain_probe`) has vanilla make a world of terrain it writes by hand - a seed, no
  structures, and a data pack of the jar's biomes without their features, made of the jar each time - and reads its
  region files: the chunks around what a player sees that were saved before anything ran in them. Its other side is
  no server but the generator (`terrain_dump`, built when the probe runs).
  `gone_probe.py` (`compare.py gone_probe`) starts both servers itself, twice each in one world: with a data pack, and then without it - what
  is left of a stack in a player's file and in a chunk's that named what the pack had.
  `end_probe.py` (`compare.py end_probe`) starts both servers itself in a world of one seed that it writes, flat but for its end,
  which each makes for itself: the fight with the dragon, its crystals, the way home, the gateways.
  `feature_probe.py run` is the world of `terrain_probe.py` with the game's features in it and the server started with `--jfrProfile`:
  a vanilla server decorates one chunk at a time in an order of its own, and what a feature finds depends on that
  order - so the probe takes the order out of the flight recording (`minecraft.ChunkGeneration`, read with the JDK's
  `jfr`), has it replayed (`jar`: the extractor's stand), and compares every chunk the server saved before it became a
  chunk of the world: blocks, heightmaps, marks, scheduled ticks, block entities. About two minutes. That says the probe
  is sound; what holds src/worldgen to the server is `compare.py feature_probe` (`-k ore`: only the features named so):
  the same replay by `feature_dump` (built when the probe runs), in a world whose data pack has every feature that is
  not ported place nothing under its own name - the order of the features, and each one's random source, stays.
  `structure_probe.py run` is that probe for a world with structures (`generate_structures` in the world it writes): the
  player is taken to the starts the census found (three chunks east of each: with a view of two chunks a server makes the
  chunks within four of a player chunks of the world and decorates the ring around them, which is what is saved as
  generation left it - and what is large reaches that ring), and beside the chunks it compares what a server saves of structures
  with every chunk (`structures`: starts with their pieces as they are after what was placed of them, references) and
  the entities of chunks that are not chunks of the world yet - which entities, and where; an entity's id and what it
  drew for itself are no generator's. The recording has `minecraft.StructureGeneration` too: every attempt at a start -
  `structure_probe.py attempts <elaine> <vanilla.json>` (`--keep=<dir>` leaves a run's `vanilla.json`) has src/worldgen say which
  structures it would try in every chunk the server gave its starts, told how each attempt ended there, and they must be the same.
  That is the probe held to itself. What holds src/worldgen to the server is `structure_probe.py ported <elaine>` - and
  `compare.py structure_probe`, the same (`-k hut`) - : the server's world has a data pack that gives every structure that is not
  ported no biome to start in (its `has_structure/` tag, emptied), the player is taken five chunks east and south of starts of the
  ported ones - with a view of two chunks a server makes the chunks within four of a player chunks of the world and decorates the
  ring around them, where a small structure's own chunks are then saved as their decoration left them - and `feature_dump --structures` replays the
  server's order. Chunks are compared as in `feature_probe.py`; a start as its tag, where what placing left in a piece (`PLACED`
  in the probe: its height, the chest it has set) is told apart, not held equal; entities by what they are and where.
  It says `difficulty easy` on the console first: `server.properties` there is peaceful, and a peaceful world makes no
  monster (`-k village`: only the places of structures named so; all of them take ten minutes).
  **With data packs**: `structure_probe.py ported --pack=<folder or .zip> [--per=N] <elaine>` (where N of each of its structures start; `structure_pack.py` writes a pack of what no file of the jar's does),
  `feature_probe.py pack <elaine>` (the features of `placed_pack.py`), `terrain_probe --pack=...`, and `compare.py records_probe ... --pack <folder>`. A recording holds for the pack it was made with.
  `structure_probe.py locate <elaine>` is the same pair of worlds asked where things are: an operator on each server is taken
  to three places far apart and types `/locate structure` for every structure and every tag of structures (`-k village`: the
  ones named so; `--places=x:y:z,...`), and what the two are told - the component as it is sent - must be the same.
  `structure_probe.py people <elaine>` sends a bot to seven places with structures, the game frozen and the game rule
  spawn_mobs off on both: who lives there, where, which way each looks and what a client is told of it must be the same (half
  a minute a place on vanilla: `--places=x:y:z,...` for fewer, `--keep=FILE` and then `--theirs=FILE` to ask vanilla once).
  `structure_probe.py spawns <elaine>` is about who comes there by itself: a bot over a trial chamber and over a fortress, rounds of
  two hundred ticks at a sprint (`--rounds=N`, ten; `-k fortress`), and the types that came up in the structure's pieces, by the
  boxes vanilla has saved of it, the same on both.
  `block_probe.py` starts them too (`vanilla <out>`, `ours <elaine> <out>`, then `diff`; `compare.py block_probe` runs
  both at once): vanilla in a world of the probe's own (`--world block-probe`), which it removes and makes anew every
  time. It steps the game a tick at a time and stamps every packet with the tick that brought it. `physics_probe.py` starts the vanilla server itself: `record` steps it tick by tick and writes down
  what every entity of its scenarios is (the unit test's vectors; where the world is peaceful it puts the difficulty up for the length of the recording - a monster is not summoned there - and back), `perf` times its ticks with and without entities. Use player names vanilla has not seen: it saves players, what they dropped and what
  they blew up. Start ours on a port nothing else listens on, and stop it by pid: reactors bind with
  `SO_REUSEPORT`, so a second server on the same port quietly takes half the connections.
- **Never create, edit or delete `eula.txt`.** If it is missing or not `eula=true`, stop and ask the user.
  Accepting the EULA is the user's act, not an agent's.
- `server.properties` there must keep `server-ip=127.0.0.1` and `online-mode=false`, on a port other
  than our own server's. It is never exposed beyond localhost.
- A server a probe started by hand is stopped by `stop` on stdin, or SIGTERM. The one `compare.py` leaves for its next run
  stops by itself.
- A bot that needs to be an operator there is opped from the console *after* it joined, and deopped at the
  end (`command_probe.py` does both, given the console): asked to op a name it has not seen, vanilla looks
  the name up at Mojang - offline mode or not - and ops whoever really has it.
- What it shows is ground truth for behaviour; the jar is still the source for layouts and ids.
