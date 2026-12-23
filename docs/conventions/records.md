# What is kept of what players did: statistics, advancements, the recipe book, the scoreboard

Four systems that nearly everything a player does speaks to, and that share how they are reached: whoever makes something happen says so
in one line, where vanilla's method says it, and knows nothing of who listens.

## Where things are

| Where | What |
|---|---|
| `src/server/records/records.hpp` | `Records`, what a `Player` has of its own: `Stats`, `Advancements`, `RecipeBook` |
| `src/server/records/stats.*` | a statistic's number (`stat::Id`), a player's counts, `Game::award_stat` / `reset_stat` |
| `src/server/records/criteria.hpp`, `criteria.cpp` | `Game::Criteria`: a function a trigger (`CriteriaTriggers`), what each asks |
| `src/server/records/conditions.hpp`, `conditions.cpp` | what a condition of a criterion means: the predicates, over the table |
| `src/server/records/advancements.*` | how far a player is with each, what it is told, rewards |
| `src/server/records/recipe_book.*` | which recipes it knows, how its client shows them, a recipe laid into a grid |
| `src/server/records/scoreboard.*` | objectives, scores, display slots, teams: the server's one, and a game's look at it |
| `tools/mcgen/advancement_data.py` | the numbers: of an advancement, a criterion, a recipe. Every generated table goes by them |
| `tools/mcgen/gen_stats.py` | `stats.hpp`, `triggers.hpp`: the statistics and the triggers there are |
| `tools/mcgen/gen_criteria.py` | `criteria.hpp`: what each criterion asks, and by what it is found |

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

## Triggers

**What a criterion asks is a row, not code.** `gen_criteria.py` compiles the `conditions` of all 4045 into terms - a condition, and what of its
trigger it is asked of (`field::kItem`, `kEntity`, `kPlayer` ...) -, all of which have to hold; names and tags are ids by then, a block with
its properties the states it can be in. A trigger's function in `criteria.cpp` hands over what the terms ask of, `conditions.hpp` says what each
means. The jar's advancements use a small closed set of the predicates there are, and **the generator stops at any other, with its name**, as it
does at a class it was ported from that has changed (`PORTED`). A new one is: the field in `TRIGGERS`, or the kind in `CONDS` with the method of `Compiler`
that reads it; its case in `conditions.hpp`; what a `World` has to answer for it (the game's: `Game::Criteria::World`, a test's: `criteria_test.cpp`).

- **The order**: the trigger's own terms, then the player's (`instance.player()`), the cheapest first; whatever matches is collected and awarded
  behind all of them. Of several that one event meets the order is that of vanilla's hash map (`kCriteria[c].order`): it is seen, a client is given
  the recipes in it. (The map of a newcomer. Who comes back with 1536 or fewer of `inventory_changed` left has a smaller one in vanilla, and
  what one stack gives it may come in another order.)
- **None is looked for among all.** `of_trigger` has those of a trigger; those of a stack are found by its item (`of_item`: 29 at the most, of 1914), a biome's by the
  biome, a recipe's by the recipe, and only what is open is asked (`listening`). So what a slot costs is what its item still gives, and nothing at all once
  a player has met everything of the trigger: `Player::listens` has no bit for it. A trigger that comes to have hundreds gets a way of its own as well.
- **Nobody** (`kNobody`) is null: every predicate of an entity says no, and what is turned round (`inverted`) yes. A place over or under what can be
  built in, or in a chunk that is not there, has no biome, no structure and no block (`Level.isLoaded`). What may be gone by then - who fell to
  an arrow, what blew up - is handed over as its type, and the generator lets nothing else be asked of it.
- **In a structure** is in the box of one of its pieces, and the chunk has those (`Chunk::structure_boxes`, `spawning.md`): of the structures an
  advancement asks for (`gen_criteria.structures_asked`), and of no other.

**Three are said by the server itself**, and by nobody else. `TICK` behind a player's menu (`Game::sync_menus`), `LOCATION` with every twentieth of its ticks
(`Game::tick_players`), and **`INVENTORY_CHANGED` by the menu that finds it**: every look at a menu begins with `Criteria::look`, which finds
each slot of the player's own inventory whose stack is another than when it was last looked at (`menus.md`). Whoever changes what a player has marks
its menu (`touch_inventory`), as for its client's sake - and also where the client knows already, as of what it threw away itself.

Compared by `compare.py records_probe -k asks`: a newcomer's stacks one by one with the recipes in their order, menus that open and shut, where it is,
what it looks at. `tests/unit/records/criteria_test.cpp` holds the table to the pack's words, and says what a slot costs.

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
