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
| `dimensions.end` | `true` | The end, likewise: an end portal leads nowhere. |

What a world has kept of a dimension that is switched off stays on the disk as it is, and is there again when it is switched on. A player who
was saved there comes back at the world's spawn.

## players

| Option | Default | What it does |
|---|---|---|
| `players.statistics` | `true` | What each player has done, counted: the statistics screen, and the objectives of a scoreboard that count by it. |
| `players.advancements` | `true` | Advancements: their screen, the notes in the corner, the lines in the chat, what they give. |
| `players.recipe_book` | `true` | The recipe book: which recipes a player knows, and laying one into the grid by a click. |

What a player's file has of these is kept while they are off.
