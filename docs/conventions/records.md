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
  what came before it is in the model. It gives up after `rounds` answers to a ping (600; `ask_stats` 40), or when none comes, and says what did.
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
- The part `clients` says what a module broke off with and where, and what a client could make nothing of. A row there on vanilla's side is a
  mistake of the module or of the test client.
- A module that breaks off, or is not through in four minutes, loses none of the steps it had - if it has one part, keeps a dict of its parts,
  or puts them into `p.steps(part)` -, and the next one is played. A loop of a module's own that waits for something counts its rounds.

## The recipe book

**Two numbers.** A recipe is `RecipeNumber`, its place among all ids (above): what is known, kept on disk, given and awarded goes by it. What a
client calls it by is a **display**'s number, and only the packets have those: a recipe may be shown in several ways (`map_cloning` in eight), a
special one (`CustomRecipe`, and what is brewed) in none. They are numbered as `RecipeManager.unpackRecipeInfo` does, recipe by recipe in the order
of the ids, and so are the groups. `tools/mcgen/gen_recipe_book.py` writes each display out as the bytes of its `RecipeDisplayEntry`, from the
classes it holds to a digest (`PORTED`: a version that changes one of them stops the generator); nothing is encoded at run time. Only
`recipe_book.cpp` reads that table.

- **Which recipe it was.** Whatever makes something finds a row of a table of `item/recipes.hpp` - `item::craft`'s `recipe`, `item::Smelting::recipe`,
  `item::stonecut_recipe`, `item::smith`'s - and `recipe_number(RecipeTable, row)` is its number. A menu says it by itself: `Menu::award_used` where
  something is taken, before anything is used up, by way of `MenuWorld::recipe_used`; a furnace by `Game::furnace_taken`. A new place that crafts for a player asks
  `Game::may_make` before it shows a result and does what `Game::menu_recipe_used` does when it is taken (`RecipeCraftingHolder`).
- **Learning goes through `Game::award_recipes`**, forgetting through `reset_recipes`: they tell the client, count what vanilla counts - displays,
  not recipes - and say `RECIPE_UNLOCKED`, which may award, and so come back in before the packet has gone out. For one that is known
  it is a bit test and allocates nothing: every stick that is made asks.
- **A recipe laid into a grid** (`Menu::place_recipe`, `place_recipe.cpp`) is `ServerPlaceRecipe` whole. What serves which ingredient is
  `StackedItems`, vanilla's search by words of bits; of several items that would do vanilla takes whichever its hash map has first, and here it is the
  one that lies first in the inventory. While a crafting table's grid is filled its result is not worked out (`placing_`); the player's own is told with
  every cell, as in vanilla. What it costs is counted (`Menu::kPlacing`) and paid as whatever else a menu makes for its client: past that a click does
  nothing, and the menu is shown.
- **`limited_crafting`**: a grid asks `may_make` when it changes, not when the rule does or a recipe is learnt - what lies there stays as it is until it
  is touched, as in vanilla. Every client is told by game event 12, one that joins in its login.
- On disk (`RecipeBook::save`, version 1): the settings, how many recipes there are - another number is another data version, whose bits mean
  other recipes: begun anew - and two bits a recipe. Nobody who knows nothing has any bytes there.

Compared by `compare.py records_probe -k recipe` (and `-k knowledge_book`, `-k limited_crafting`): `recipe_table` holds every display to the real server's,
field by field.

**Where this differs from vanilla.** A recipe of another kind than the menu's - no client shows one there - runs vanilla into a `ClassCastException`, which it
logs; here nothing is done. And who is on the way to another dimension in the loop in which `limited_crafting` changes is told nothing of it until it joins again: each
game tells the players it has. (What the client does with it is show or hide what it could not make anyway: the server asks its own copy.)

## What is left out

(Entered by whoever leaves it out, with why.)
