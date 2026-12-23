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

## Advancements

`PlayerAdvancements` is `Advancements` (`server/records/advancements.*`), a player's `Records::advancements`; what an advancement and a criterion
are, the namespace `advancement` beside it says, by their numbers.

- **The tables are the pack, worked out while generating** (`tools/mcgen/gen_advancements.py`): who is above and below whom, what is asked for (a mask
  over the advancement's own criteria for each of its lists: one of every list has to be met), what it gives, and each one's bytes as
  `update_advancements` carries them - title, description, the icon with its components, the place in its tree -, which are the same for everybody.
  The generator stops at what no advancement of the pack has: loot or a function for a reward, two recipes, more than 64 criteria, an icon's
  component whose layout it does not know. A version that brings one is looked at, not guessed.
- **Two ways in**: `Game::award_criterion` and `Game::revoke_criterion` (`PlayerAdvancements.award`, `revoke`). Nothing else but the file's reader writes any of it: they keep who
  listens and `Player::listens` true, and put the player on the list below. A criterion **listens** while it is not met and its advancement is not
  done; `listens` has the bit of a trigger as long as any criterion of that trigger does, counted. A trigger asks for the bit, then
  `advancements.listening(criterion)` of each of its candidates: two loads and a shift.
- **An award may award.** What an advancement gives comes at once, in the middle of whatever led to it, and a recipe that is learnt is a trigger too
  (`recipe_unlocked`). All of the first one is written by then. So who calls a trigger holds nothing across it that experience, a recipe
  or another award may move (see "Saying that something happened").
- **What a client is told** (`flushDirty`) is told once a loop, by `Game::tell_advancements`, of those alone of whom something changed: each stands on
  `advancements_changed_` once (`Advancements::noted`), and a loop in which that is empty has cost a test. Its place is where `ServerPlayer.tick` has
  it: **behind TICK, LEVITATION and what follows a fall and a ride through lava** - with one of them behind it, a newcomer's first packet
  would come a loop late and not begin anew - **and ahead of LOCATION**, which is the end of `doTick`: that is told with the next loop.
  Only `/advancement grant ... everything` tells by itself, before and after, so that nothing of it slides in.
- **Which it is shown** is `evaluate_visibility` (`AdvancementVisibilityEvaluator`): a done one and everything above it, whatever its display; and what is
  one or two below a done one, if all of them have a display and none that is not done is hidden. So **a recipe's advancement that is made is told of
  as any other, and the root of them with it** (a client draws nothing of either).
- **The first packet begins anew** (`reset`), if there is anything in it, and that is whoever comes to the server. Neither a death nor another
  dimension tells anything again, and the open tab stays open: `Advancements` goes along. Who has been dead for twenty ticks is in no
  level and has no ticks: what it makes meanwhile it hears of when it is back.
- **The order is a HashSet's** where a client sees it: it lays out its tabs in the order in which it was sent the roots
  (`in_the_order_of_a_set`: by buckets, in a bucket as they came). `everything` goes by id, and so do the announcements of it.
- **In the file** (version 1): each criterion that is met by a key made of both its names - its number moves when a version puts an advancement in
  between, the key does not; the generator sees that no two have one -, and when, in seconds, as vanilla's file has it. A key that is
  nobody's is passed over, and the log says how many there were. Who has met nothing has no bytes there.
- **Announced** is what has a display that says so - all but the roots -, to every dimension (`broadcast_system`), unless the rule
  `show_advancement_messages` is off. A scenario or a probe that lists what was said meets those lines: `mcproto.is_announcement` passes over them.
- **`/advancement`** is `Commands::advancements`; the selector's `advancements={...}` is read in `command_args.cpp` into numbers and asked in `Game::select`. A new
  command that names an advancement takes the argument type `advancement` and looks it up itself (`advancement::find`): that there is none is
  the command's error, not the parser's.

**Where this differs from vanilla**: the children of an advancement go by their ids - where each lies in the tree (`TreeNodePosition`), and in which order
`from` and `through` come to them. In vanilla they lie in a set by their addresses, in another order each time the server starts. **Left out**: loot and functions
as rewards, for no advancement has them as long as there is no data pack but vanilla's.

Tests: `tests/unit/records/advancements_test.cpp` (the tables by hand from the JSON, the packets, progress against a model),
`scenarios/advancements.py`; against vanilla `records_probe.py -k advancements`: `advancement_table` holds each of the 1866 to the real server's, field by
field, `advancement_shown` which are shown with each of the 126 made by itself.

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
