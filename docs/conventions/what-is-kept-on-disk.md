# What is kept on disk

A chunk's bytes are `world/chunk_io.*`'s, the game's part of them `server/save/persist.cpp`'s;
both begin with a version byte, and a change of layout is a new version that still reads the old (now: a chunk 7, its block
entities 9, its entities 9, a player's file 23, its statistics 2, a map's 4, `portals.bin` 1 or 2, `poi.bin` 3, `raids.bin` 1, `dragon_fight.bin` 1, `scoreboard.bin` 1, `storages.bin` 1; what each version brought is said where it is
declared: `world/chunk_io.cpp`, `server/save/persist.hpp`, `player_data.hpp`). Ids in them
are those of the data version that wrote the file, which each file says ("Files of an older version", below); **what a data pack brought has the number the world has given it** (`world.json`: `registries`), which is not
always the one of this run: who reads or writes one goes by `reg::from_file` and `reg::to_file` (`data-packs.md`, "Numbers"). A world that has any is of
`format` 2, so that no server from before there were any opens it and takes such a chunk for a broken one; one that was made of a preset (`dimensions`: what each of its dimensions was made with, as
the preset has it, and `null` for one of the three that it has not; `data-packs.md`, "Dimensions") is of 4, for a server that knows nothing of that would go on with other terrain (3 was such a one for a few days: it is read, and written as 4); every other stays of 1. Whom something names is kept as a UUID, and is looked for when
it is asked for, not only as it is read: that one's chunk may be the next to come (`entity::Ref`;
`docs/architecture.md`, "Who an entity is"). An entity whose UUID is in the level already is passed over, and the
log says so. Who sits on something is kept behind it, in the chunk of what they all sit on in the end - or in the file of the
one player among them (`riding.md`, "Death, chunks, dimensions"). Anything that is read back goes through a reader that
refuses what it does not know - a stack through `item::read_kept` (written by `write_kept`), a section through `Section::load` - and
a chunk that cannot be read is generated anew, never half taken, and what it was is kept ("What cannot be read"). New state that should
survive a restart is written there, marked (`Dimension::mark_dirty`) when it changes, and gets a line in
`the_world_is_kept` (run.py) - or, when it needs time to pass, a scenario of its own that stops the server and
starts it again (`falling_block_survives_a_restart`, `a_tick_waits_for_its_chunk`). What an import cannot make
ours it keeps as a tag (`import.hpp`: `Chunk::keep`), never drops - and what of its entities can be made here by now and stands where it was put
is taken out of there and made as the chunk is read, once (`placed-entities.md`). The entities our own generator put into a chunk and that are not
made yet are another part of its bytes (`Chunk::made_entities`, version 5): a chunk of a version before has them among an import's, and
they are told apart as it is read by the `UUID` that every entity which was ever saved has - and are finalized there, on the worker, as the
generator would finalize them now (`ChunkGenerator::finalize_entities`: the last thing of its reading, for a cat's coat goes by the
boxes of the chunk's structures), for such a chunk was made before anything did. **What a chunk came
to know after it was first saved** is a flag and a part behind the last (`Chunk::structure_boxes`, flag 16; `Chunk::inhabited`, flag 32: `spawning.md` - of a chunk that was imported before it was read, the number is
in `Chunk::keep`, and it begins at nought), not a version: bytes
without the flag are a chunk of which it is not known, and whoever made the chunk is asked as it is read
(`ChunkGenerator::find_structure_boxes`). A part that comes to hold more than it did has a flag for that (64: the boxes are those of the structures
an advancement asks for as well): without it the same question is asked, what the chunk has stays, and what it lacked is added. **A chunk is written for an answer that
gives it something, never for having been asked**: in an old world that would be every chunk that anybody comes near, deflated and written for one bit. One that
gets nothing is asked again when it is read again - so the question has to be cheap for a worker, and is measured (`chunk_io.cpp`) -; written for another reason,
it says that it was asked. What a player keeps is `server/save/player_data.*`'s, under the
same rules (a version byte, a reader that refuses, a file that is whole or new), and gets a line in
`a_player_comes_back`; no file is read or written on the tick thread - `server::Files` hands it to a worker.

**Whose a file is** (`dimensions.md`, "On disk"): a dimension's chunks are its game's, in a directory of their own
(`chunks/<namespace>/<path>/` of its name, `WorldInfo::chunk_dir`); a map's file is the game's whose dimension it shows (the
file names it; the maps' numbers are the server's, `server::Shared`); a player's file, `world.json`, `ops.json`
and the other lists of who may come in (`access.md`: vanilla's files, and `access.json`)
are the hub's, which a game hands bytes; so is `scoreboard.bin`, beside `world.json` and written with the overworld's
state, out of the one store every game writes (`records.md`: one that is refused is moved aside, and the scoreboard begins empty), and so is
`storages.bin`, the tags of `/data storage` (`commands.md`, "/data"; `server/commands/storages.cpp` has the layout), which an import makes of
`data/<namespace>/command_storage.dat`; `portals.bin`, beside a dimension's chunks, is its game's (where its nether
portal blocks are: an index that the chunks correct as they come, so a file that is lost or refused costs nothing
but a search - `Game::load_portals`, `save_portals`, `index_portals`). So is `poi.bin`: every point of
interest of the dimension and who holds it (`villages.md`) - what blocks there are the chunks say again, who holds them only this; an import makes it of vanilla's `poi/*.mca`, with nobody holding any (`import.hpp`). So is `raids.bin`: the raids that go on there, and the last number one was given
(`raids.md`) - who is of one is in each raider's tag. It is read before any chunk is, and one that is refused is a dimension without raids. So is `dragon_fight.bin`, beside the end's and those of any dimension that has a dragon: what has
become of it (`end.md`; `server/end/fight.cpp`). An end without it - of a world from before there was a fight, or a new one -
is looked at and the file made; one that is refused is as good as none. A player's file begins with its version and then the dimension the player
is in - the hub reads those two bytes to know whose player it is, and no more. `world.json` keeps one thing of each
kind for the server (the spawn and its dimension, the weather, the sequences, the boss bars of `/bossbar`, the
game rules somebody has set: `game_rules`, by name, the hub's copy; when a wandering trader may come: `wandering_trader`,
the overworld's word) and one for each dimension where each
has its own (`time.game` the overworld's count of ticks, `time.games` the others'; a clock by its name; `forced_chunks`, by the dimension's name the
chunks of `/forceload`, each `[x, z]`, which are loaded before the first tick): what is
added there says which of the two it is, and a game hands over only what is its own (`WorldState`).
Its `generator` says what makes the world where the files have nothing: the overworld's `type` (flat with its `layers`,
noise, or void), `structures` - the list the world was made with, the nether's and the end's among them - and
`nether_and_end`: the nether and the end have their terrain. Absent, they are the void - a world from before they were
made here, an imported one, one made with `generate-nether-and-end=false` - and stay it: nothing turns it on for a
world that is there, whose chunks would end at a wall of what came later. **Of a world that has `dimensions` those are ahead of
it** (format 4: `data-packs.md`, "Dimensions"; an imported flat world is one).
An import takes of vanilla's `data/minecraft/` what this server has a word for: the settings of the world, the clocks, the weather, how far the
random sequences have been drawn, the stopwatches, the boss bars, what `/schedule` put off, the scoreboard, the storages, the wandering trader's
count, and of each dimension its border and its forced chunks; of a chunk its scheduled ticks and what generation left to be done when it first
ticks, too, so that what vanilla was in the middle of goes on. What it leaves where it is: who has been there (`players/`), raids, the dragon's fight.

**What is of a dimension that the server leaves out** (`dimensions.nether`, `dimensions.end`) nobody opens, and it stays as it is: its directory; what
`world.json` has of it, which the hub writes again as it read it (`time.games`, `world_border`; the world's spawn, if that lies there:
`WorldInfo::spawn_elsewhere`, until somebody sets another; the overworld begins meanwhile where a new one would, and one over nothing - an import -
where its files have the nearest chunk to stand on: `Game::find_spawn_in_files`). Of a dimension that has never run `time.games` says nothing, and it begins at the overworld's
time when it first does. Its clock is the server's, runs on, and is the overworld's to keep (`clock_owner`). Its maps are the overworld's to keep
(`MapData::shows`): nobody draws on them and no player is on them, for nobody is there; a banner that is clicked and a frame mark them, as they mark a map of any
dimension in vanilla; and their files say whose they are. A player whose file names it is put at the world's spawn
as it joins (`Game::begin_at_spawn`), and its next file says that. The place a player comes back to is kept whatever it names.

**What is of a data pack's dimension** (`dimensions.md`, "How many dimensions") stays when the pack goes, under its name: its directory, its border, its
forced chunks, its game time - the hub writes them again as it read them (`WorldKept::of(d)` for every `d < kDimensions.size()`, those that are gone among
them) - and is what the dimension has when the pack is back. **A number that a file has for a dimension is the world's** (`dimension_in_file` as it is written, `dimension_from_file` as
it is read): the names behind those numbers are in `registries`, and none is ever given twice. A number nobody knows reads as `kNoDimension`: a player's file is read all the
same, and it comes to the world's spawn; a place to come back to that is there is none. `heights` has, by the name, `[min_y, height]` of each pack's dimension, and of
one of the three that is not as high as it always was, for the log alone (`note_heights`). `generator.generate_structures`
is `false` in a world that was made without structures and has no list of them (a flat one): a pack's dimension has none either.

**Where a file's heights begin.** What counts from a dimension's lowest section says where that is, unless it is where the game's own has it: a chunk by the flag 128 and
the byte behind its count of sections (without it 24 sections begin at -4 and 16 at 0), `portals.bin` by being of version 2
(`lowest_unsaid`). `poi.bin` says it always, since version 3. **A dimension that lies otherwise than when a file was written** - a
data pack came, or went - reads it to its own heights, as vanilla does (`SerializableChunkData.parse`): each section, tick and mark to where it was, what is outside of the
world left out, what is new air and plains. The chunk is not written for that, so what is left out is there again with the pack, until something in the chunk
changes. Who comes, goes or stands in it is no change: vanilla has entities in files of their own, and here such a chunk is written as the bytes it was read from, with
other entities (`OtherHeight`, held beside the chunk for as long). (Vanilla keeps a heightmap of the old bottom if it is as many bits wide, and puts the marks of `PostProcessing` by their place in the list: both are off by the
difference. Here the maps are made anew and the marks go with their blocks.) What is told by its own y - a block entity, an entity, a structure's box, a raid - needs none of this.

## What cannot be read

**It is somebody's all the same, and nothing is written over it.** Which way depends on what it is:

- **Of a newer version of the game than this server, or of one that it does not know, it is whole**: a server of that version reads it. A chunk stays in its region and is not saved here (`ChunkStore::left_`): what stands there
  meanwhile is the generator's, and nothing that is done there is kept - which the log says, with the first and with every tenfold. A player with such a file is not let in, and is told why (`Hub::route`, `player_is_newer`): in
  a world whose `world.json` was put back from a copy of before that is everybody, and with their own version again everything is there. To set these aside as well would leave a world full of holes to be mended by hand.
- **What is broken goes into a file of its own before anything takes its place.** A player's file is moved to `<file>.unreadable` (`set_aside`; `-2`, `-3` behind that: the first stays the first; vanilla's `_corrupted_`) and whose it was is new; of
  one of which only a part cannot be read - its statistics, what it rode - a copy goes there, and the rest is taken (`MailKind::kNotRead`). `poi.bin`, `portals.bin`, `raids.bin`, `dragon_fight.bin`, `scoreboard.bin` and `storages.bin` are moved the
  same way. A chunk's bytes, or a part's (its block entities, its entities: a stack that is none, a type there is not), go into `unreadable/<what>.<x>.<z>.<checksum>` beside the regions, by a worker and synced before the
  region is written (`ChunkStore::put_aside`), the same bytes once. Up to 4096 files and 256 MB since the start; of what is more, or where that fails - the disk is full -, the chunk is left as it is and not saved.
