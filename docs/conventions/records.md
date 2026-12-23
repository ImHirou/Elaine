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

## Teams

What a team is lies in the scoreboard; what follows from being of one is `src/server/records/teams.cpp`, `/team` is
`src/server/commands/team.cpp`.

- **Whose team somebody is of is asked by row**: `Game::team_of(row)` (`Entity.getTeam`, of what is tame its owner's where it has none of its own,
  in whichever dimension that one is), a number of `teams_->teams` that holds until the next `follow_teams`: nobody keeps one, nor a `team_at`,
  over anything that may write (a death does: a cube's parts join its team). What is kept is the name. Behind it lies a number by slot
  (`entity::Teams`, `ents_.teams`): `Store::create`, `set_uuid` and `destroy` keep it for whoever is no player, `seat_player` for who is.
- **Which question**: `same_team` is `isAlliedTo(team)` and is asked where vanilla compares teams; `allied` is `isAlliedTo(entity)` and has all of it -
  the team, whose somebody is, an illager's friends, a class's hook `ally`; `sides_with` is what an `ally` hook calls for `super`. Damage is
  `teams_spare(row, other)`, which is `!doTeamsAllowDamage`, and between players `can_harm_player`, which has the game rule `pvp` too: a new way to
  hurt somebody asks what its class asks, and most ask nothing (a skeleton's arrow hurts a skeleton of its team).
- **Who may push whom** is `pushables_by`, of a box: `EntitySelector.pushableBy` (the push of living things has it in `push_entities`). `pushables_in` is without teams, and right for what
  vanilla looks for with `isPushable` alone (a wall to a boat, one cart beside another).
- **Two flags stand in front of all that** (`teams_hold_`, `teams_spare_`: some team has a collision rule, some spares its own) and `ents_.teams.none()`: a
  server with no teams, or with teams for their colours alone, pays a test a push and a test a hit.
- **Whoever writes of a team calls `Teams::written`** when it has let go of the scoreboard: this game goes by what was written, and its players are
  told before anything else is said - the answer to `/team join` names somebody by the team they have joined. The other games find it with their next loop.
- **A name**: `display_name(row)` is `getDisplayName`, as the team shows it, and what every message takes; `entity_name(row)` is `getName`, for what
  vanilla asks `getName` or `getPlainTextName` for (a selector's `name=`, a log line, who a cart with a command block is). Of a player who is elsewhere
  `player_display_name(name, uuid)`. What goes before a name and behind it is in every line that names a member, so no text of a team is more than
  `kMostTeamText` bytes: `/team` refuses it, and one that came by a file is not shown.
- **Said to a team, or to all but one**: `Teams::tell_death`, `Teams::message` - this game's players there and then, the others' by `tell_team` (a `Tell` whose
  audience goes by a team: `TeamTell`, the name, what is said). Who is of it the game that hears it decides.
- **Who is made of somebody** is of their team by `Teams::hand_on` (`ConversionType.convertCommon`: the old one is of it no more), behind `convert_common`;
  who is called by somebody by `Teams::join`. Who is gone for good is struck off once a loop (`Teams::strike_off`), who leaves with a chunk or for
  another dimension is not: `remove_entity(slot, true)` takes the number off them first.
- **Nothing here asks what only a client does**: whose name is over a head (`nametagVisibility`), who is seen though invisible, the colour of what glows, the
  names in the tab list, and that a player's own client does not push. The packets say it, and they are the scoreboard's.

Its scenarios are `tests/integration/scenarios/teams.py`, its steps against vanilla `tools/vanilla/record_steps/teams.py` (`compare.py records_probe -k team`).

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
