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
| `players.hunger` | `true` | Hunger. Without it food stays full and nothing costs any: everybody may always sprint, nobody starves, health comes back as to who is full (a point every four seconds), and what is eaten gives its effects alone. |
| `players.join_messages` | `true` | "Steve joined the game", "Steve left the game" in the chat. The log has both in any case. |

What a player's file has of these is kept while they are off: it is there again when they are switched on.

- **Without statistics** the screen of them shows noughts, and an objective that counts by one stands still. How long a player has not slept
  is counted all the same: the phantoms go by it.
- **Without advancements** nobody makes any, the screen is empty, `/advancement` says why it does nothing, and a selector with
  `advancements={...}` finds nobody. What a recipe book learns it learns mostly by advancements: without them a player knows what it has
  crafted itself, and what `/recipe` and knowledge books teach it.
- **Without a recipe book** the book is empty and stays so, `/recipe` says why, and a knowledge book is not used up. The game rule
  `limited_crafting` would let nobody craft anything then: everybody may craft everything, and the log says so.

What each of the three costs on your machine - the memory of a player, the bytes of a join, a tick with five hundred - is printed by
`tests/integration/run.py build/release/elaine --slow -k features_what_is_saved`.

## mobs

| Option | Default | What it does |
|---|---|---|
| `mobs.think` | `true` | Whether mobs have a mind of their own. Without it they stand where they are put, are pushed, fall, burn, are hit and die, and want nothing: for halls and maps with figures in them. One that rests costs next to nothing then. |
| `mobs.awake_within` | `0` | How far from a player a mob thinks, in blocks, up to 1024; `0`: everywhere, as in vanilla. |
| `mobs.spawn_every` | `1` | Ticks from one round of natural spawning to the next, up to 400. |
| `mobs.caps.monster` | `70` | How many monsters there are to a player at the most (and to each 289 chunks about the players). Nought to 1000, as all of these. |
| `mobs.caps.creature` | `10` | ...animals. |
| `mobs.caps.ambient` | `15` | ...bats. |
| `mobs.caps.axolotls` | `5` | ...axolotls. |
| `mobs.caps.underground_water_creature` | `5` | ...glow squids. |
| `mobs.caps.water_creature` | `5` | ...squids and dolphins. |
| `mobs.caps.water_ambient` | `20` | ...fish. |

Whether mobs come at all is a game rule (`spawn_mobs`, `spawn_monsters`).

**`mobs.awake_within` is what carries a large survival world.** Most mobs of a server are where nobody sees them, and thinking is most of what
a mob costs. With `64`, say, a mob that has come to rest further than that from everybody dozes: it is asked nothing more until somebody comes
near or something happens to it - a hit, a push, a lead, a block that changes beside it, a noise it hears, another mob that calls it. It
falls, burns and is hit as ever, calves grow up, hens lay, and who is to vanish far from everybody vanishes. What stands still where nobody is
near:

- farms and villages: villagers do not work, breed or trade among themselves, golems do not come, monsters do not walk into a trap by themselves.
  That is why it is off unless you say otherwise.
- what a mob does or becomes standing there: the sun burns no zombie, a zombie under water does not become a drowned, a mob takes up nothing that lies
  beside it, a snow golem leaves no snow, an armadillo sheds nothing.

Awake wherever they are stay: what swims, flies, is on its way or in a fight, for it does not rest; a wolf, a cat or a parrot that is free to follow
its owner, while that one is in the same dimension (one that sits dozes); a raider for as long as its raid lasts; a warden, until it digs itself in;
the wandering trader and his llamas, until their time is over; a villager that is being cured.

It goes by whole chunks: a mob is awake at least as far as you say, and up to a chunk or two further. Below some 32 blocks monsters would not
notice who comes.

**Without minds** (`mobs.think`) villagers still have what they sell, and a horse still carries its rider. What has begun comes to its end: a wither that
was built is through with gathering its strength after eleven seconds, a warden that is called stands on the ground, a cured villager is one, a creeper that is
lit goes off - and all of them stand there then. Who would come by itself and never leave does not come: no wandering trader, no patrol, no siege, no
skeleton horse in a thunderstorm. What comes by natural spawning comes, and vanishes as ever. The dragon of the end has no mind to lose, and fights.

## entities

| Option | Default | What it does |
|---|---|---|
| `entities.item_seconds` | `300` | How long an item lies about, 5 to 1600 seconds. |
| `entities.arrow_seconds` | `60` | How long an arrow or a trident sticks where it hit, 1 to 1600 seconds. |
| `entities.orb_seconds` | `300` | How long an orb of experience lies about, 1 to 300 seconds: after those every client takes it for gone, whatever the server says. |
| `entities.push` | `true` | Whether what lives pushes what lives. Without it crowds stand in each other, players walk through mobs, nobody is crushed (the game rule `max_entity_cramming` does nothing then), nobody pushes a boat or a minecart by walking into it, and no golem or warden minds whom it bumps into. |

## world

| Option | Default | What it does |
|---|---|---|
| `world.fluids` | `true` | Whether water and lava flow. Without it each block of them stays as it was put. What had yet to flow waits, in the world's files too, and flows when it is switched on again. |
| `world.vibrations` | `true` | Whether anybody hears what is done: sculk sensors, shriekers and catalysts, wardens, allays. Without it none of them ever does, and no shrieker warns anybody or calls a warden, whoever steps on it. |

## network

| Option | Default | What it does |
|---|---|---|
| `network.compression_level` | `4` | How hard what goes out is pressed, 1 to 12 (from which size on it is pressed at all is `network-compression-threshold` in `server.properties`). |

Of the 473 chunks of a view of ten, in a world of terrain, 34 KB each before (a busy i5-9300H; each chunk is pressed once, for everybody
who is sent it):

| Level | A chunk | Time |
|---|---|---|
| 1 | 4.7 KB | 0.11 ms |
| 4 | 4.5 KB | 0.20 ms |
| 6 | 4.3 KB | 0.26 ms |
| 9 | 4.2 KB | 0.96 ms |
| 12 | 3.9 KB | 12 ms |

More than 6 is hardly ever worth it: from 4 to 9 a chunk is a fifteenth smaller, for five times the work.