- **What the disk does not give is not there to be judged**: the player is not let in, a region that cannot be opened is not written.
- A server that only reads the world touches none of it. The log names the file, always.

Whoever adds a file, or a part of one: a reader that refuses says so to one of these, and never goes on in silence. A stack that is none is lost alone: `item::read_kept` stands behind it, whatever it was.

## Files of an older version

A file of ours has numbers where vanilla's has names, and every version of the game puts its own things in between. **A world is opened as the version left it that
wrote it, and each of its files is this version's from when it is next written.** Nothing is converted ahead of time: a world of a hundred thousand chunks opens as
fast as ever, and a chunk that nobody comes near stays what it was for years. (A chunk of 26.3 is written once it was read, as one that was just made is: "The biomes of a chunk of 26.3".)

**Every file, and every part of one that is read by itself, says the data version whose numbers it holds** - a chunk behind its flags, its block entities and its
entities each behind their version (`record::Of`: they are the game's, are read by it, and stand in a chunk whose other bytes may be an older version's: `OtherHeight`), what a
player's file has of its vehicle by the same, the file itself behind the dimension, its statistics, `poi.bin`. What says none is of 26.3, for until 26.4 none did (`older::kUnsaid`). What has no
number of a registry says nothing either: maps (their colours are the game's own table, which only grows), `portals.bin`, `raids.bin`, `dragon_fight.bin`, the
scoreboard, the storages; an advancement is kept by a number made of its names, and so is a recipe - but for four days of December 2026 a known recipe was a bit in the order of 26.3's (`recipes_26_3`).

**Whoever reads a number of a registry out of a file asks what it is now** (`world/older.hpp`):

```cpp
const older::Numbers* old;                                   // null: this version's
if (!older::numbers_of(version, old)) ...                    // of none that this server reads
const u32 type = older::now(old, Kind::kEntityType, r.varint());
```

- A file of this version pays the comparison of its data version, and one with null a number. (`older::now` of a registry that packs add to is `reg::from_file` in one with it.)
- `kGone` is what is there no more, and what never was: `had` tells the two apart. **What was there and is gone takes nothing with it** - that effect, that sound, that point of
  interest -; what never was is no file. Of an item, a block, an entity's type nothing has gone yet, and `older.py` stops where one does: a stack of no item is no stack, and a player's file
  with one is a player who has lost everything. Whoever comes to that teaches the readers first.
- A reader is new when a number is: what is added to a file goes through `now` where it is read, though no version has moved it yet.

**The numbers of an older version are worked out, not written down.** `older_rows.hpp` has for each step from a version to the next which runs of the later one's list make the
earlier one's, the few names that are gone and what became of them (read in the data fixes), and the blocks that got a property. `tools/mcgen/older.py` writes it out of the two versions' reports (`--write`), and says
without a word of its own whether it is right. Of the older version's names the server knows one number more, made of all of them: what comes out has to come to that, or no file of that version is read and no world of it
opened (`Making::all`). So nothing of the jar is committed, and a mistake is a server that does not start. Steps go one behind the other: 26.3 by way of 26.4 to 26.4.1.

**When the server moves to another version**: enter it in `older.py`'s `RELEASES`, `--write`; until then nothing compiles (`has_a_step`). It stops for a registry that moved and has no `Kind`, for a block whose states changed
in a way it does not know, and for what is gone and has no `BECOMES`. Then the forms: a component whose `STREAM_CODEC` changed is read as the older version laid it out for a file of before (`item/components.cpp`, "as 26.3 laid it
out" - what a file has of a component is what a client was sent then), and what a data fix does for vanilla's files is done for ours:

| What 26.4 changed | Here |
|---|---|
| a sound may be absent (`DefaultComponentSoundRemainderFix`: one that is not named was the default) | of a stack by its form: there always was one; `intentionally_empty` is none now. In a tag by the fix itself |
| tags in files: what a mob wears, what an import kept, a chest's own | `nbt/upgrade` (`in_bytes`), as a template's (`old-versions.md`) |
| `flowing_water`, `flowing_lava` are gone (`FluidRenameFix`) | the ticks a chunk has scheduled are of the fluid; where both stood in one place the first counts |
| a biome is a block's, no cell's (`MoveNoiseBiomesFix`) | "The biomes of a chunk of 26.3", below |
| a chunk of before is blended into the ground that is made beside it (`BlendingDataFix`, `Blender`) | not done, as it never was here: at the edge of what was explored there may be a step |
| light, heightmaps, what else a fix clears | not kept: they follow from the blocks |

26.4.1 moved no number and laid nothing out otherwise. Its one fix (`ClearLevelChunkHeightmapsFix`: a chunk that 26.4 saved forgets its four heightmaps, and
vanilla makes them of the blocks as it reads it) has nothing to do here: neither our files nor an import takes a heightmap from anywhere, and what a client is
sent is made of the blocks (`prime_heightmaps`).

**The biomes of a chunk of 26.3** are of its cells of four blocks (versions before 7 of a chunk's file). What 26.3 told of a block was the biome of the nearest of eight cells, each moved a little by the
world's seed, and at a chunk's edge four of them are the next chunk's. So a chunk with cells is made of nine: a worker finds that it has them and hands its bytes back, and is asked again with where those of the eight around it are
(`ChunkStore::look_around`; a region that is not open is opened first). What is kept of them gives the ring of cells about the chunk (`cells_from`, `CellsAround`), of those that are not kept the generator does, and
`blocks_of_cells` makes the blocks'. The chunk is then to be written (`Chunk::dirty`): it was asked for nine chunks' bytes once and is not again, and what somebody does with `/fillbiome` in the next chunk does not
come to lie in this one. One of the eight that is of this version already has its blocks' biomes and no cells: the cell is found again in a block that went by it (`block_of_cell`). (Vanilla takes the cell's first block, which is
as often a neighbour's: `ChunkStatusTasks.makeNoiseBiomeResolver`. There a border may move a little by which of two chunks was read first; here every block has what it was told to have.) An import writes such a chunk as 26.3 did
(`encode_chunk`, `cells`), and it goes the same way.

**A chunk of vanilla's from before the world went below y 0** (1.17 and older), upgraded by a newer version and not visited since, says `empty` and what it is to become (`retrogen`, `below_zero_retrogen` until 26.3; `finished` in
`import.cpp`): everything that was built in it is there, and nothing beneath. An import takes it as it lies and marks what it keeps of it (`kNothingBeneath`, first byte of `Chunk::keep`); as it is first read the generator makes the chunk, and
of that what lies below y 0 is put beneath (`put_beneath`): blocks, biomes, block entities, who is to be made, what is to flow. The old bottom's bedrock becomes deepslate, and a column that had none stays empty all the way down, as vanilla has it. (Vanilla goes through its
statuses again with a chunk as high as that; here it is what the seed has there, and so goes on in the chunks around.) **Where nothing generates it stays as it is, bedrock and all, and that is so of every
imported overworld that vanilla's noise made**: nothing is made there beyond what was explored (`import.cpp`), and so nothing beneath. Something goes beneath only where the overworld is of layers on which something grows or stands. The log says how many there were.

**What goes wrong, and what then**:

- *The server ends in the middle.* Every file is one version's or the other's, and says which. `world.json` is this version's and on the disk before anything else is written (`open_it`).
- *An older server is started on the world afterwards.* It refuses it by `world.json`'s `data_version`, as this one refuses a newer world: what it does not know it would take for broken, and make anew.
- *One file is put back from a copy of before.* It says what it is of, and is read so. (`world.json` as well: it is of the older version again, and is written once more.) What data packs brought is the one thing a file does not say itself: the names are in `world.json`, which has to be no older than the rest (`reg::from_file` says so once). Where they begin has moved with the jar's: in a file of
  then they stand behind as many entries as there were then, in one of now behind as many as there are now, and `registries.jar` is set to that as the world opens (`packs/start.cpp`).
- *The world is only read* (`saving.world`): it is read all the same, and stays what it was. Not while what is kept of players is written: an older server would take such a file for none.
- *A file is of a version there never was* - of a snapshot, of one that is to come: "What cannot be read", above.
- *This build is wrong* - a step that does not hold (`Making::all`) -: the server opens no world at all, whichever version it was last written by (`all_worked_out`), for files of every version may be in it.

*Tested by*: `Older.*` (the numbers), `OlderFiles.*` (a file of each kind written out by hand), `OlderCells.*` (biomes), `Unread.*`; the scenarios `older_*` open two worlds that the server of 26.3 made and two of 26.4's (`tests/integration/data/world_*.zip`, one
of each with data packs) and ask them what that server was asked of them (`kept_world.py`: the next version gets two of 26.4.1 beside them) - as they are, with files of both in one world, after a restart, with a file of before put back, killed as it writes.

