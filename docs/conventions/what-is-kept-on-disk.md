# What is kept on disk

A chunk's bytes are `world/chunk_io.*`'s, the game's part of them `server/save/persist.cpp`'s;
both begin with a version byte, and a change of layout is a new version that still reads the old (now: a chunk 5, its block
entities 8, its entities 8, a player's file 22, a map's 4, `portals.bin` 1 or 2, `poi.bin` 1 or 2, `raids.bin` 1, `dragon_fight.bin` 1, `scoreboard.bin` 1, `storages.bin` 1; what each version brought is said where it is
declared: `world/chunk_io.cpp`, `server/save/persist.hpp`, `player_data.hpp`). Ids in them
are this data version's (`world.json` says which); **what a data pack brought has the number the world has given it** (`world.json`: `registries`), which is not
always the one of this run: who reads or writes one goes by `reg::from_file` and `reg::to_file` (`data-packs.md`, "Numbers"). A world that has any is of
`format` 2, so that no server from before there were any opens it and takes such a chunk for a broken one; one that was made of a preset (`dimensions`: what each of its dimensions was made with, as
the preset has it, and `null` for one of the three that it has not; `data-packs.md`, "Dimensions") is of 4, for a server that knows nothing of that would go on with other terrain (3 was such a one for a few days: it is read, and written as 4); every other stays of 1. Whom something names is kept as a UUID, and is looked for when
it is asked for, not only as it is read: that one's chunk may be the next to come (`entity::Ref`;
`docs/architecture.md`, "Who an entity is"). An entity whose UUID is in the level already is passed over, and the
log says so. Who sits on something is kept behind it, in the chunk of what they all sit on in the end - or in the file of the
one player among them (`riding.md`, "Death, chunks, dimensions"). Anything that is read back goes through a reader that
refuses what it does not know - a stack through `item::read_kept` (written by `write_kept`), a section through `Section::load` - and
a chunk that cannot be read is generated anew and said so in the log, never half taken. New state that should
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
the byte behind its count of sections (without it 24 sections begin at -4 and 16 at 0), `poi.bin` and `portals.bin` by being of version 2
(`lowest_unsaid`). So the files of a world like the game's are byte for byte what they were, and a server from before reads them. **A dimension that lies otherwise than when a file was written** - a
data pack came, or went - reads it to its own heights, as vanilla does (`SerializableChunkData.parse`): each section, tick and mark to where it was, what is outside of the
world left out, what is new air and plains. The chunk is not written for that, so what is left out is there again with the pack, until something in the chunk
changes. Who comes, goes or stands in it is no change: vanilla has entities in files of their own, and here such a chunk is written as the bytes it was read from, with
other entities (`OtherHeight`, held beside the chunk for as long). (Vanilla keeps a heightmap of the old bottom if it is as many bits wide, and puts the marks of `PostProcessing` by their place in the list: both are off by the
difference. Here the maps are made anew and the marks go with their blocks.) What is told by its own y - a block entity, an entity, a structure's box, a raid - needs none of this.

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
