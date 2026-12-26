# Options of this server's own: elaine.json

`server.properties` is vanilla's, with its keys and their meaning. What this server can do that vanilla has no word for stands in a file of
its own beside it, `elaine.json`: mostly, what it can leave out.

- The file is written at the first start, with every option at its default. One that is there is never changed: an option that a newer
  version brings goes by its default until you add it.
- `--options=<path>` names another file. Each option can be said on the command line too, by its path: `--dimensions.nether=false`; that
  stands over the file.
- It is read once, at the start.
- A value that cannot be stops the start, and the log says which and what it may be. A name there is no option of is a warning.
- Comments (`//`, `/* */`) and a comma behind the last entry are taken.

**What is not here**: whatever a game rule does - the weather, the time of day, mobs that spawn, raids, phantoms, random ticks: `/gamerule`,
which the world keeps - and whatever `server.properties` has a key for.

**What is switched off costs nothing**: no thread, no memory for each player, nothing in a tick. The default is vanilla, whole.

## dimensions

| Option | Default | What it does |
|---|---|---|
| `dimensions.nether` | `true` | The nether. Without it there is no such dimension: portals do not light, no command knows it, and its thread and its memory are saved. |
| `dimensions.end` | `true` | The end, likewise: an end portal opens and leads nowhere, and an eye of ender finds no stronghold. |

What a world has kept of a dimension that is switched off stays on the disk as it is, and is there again when it is switched on. A player who
was saved there comes back at the world's spawn, with everything they had and what they rode, and stays where they go from there; a bed or a
respawn anchor of theirs in that dimension is theirs still, and counts again when the dimension is there. Where the world's own spawn lies in
such a dimension, the overworld says where it begins until then.

## players

| Option | Default | What it does |
|---|---|---|
| `players.statistics` | `true` | What each player has done, counted: the statistics screen, and the objectives of a scoreboard that count by it. |
| `players.advancements` | `true` | Advancements: their screen, the notes in the corner, the lines in the chat, what they give. |
| `players.recipe_book` | `true` | The recipe book: which recipes a player knows, and laying one into the grid by a click. |

What a player's file has of these is kept while they are off.

## saving

| Option | Default | What it does |
|---|---|---|
| `saving.world` | `true` | Without it the world is read from the disk and never written: no chunk, no `world.json`, nothing. What is built stays for as long as the server runs, and is gone with it. |
| `saving.players` | `true` | Without it no player's file is read or written: whoever comes is new. |

For servers that play one round of something and end: any number of them may run one map's directory at once with `saving.world=false`, and the
map's files are in memory once for all of them. A server that writes the world is kept out while one of those runs, and the other way about: to
change the map, stop them, or change a copy. A directory that nobody has made begins as a new world does, in memory. A vanilla world has to be
taken over once by a server that may write it. The two are two: with `saving.world` alone switched off, players keep what they have from one round
to the next (their files are written into the world's directory); a server that is to write nothing there at all switches off both. The lists of
who may come in (`ops.json`, `whitelist.json`...) are not the world's, and are written as ever.

Of what was changed or made since it started, and is out of everybody's sight, such a server keeps 256 MB: some eighty by eighty chunks. Beyond that
what went out of sight longest ago is as it was on the disk. The log says so when it happens first.

## What a server costs that nobody is on

`server.properties` has `pause-when-empty-seconds` (vanilla's, 60 by default; 0: never): with nobody on for so long the world is saved and
nothing ticks until somebody comes. Here nothing runs then either: a thread wakes for a line on the console, a login, a question of the server list - and
the network's once a second. For many small servers on one machine: leave out the dimensions nobody goes to, say `max-players` as it is (what players have is made for so
many), and give each server few threads - `worker-threads=2` (by default there are as many as the machine has processors).
`tools/idle_cost.py` measures it.