**A world that is not written** (`WorldInfo::writes`, `saving.world`): everything is read as ever, and whatever would write asks first. The ways to the disk are
few, and each knows by itself: `world::ChunkStore` keeps what is saved as bytes in memory, from which the chunk is read when it is asked for again - the
last 256 MB of them (`kMostKept`): of chunks that were changed or made since, and of every one that has anybody in it -, and opens no file for writing; a game's `Files` drops what it is given; the hub writes neither `world.json` nor
`scoreboard.bin`; `open_world` makes no directory and imports nothing. What is added there that writes by another way asks `Game::keeps_world` or
`WorldInfo::writes`. `session.lock` is held shared (`base::lock_file`): any number of such servers at once, and none that writes, whose region files would
change under what the others know of them. (Where there is none it is not made, and the log says that nobody holds the world. `world.json` could not stand
in: who writes it puts another file in its place, and a lock goes with the file.) What is kept of players has a `session.lock` of its own in `playerstate/`,
which whoever keeps it holds alone (`WorldInfo::players_lock_fd`): one owner of a file, and of two servers the second is refused. Without `saving.players` there is no `player_dir`, and nothing of a player is read or written, as in a world that
is not kept at all (`dims_two_servers_run_one_world_and_write_nothing`).

**What is written beside a file on its way into its place** is this process's own (`temporary_name`: the process's number is in it), so that two servers that write
one file - the lists of who may come in, where they share a directory - leave one or the other, never half of each.
