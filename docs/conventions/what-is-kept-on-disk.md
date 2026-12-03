# What is kept on disk

A chunk's bytes are `world/chunk_io.*`'s, the game's part of them `server/persist.cpp`'s;
both begin with a version byte, and a change of layout is a new version that still reads the old. Ids in them
are this data version's (`world.json` says which). Anything that is read back goes through a reader that
refuses what it does not know - a stack through `item::read_untrusted`, a section through `Section::load` - and
a chunk that cannot be read is generated anew and said so in the log, never half taken. New state that should
survive a restart is written there, marked (`Dimension::mark_dirty`) when it changes, and gets a line in
`the_world_is_kept` (run.py) - or, when it needs time to pass, a scenario of its own that stops the server and
starts it again (`falling_block_survives_a_restart`, `a_tick_waits_for_its_chunk`). What an import cannot make
ours it keeps as a tag (`import.hpp`), never drops. What a player keeps is `server/player_data.*`'s, under the
same rules (a version byte, a reader that refuses, a file that is whole or new), and gets a line in
`a_player_comes_back`; no file is read or written on the tick thread - `server::Files` hands it to a worker.
