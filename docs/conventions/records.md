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
| `src/server/records/scoreboard.*`, `scoreboard_state.hpp`, `scoreboard_file.cpp`, `name_table.hpp` | objectives, scores, display slots, teams: the server's one; its tables; its file, a vanilla world's; the tables' order |
| `src/server/records/scores.hpp`, `scoreboard_game.cpp`, `score_holders.hpp` | `Game::Scores`: a game's look at it - who is told what, what is counted, whom an argument means, a score in a text |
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
- **What a game counts is noted down and written once a loop.** `score_add` and `score_set` ask one bit without the mutex, and where an
  objective has the criterion write a line into `Game::counted_` - criterion, number, and whose: by the name its scores are kept by, since a row
  may be another's, or its player in another dimension, before the loop ends. The loop's end writes them all, in their order, in one hold
  (`write_counted`). Four statistics of every player go up in every tick: 500 changes are one hold, and one packet each. Whatever of this
  game reads or writes the store in between - a command, a selector, a text, somebody who joins - reaches it through **`Game::scoreboard()`**, which
  writes first what was counted: a line reads what happened before it. Nobody of a game says `shared_.scoreboard()` but what asks without the mutex.
- **What clients are told is a log**, written under the mutex in the order things happened. Each game says the log's records to its own players
  and knows how far it has come; that there is more is one atomic load a loop (`Game::tell_scoreboard`, as a loop ends). A command that wrote
  something tells it at once, before its answer, as in vanilla; the players of other dimensions hear it with their game's next loop
  (difference 4 of `dimensions.md`).
- **A traveller is told nothing twice and misses nothing**: how far its client has been told goes along with it (`Traveller::scores_told`), and the
  game it arrives in says the rest (`Scores::catch_up`). Vanilla says nothing of the scoreboard to who changes its dimension or comes back from
  death, and neither does this.

Who writes what and who reads it, thread by thread, is the table at the head of `scoreboard.hpp`. The mutex is a leaf: who holds it takes no other,
sends no packet and looks up no row, so names and displays are made before it is held. It is not recursive: a function that is handed a
`Held` never calls one that makes one.

**The log.** Pieces of 64 KiB, of which the last 4 MiB are kept, whoever has read them: it knows no readers and waits for none. So a game
that stands for a minute and a traveller who waits at a portal hold nothing back. Who comes back for something older than what is kept is told
everything anew (`Reading::lost`): what its client has is taken away - a game remembers which objectives and teams that is, `ScoreboardSeen` -
and all there is follows. A game nobody is in reads nothing. The bytes are read without the mutex: a piece is written at its end alone, and
is held by whoever reads it.

**Several changes of one score** are one packet to who has heard none of them: a `set_score` behind which another of the same score is
written is marked dead, and passed over. Vanilla sends each. A client that shows a score shows the last either way; who counts packets sees
fewer here (what a loop counted, a line that writes one score several times, what another dimension wrote in one loop). Nothing else is
ever left out or moved.

**Orders** that a client or a line sees are vanilla's: `NameTable` is fastutil's hash map place for place - objectives and holders at a load of
a half, teams at three quarters -, a team's members a `HashSet`. Its `down()` is what a list is made of (`objectives list`, what a newcomer is
told), its `up()` a stream (`*`, the file). One list has no order in vanilla either: the scores of one holder (`players list <who>`), whose map
goes by the objects' identities.

**Whom an argument means** (`score_holders.hpp`): a score holder is any name, so an argument of it is only read - one game runs the line, whomever it
names wherever they are, as with `/bossbar`. `score_holders()` is the one way to ask. A new argument that is a selector which is only read gets a
line in `Game::selectors_of`.

**A score in a text** (`text::resolve_scores`, `Scores::resolve`): what stands in its place is put there where vanilla resolves a component - a command's
argument (`Scores::resolved`: `/tellraw` for each who reads it, `/bossbar`, `/scoreboard`), a book that is opened or laid on a lectern, a sign with
`allow_op_features` that is written in a level. Anywhere else it stays as it was written, and a client shows nothing. Whoever ports a command with a
component calls `Scores::resolved` instead of taking the argument's tag.

**On disk**: `<level-name>/scoreboard.bin`, a version of its own, everything by its name (`scoreboard_file.cpp` has the layout). The hub writes it
where it writes `world.json`, if anything changed; a game writes what it has counted before it hands over its last state. One that cannot be
read is an empty scoreboard, and the log says so. A vanilla world's (`data/minecraft/scoreboard.dat`) is taken over with the world: what of it
cannot be read is left out, where vanilla would begin with none.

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

## What is left out

(Entered by whoever leaves it out, with why.)

- **The scoreboard**: waypoints (`updatePlayerWaypoint`, `updateTeamWaypoints`: there are none here). `/execute if score`, `store ... score` and what a
  data pack's functions and predicates ask of it: those are not here. A text in an item modifier that is resolved for an entity (`set_name` with
  `entity: this`) is refused as before. A selector in a sign or a book finds the entities of the dimension it is in, and players anywhere by their
  name: only a line that is typed asks the other games. The page of a book that a resolved score makes too long is measured by its bytes, not by the
  letters of its JSON.
