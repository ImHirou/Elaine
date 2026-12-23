# What is kept of what players did: statistics, advancements, the recipe book, the scoreboard

Four systems that nearly everything a player does speaks to, and that share how they are reached: whoever makes something happen says so
in one line, where vanilla's method says it, and knows nothing of who listens.

## Where things are

| Where | What |
|---|---|
| `src/server/records/records.hpp` | `Records`, what a `Player` has of its own: `Stats`, `Advancements`, `RecipeBook` |
| `src/server/records/stats.*` | a statistic's number (`stat::Id`), a player's counts, `Game::award_stat` / `reset_stat` |
| `src/server/records/criteria.hpp`, `criteria.cpp` | `Game::Criteria`: a function a trigger (`CriteriaTriggers`), what each asks |
| `src/server/records/advancements.*` | how far a player is with each, what it is told, rewards |
| `src/server/records/recipe_book.*` | which recipes it knows, how its client shows them, a recipe laid into a grid |
| `src/server/records/scoreboard.*` | objectives, scores, display slots, teams: the server's one, and a game's look at it |
| `tools/mcgen/advancement_data.py` | the numbers: of an advancement, a criterion, a recipe. Every generated table goes by them |
| `tools/mcgen/gen_stats.py` | `stats.hpp`, `triggers.hpp`: the statistics and the triggers there are |

New files of `src/server/records/` and `tests/unit/records/` are found by CMake by themselves.

## Saying that something happened

- **A statistic**: `award_stat(pi, stat::used(item))`, `award_stat(pi, stat::gen::kJump)`, `reset_stat(...)` - where vanilla says `awardStat`
  and `resetStat`, in its order among what else that method does, and nowhere else. Never `Player::records.stats` directly: the
  scoreboard hears of a statistic by these two.
- **A trigger**: `Criteria::consume_item(*this, pi, stack)` - where vanilla says `CriteriaTriggers.CONSUME_ITEM.trigger(...)`, with what it
  says there and at that moment (before the stack shrinks, or after). The first thing in it is a bit test (`Player::listens`), so a call may
  stand in a tick; what is only made to be handed over stands behind `if (Criteria::heard(*this, pi, trigger::kX))`.
- Only for a player: "instanceof ServerPlayer" in vanilla is `row < players_.size()` here. A player of another dimension is nobody
  here (`dimensions.md`): what it is credited with from afar is said in "What is left out".
- What is awarded is experience, stacks and recipes: **a stack held by reference into an inventory may be another's place after a
  trigger** (a reward goes into the inventory). Read what is needed of it before, or copy it.

## Whose it is

`Records` is the player's: no life ends it (`restoreFrom` takes the same `ServerPlayer`'s counters), no dimension keeps it (it moves with the
`Player` in a `Crossing`; what the file that travels beside it says of it is not read). It holds **no stack, no row, no handle and no tick of
a game** - whatever is a number of one of those is what a traveller may not carry (`dimensions.md`, "What crosses").

On disk it is three runs of bytes at the end of the player's file (version 18), each written and read by its own class and begun with a
version of its own: one that cannot be read begins anew, and says so in the log, and takes nothing else with it. Ids in them are this data
version's, as everywhere in that file.

## The numbers

An advancement's number is its place among all: those with a `display` first, by id, then the rest (1740 recipes' advancements, which no
client is ever told of). A criterion's: the criteria of all advancements in that order, each advancement's in the order of its file - so an
advancement's criteria are a range, and what must be kept only of what a client sees (when a criterion was met) is kept below one bound. A
recipe's: its place among all ids of `data/minecraft/recipe`, sorted.

## The scoreboard: one for the server

Every dimension's game reads and writes it and none may wait: `/scoreboard players add` in the overworld and in the nether in one tick are two
added, and the line behind either reads what was written. So it is neither a setting with a copy a game (`setting.hpp`: the last word wins, one
of the two is lost) nor mail, but **one store behind a mutex**, beside `server::Shared` and by the same rule - what the server has one of and a
game needs in the tick it asks. What keeps a tick from wanting it twice:

- **Teams are read off a snapshot.** A game has a `TeamView`, which never changes and is replaced when a team did, and `team_[slot]`: whose
  team who stands in an entity slot is of. A fight, a push and a mob's look at somebody cost a load. While there is no team at all that is one
  test for everybody.
- **A criterion nobody asks for costs a test.** Which criteria some objective has is known to a game without the mutex; `award_stat` of a
  statistic no objective counts goes no further than its own number.
- **What clients are told is a log**, written under the mutex in the order things happened. Each game says the log's records to its own players
  and knows how far it has read; that there is more is one atomic load a loop (`Game::tell_scoreboard`). A game that has just written
  something tells it at once, so that its players hear of it before the answer of the command, as in vanilla; the players of the others hear it
  with their game's next loop (difference 4 of `dimensions.md`).
- **A traveller is told nothing twice and misses nothing**: how far its client has been told goes along with it, and the game it arrives in says
  the rest. The log keeps what the slowest game or a traveller has not read yet.

## What blocks say

A block says it in the function that is its class's method here (`server/blocks/`, `server/redstone/`, `server/end/`), at the place that
method has it. What is shared:

