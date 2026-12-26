# What is kept on disk

A chunk's bytes are `world/chunk_io.*`'s, the game's part of them `server/save/persist.cpp`'s;
both begin with a version byte, and a change of layout is a new version that still reads the old (now: a chunk 5, its block
entities 8, its entities 8, a player's file 19, a map's 4, `portals.bin` 1, `poi.bin` 1, `raids.bin` 1, `dragon_fight.bin` 1, `scoreboard.bin` 1, `storages.bin` 1; what each version brought is said where it is
declared: `world/chunk_io.cpp`, `server/save/persist.hpp`, `player_data.hpp`). Ids in them
are this data version's (`world.json` says which). Whom something names is kept as a UUID, and is looked for when
it is asked for, not only as it is read: that one's chunk may be the next to come (`entity::Ref`;
`docs/architecture.md`, "Who an entity is"). An entity whose UUID is in the level already is passed over, and the
log says so. Who sits on something is kept behind it, in the chunk of what they all sit on in the end - or in the file of the
one player among them (`riding.md`, "Death, chunks, dimensions"). Anything that is read back goes through a reader that
refuses what it does not know - a stack through `item::read_untrusted`, a section through `Section::load` - and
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
(`chunks/minecraft/<dimension>/`, `WorldInfo::chunk_dir`); a map's file is the game's whose dimension it shows (the
file names it; the maps' numbers are the server's, `server::Shared`); a player's file, `world.json`, `ops.json`
and the other lists of who may come in (`access.md`: vanilla's files, and `access.json`)
are the hub's, which a game hands bytes; so is `scoreboard.bin`, beside `world.json` and written with the overworld's
state, out of the one store every game writes (`records.md`: one that is refused is moved aside, and the scoreboard begins empty), and so is
`storages.bin`, the tags of `/data storage` (`commands.md`, "/data"; `server/commands/storages.cpp` has the layout), which an import makes of
`data/<namespace>/command_storage.dat`; `portals.bin`, beside a dimension's chunks, is its game's (where its nether
portal blocks are: an index that the chunks correct as they come, so a file that is lost or refused costs nothing
but a search - `Game::load_portals`, `save_portals`, `index_portals`). So is `poi.bin`: every point of
interest of the dimension and who holds it (`villages.md`) - what blocks there are the chunks say again, who holds them only this; an import makes it of vanilla's `poi/*.mca`, with nobody holding any (`import.hpp`). So is `raids.bin`: the raids that go on there, and the last number one was given
(`raids.md`) - who is of one is in each raider's tag. It is read before any chunk is, and one that is refused is a dimension without raids. So is `dragon_fight.bin`, beside the end's: what has
become of the dragon (`end.md`; `server/end/fight.cpp`). An end without it - of a world from before there was a fight, or a new one -
is looked at and the file made; one that is refused is as good as none. A player's file begins with its version and then the dimension the player
is in - the hub reads those two bytes to know whose player it is, and no more. `world.json` keeps one thing of each
kind for the server (the spawn and its dimension, the weather, the sequences, the boss bars of `/bossbar`, the
game rules somebody has set: `game_rules`, by name, the hub's copy; when a wandering trader may come: `wandering_trader`,
the overworld's word) and one for each dimension where each
has its own (`time.game` the overworld's count of ticks, `time.games` the others'; a clock by its name): what is
added there says which of the two it is, and a game hands over only what is its own (`WorldState`).
Its `generator` says what makes the world where the files have nothing: the overworld's `type` (flat with its `layers`,
noise, or void), `structures` - the list the world was made with, the nether's and the end's among them - and
`nether_and_end`: the nether and the end have their terrain. Absent, they are the void - a world from before they were
made here, an imported one, one made with `generate-nether-and-end=false` - and stay it: nothing turns it on for a
world that is there, whose chunks would end at a wall of what came later.