| What | Where |
|---|---|
| a menu that is opened (`open_chest`, `interact_with_furnace` ...) | `Game::use_block`'s `looked_into`, and each block that opens its own: whether the menu came or a lock kept it shut, but never for a spectator, whose click asks a block for its menu and does not use it |
| `mined/<block>` | `Game::destroy_block` alone, right before `player_destroy`: `Block.playerDestroy`, which a creative player's break and a hand that is no tool for it never reach. A plant of two blocks is counted by its own name, though its drop is given for air by then |
| who is near (`construct_beacon`, `summoned_entity`, `crafter_recipe_crafted`) | `Game::players_in(box, f)`: `getEntitiesOfClass(ServerPlayer.class, box)`, which are the players whose box meets it and who do not watch. It goes through the players and not the grids: what it costs is how many there are, however many mobs stand about. The dragon's are who sees the bar of its fight |
| `enter_block`, `slide_down_block` | `Game::tick_player_body`, behind the player's own tick of physics; a gateway a pearl flies into is its thrower's (`portal_entity_inside`) |
| `avoid_vibration` | `Game::sneaks_by`, from `game_event`, of an event that who sneaks makes nobody hear |
| `player_generates_container_loot`, of a brush | `Game::unpack_brushable`; a container's is the menu's |

- **A click that waits for its loot is counted once**: it is played again when the table is there, and it is that time that counts.
- **What a player is in** physics names only while somebody listens (`phys::World::names_entered`): each state once, in the order the
  body met them, and only where there is a block that does something to who is in it, or a fluid. All that the jar's advancements ask for
  - water, a gateway of the end - is one of the two. Vanilla names every block that is no air; a criterion on a flower (a data pack's)
  would want the short way of `apply_block_effects` switched off for its listeners. String is named by its cell and not by its shape
  (`TripWireBlock.getEntityInsideCollisionShape`), so of who is over it as well: a criterion on string would want that asked first. Who
  is dying is in no block and slides down none (`isAlive`, in `checkInsideBlocks`).
- **Nearly everybody listens for a block for good**: the gateway's advancement is few people's. So what `enter_block` does with a state no
  criterion names has to be a lookup, for who swims says "water" twenty times a second.
- **What was used may be air.** Of the last bottle of water poured onto water `CauldronInteractions` asks the stack what it was after it has
  been used up: `used/minecraft:air`. Poured into an empty cauldron it was asked in time. Both are kept.
- **Who sneaks by**: a sensor or a warden within its reach that would have heard the same of who does not sneak, and has nothing on its way to
  it yet. A shrieker does not listen to what one can sneak past. One call an event, however many there are.
- A trial spawner's `resetStatistics` is its own count of mobs, and no statistic. A respawn anchor, an end portal's frame, a conduit, an
  enchanting table and the click on a crafter say nothing in vanilla either.

## The test client and the probe

`mcproto.Client` keeps what it is told of the four systems as a vanilla client does (its section "what is kept of what players did": every
field of every packet, and the handlers it was read from). `stats`, `advancements`, `book`, `book_settings`, `objectives`, `shown_objectives`,
`scores` and `teams` are the last word of each; `stat_packets`, `advancement_packets`, `book_packets`, `score_packets`, `tab_packets`, `ghosts`
and `toasts` are lists, in the order things came.

- **Every packet makes the model anew**: `before = c.scores` stays what it was. The lists grow: take `c.score_packets[mark:]`.
- **What a client throws at is an assertion** - an objective added twice, somebody taken out of a team that is not theirs -, and so is what it
  only passes over where a vanilla server never sends it: a score of an objective or progress of an advancement it was not told of, a team
  that is there already, a recipe removed that it does not know. One thing looks like that and is vanilla's: `set_display_objective` with an objective
  the client does not have shows nothing there (`ServerScoreboard.setDisplayObjective`, `getStopTrackingPackets`).
- **`recv()` hands none of these packets out**; `wait(name)` does, for this and for whatever else the model takes. It waits for the next one:
  what came before it is in the model.
- An entry of a registry has its namespace (`"minecraft:crafting_shaped"`), an item is its number, a stack `(item, count, components)`; a display
  has the field names of its codec (`crafting_station`, `contents`). A tag among a recipe's ingredients is `"#minecraft:planks"`. `teams[...]["death_messages"]`
  is None: no packet says it.

`tools/vanilla/records_probe.py` plays the modules of `tools/vanilla/record_steps/` (`__init__.py`: what one has; `Probe`: what it has in its
hands) to two clients on both servers: `compare.py records_probe -k <part>`. `--selftest` tries the decoders and the model on packets written
out by hand, without a server: run it after a change of either. What to know when writing steps:

- What a number means only on its server is left out: an entity's id, **a recipe's display id and its group** (`book()` in `record_steps/client.py`),
  where an advancement lies among its siblings. Names, UUIDs and times are replaced by the probe.
- Players' own ticks go on in a game that stands, one a loop, and how many loops there are is nobody's to say: a statistic that counts ticks
  (`play_time`, `time_since_rest`) is compared by its being there.
- Whoever joins has had its first twenty-five loops before `third()` returns: the advancements and recipes of `tick`, `inventory_changed` and
  `location` have come.
- The part `clients` says what a module broke off with, and what a client could make nothing of. A row there on vanilla's side is a mistake of
  the module or of the test client.

## What is left out

(Entered by whoever leaves it out, with why.)

- **Whoever has gone to another dimension meanwhile**: vanilla finds the owner of what flies and whoever hurt a mob last in every dimension
  (`EntityReference.getEntity`: `Level.getEntityInAnyDimension`), and counts it theirs. Here they are nobody's: a target or a bell that an
  arrow hits once its shooter has gone through a portal gives neither `target_hit`, `bell_ring` nor "Bullseye", a pearl that flies into a
  gateway then is nobody's step into it, and a mob that dies beside a catalyst nobody's kill.
