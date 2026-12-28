# What is kept of what players did: statistics, advancements, the recipe book, the scoreboard

Four systems that nearly everything a player does speaks to, and that share how they are reached: whoever makes something happen says so
in one line, where vanilla's method says it, and knows nothing of who listens.

In this order: what all four share (where things are, whose they are, how something is said to have happened, the numbers); each of them -
statistics, advancements and their triggers, the recipe book, the scoreboard and its teams -; where what happens is said, by who says it;
how it is tested; what is left out.

## Where things are

| Where | What |
|---|---|
| `src/server/records/records.hpp` | `Records`, what a `Player` has of its own: `Stats`, `Advancements`, `RecipeBook` |
| `src/server/records/stats.*` | a statistic's number (`stat::Id`), a player's counts, `Game::award_stat` / `reset_stat` |
| `src/server/records/advancements.*` | how far a player is with each, what it is told, rewards; `advancement::Tables`: what they all are |
| `src/server/records/advancement_set.hpp`, `src/server/packs/read/advancements.cpp` | `packs::Advancements`: those of a world whose packs touch any, and their reader ("Of data packs") |
| `src/server/records/criteria.*` | `Game::Criteria`: a function a trigger (`CriteriaTriggers`), what each hands over |
| `src/server/records/conditions.*` | what a condition of a criterion means: the predicates, over the table |
| `src/server/records/asks.*` | what a criterion of a data pack asks: read, and folded into rows of that table's kinds |
| `src/server/records/deeds.hpp`, `tracks.*` | `Game::Tracks`: how far a player has gone in what it is in the middle of, who is credited with a death |
| `src/server/records/recipe_book.*`, `place_recipe.*` | which recipes a player knows, how its client shows them; a recipe laid into a grid |
| `src/server/records/scoreboard.*`, `scoreboard_state.hpp`, `scoreboard_file.cpp`, `name_table.hpp` | objectives, scores, display slots, teams: the server's one; its tables; its file, a vanilla world's; the tables' order |
| `src/server/records/scores.hpp`, `scoreboard_game.cpp`, `score_holders.hpp` | `Game::Scores`: a game's look at it - who is told what, what is counted, whom an argument means, a score in a text |
| `src/server/records/teams.*`, `src/entity/teams.hpp` | `Game::Teams`: what follows from being of a team; whose team who is in a slot is of |
| `tools/mcgen/advancement_data.py` | the numbers: of an advancement, a criterion, a recipe. Every generated table goes by them |
| `tools/mcgen/gen_stats.py` | `stats.hpp`, `triggers.hpp`: the statistics and the triggers there are |
| `tools/mcgen/gen_advancements.py` | `advancements.hpp`, `advancement_tables.hpp`, `advancements.bin`: every advancement as a row, and as the bytes of its packet |
| `tools/mcgen/gen_criteria.py` | `criteria.hpp`: what each criterion asks, and by what it is found |
| `tools/mcgen/check_criteria.py` | ...and whether that is what the pack says, read a second time |
| `tools/mcgen/gen_recipe_book.py` | `recipe_book.hpp`, `recipe_book.bin`: every recipe's displays as packet bytes |

New files of `src/server/records/` and `tests/unit/records/` are found by CMake by themselves.

## Whose it is

`Records` is the player's: no life ends it (`restoreFrom` takes the same `ServerPlayer`'s counters), no dimension keeps it (it moves with the
`Player` in a `Crossing`; what the file that travels beside it says of it is not read). It holds **no stack, no row, no handle and no tick of
a game** - whatever is a number of one of those is what a traveller may not carry (`dimensions.md`, "What crosses").

On disk it is three runs of bytes near the end of the player's file (version 18; behind them stand the places of `Deeds`), each written and read by its own class and begun with a
version of its own: one that cannot be read begins anew, and says so in the log, and takes nothing else with it. Ids in the statistics are those of the data
version that wrote them, which they say (their version 2; `what-is-kept-on-disk.md`, "Files of an older version"): what was counted of a thing that is gone goes with it.

## What the options leave out

`players.statistics`, `players.advancements` and `players.recipe_book` (`docs/config.md`) switch each of the three off for the server. Who says that something
happened knows nothing of it; it ends in the function that is told, at a flag of the game (`Game::has_`):

- **Statistics**: `award_stat` (inline: one test and no call), `reset_stat`, `rode_so_far`; `moved_so_far` works out only what the way costs in food; `send_stats`
  answers with a packet of none. One is counted all the same, for the phantoms ask it: `time_since_rest`, by `tick_stats` itself.
- **Advancements**: a player has `Advancements::none()` - one state for all of them, that is read by everything and written by nothing -, so `Player::listens`
  is nought for good and every trigger ends at its bit test; `Criteria::look` looks at no slot. A client is told once that it has none
  (`send_no_advancements`). `/advancement` and the selector's `advancements={...}` ask the flag.
- **The recipe book**: `award_recipes` teaches nothing, so nobody knows any and whatever asks a book finds it empty; `may_make` lets everybody make everything.
  `/recipe` and the knowledge book ask the flag.

**What the player's file said of it** is not read, and is in `Records::kept` until the next file is written, byte for byte. The one number that goes on is
`PlayerData::since_rest`: where the statistics are on again and it says another than theirs, it is right (`finish_join`). A new thing that is kept of a player and can be
switched off goes the same way: a run of bytes of its own, a field of `Records::Kept`.

## Saying that something happened

- **A statistic**: `award_stat(pi, stat::used(item))`, `award_stat(pi, stat::gen::kJump)`, `reset_stat(...)` - where vanilla says `awardStat`
  and `resetStat`, in its order among what else that method does, and nowhere else. Never `Player::records.stats` directly: the
  scoreboard hears of a statistic by these two.
- **A trigger**: `Criteria::consume_item(*this, pi, stack)` - where vanilla says `CriteriaTriggers.CONSUME_ITEM.trigger(...)`, with what it
  says there and at that moment (before the stack shrinks, or after). The first thing in it is a bit test (`Player::listens`), so a call may
  stand in a tick; what is only made to be handed over stands behind `if (Criteria::heard(*this, pi, trigger::kX))`.
- Only for a player: "instanceof ServerPlayer" in vanilla is `row < players_.size()` here. A player of another dimension is nobody
  here (`dimensions.md`): what it is credited with from afar is said in "What is left out".
- **What was used may be air.** Vanilla asks some stacks what they were after they have been used up, and that is kept: `used/minecraft:air` is
  counted for the last bottle of water poured onto a cauldron of water (into an empty one it was asked in time), for the last fire charge that
  lights a sulfur cube, and for a crossbow that its shot broke.
- **What is no longer there is nobody** (`Criteria::kNobody`), or goes by its type: the zombie that is a villager now, the fish that is in the bucket, a wind
  charge that threw somebody (`Deeds::thrown_by`), whom an arrow killed (`Pierced::killed`), whom a bolt struck. Vanilla hands over the object it has let go of;
  no advancement of the jar's asks for more of one than its type.
- What is awarded there and then is experience and recipes; both may award again. What a data pack gives besides - loot, a function, which may do
  anything - is **owed**, and given where a command may run ("Of data packs"): so a trigger adds no row and takes none away. A stack held by reference into
  an inventory is another's place all the same once somebody's menu was told of it: read what is needed of it before, or copy it.

## The numbers

An advancement's number is its place among all: those with a `display` first, by id, then the rest (the 1740 of the recipes: a client is told of
one that is made, and draws nothing of it). A criterion's: the criteria of all advancements in that order, each advancement's in the order of its
file - so an advancement's criteria are a range. A recipe's: its place among all ids of `data/minecraft/recipe`, sorted - to the generated tables; in a world whose data packs have recipes its place among all there are
(`recipe_of_the_jar`, `place_in_the_jar` lead from one to the other).

**A number of an advancement or a criterion is one of a set of tables** (`advancement::Tables`): the program's own (`advancement::kOwn`), which were
made of the jar's files, or those a world's packs have come to with them, numbered by the same rule. A game has one at a time, its thread finds it
(`advancement::tables()`, `criteria::rows()`), and so do all functions of `advancement`: they are asked for no other set's number. What is kept, sent to
another game or written goes by names.

## Statistics

`StatsCounter` and `ServerStatsCounter` are `Stats` (`server/records/stats.*`), a player's `Records::stats`.

- **A statistic is one number** (`stat::Id`): its kind (`stat::gen::Type`) over what it is of - a block, an item, an entity type, or one of
  `stat::gen::Custom`. `stat::mined(block)`, `stat::used(item)`, `stat::killed(type)` make one; of a custom one its name is enough where
  `award_stat`, `reset_stat`, `Stats::get` are called - they have an overload for it, for that enum is a number too, and as a `stat::Id` it
  would be a block that was mined.
- **The store.** The 78 custom ones are an array, since every tick of a player's counts four of them; the others a flat table with open
  addressing, eight bytes each: a player has some hundreds of the ten thousand there are. Nothing is ever taken out, and nothing is
  allocated where a number that is there goes up.
- **Nought is not none.** `award_stat(pi, id, 0)` and `reset_stat` leave a statistic that its player has, and that its client is told of
  (`Object2IntMap.put`): a glide too short to be a hundredth of a block, `time_since_death` on a death screen. So do not guard a call with
  "if there is anything to count" unless vanilla does. A sum stops at the most an int is; there is no least.
- **What its client is told** (`award_stats`) it is told when it asks (`client_command`, REQUEST_STATS) and at no other time: what was set
  since it asked last, all of it the first time. Every question is answered, as in vanilla, a second one in the same tick with a packet of
  nothing: an answer costs what has changed since the last, and looking for that no more than two words where nothing did.
- **In the file** (`Stats::save`; the layout stands in `stats.hpp`): by kind, in the order of their numbers, each as how far it lies behind the one
  before and its count, two VarInts. What does not add up is refused whole. A file of version 17 has `PlayerData::since_rest` alone, which is where
  `time_since_rest` begins then, and where the statistics cannot be read; the field is written still, and says what the statistic says.

**What a player's own body counts** is counted here, and nowhere else:

| What | Where | As |
|---|---|---|
| `play_time`, `total_world_time`, `time_since_death`, `sneak_time`, `time_since_rest` | `Game::tick_stats`, behind `tick_food` and ahead of what its client is told of its health, in a game that stands too | `ServerPlayer.doTick`: the first two of everybody - who is dead or sees the credits as well -, but not of a spectator beside a chunk that is not there. A death within the tick has set the last to nought before it goes up: of what comes behind `tick_stats` here and ahead of it in vanilla - what a player touches, a crowd it stands in - the end of `tick_players` counts it |
| `walk_`, `sprint_`, `crouch_`, `swim_`, `walk_on_water_`, `walk_under_water_`, `climb_`, `fly_`, `aviate_one_cm` | `Game::moved_so_far`, of each move packet, with what it costs in food | `checkMovementStatistics`: the first that is so, in that method's order. Each move is rounded by itself. The answer to a teleport is a way too, in the air - of nought, unless its client has gone on since (an offset, `tp @s ~ ~ ~5`: `phys::player_answered`); who sleeps goes none. Water counts, and costs, from the move on that ends in it |
| `minecart_`, `boat_`, `pig_`, `horse_`, `strider_`, `happy_ghast_`, `nautilus_one_cm` | `Game::rode_so_far`, from `ride_tick` | `checkRidingStatistics`: how far the rider itself came, by what it sits on (`stat::ridden`), whatever carries that |
| `jump` | `Game::on_move`: of a move, and of the answer to a teleport that says a place higher than that was | `jumpFromGround` |
| `fall_one_cm` | `Game::cause_fall_damage`, of a player | `Player.causeFallDamage`: from two blocks on, whatever it does to it; not of who may fly |
| `leave_game` | `Game::remove_player`, ahead of the save | `PlayerList.remove` |

`time_since_rest` and `time_since_death` are reset by `start_sleeping` and `player_dies`; the phantoms ask the first.

Rounding is `stat::centimetres` (`Math.round` of a float: ends where an int does) and `stat::hundredths` (`(int) Math.round` of a double: the low half
of a long). Tests: `tests/unit/records/stats_test.cpp` (the store against a map), `scenarios/stats.py`; against vanilla `records_probe.py -k stats`.

## Advancements

`PlayerAdvancements` is `Advancements` (`server/records/advancements.*`), a player's `Records::advancements`; what an advancement and a criterion
are, the namespace `advancement` beside it says, by their numbers.

- **The tables are the pack, worked out while generating** (`tools/mcgen/gen_advancements.py`): who is above and below whom, what is asked for (a mask
  over the advancement's own criteria for each of its lists: one of every list has to be met), what it gives, and each one's bytes as
  `update_advancements` carries them - title, description, the icon with its components, the place in its tree -, which are the same for everybody.
  The generator stops at what no advancement of the jar's pack has: loot or a function for a reward, two recipes, more than 64 criteria, an icon's
  component whose layout it does not know. A version that brings one is looked at, not guessed. (A data pack's have all of that: below.)
- **A player's state is one piece of memory** (`Advancements::State`): a head, and words behind it, as many as its tables ask for - who listens, what is
  met, done, shown, has changed -, then a time for each criterion. Of the jar's that is 34 KB, most of it never touched.
- **Two ways in**: `Game::award_criterion` and `Game::revoke_criterion` (`PlayerAdvancements.award`, `revoke`). Nothing else but the file's reader writes any of it: they keep who
  listens and `Player::listens` true, and put the player on the list below. A criterion **listens** while it is not met and its advancement is not
  done; `listens` has the bit of a trigger as long as any criterion of that trigger does, counted. A trigger asks for the bit, then
  `advancements.listening(criterion)` of each of its candidates: two loads and a shift.
- **An award may award.** What an advancement gives comes at once, in the middle of whatever led to it, and a recipe that is learnt is a trigger too
  (`recipe_unlocked`). All of the first one is written by then. So who calls a trigger holds nothing across it that experience, a recipe
  or another award may move (see "Saying that something happened").
- **What a client is told** (`flushDirty`) is told once a loop, by `Game::tell_advancements`, of those alone of whom something changed: each stands on
  `advancements_changed_` once (`Advancements::noted`), and a loop in which that is empty has cost a test. Its place is where `ServerPlayer.tick` has
  it: **behind TICK, LEVITATION and what follows a fall and a ride through lava** (`Game::sync_menus` asks them, the last three by way of
  `Tracks::tick`: each player's behind its menu, of whoever is in the level) - with one of them behind it, a newcomer's first packet would come
  a loop late and not begin anew - **and ahead of LOCATION**, which is the end of `doTick`: that is told with the next loop.
  Only `/advancement grant ... everything` tells by itself, before and after, so that nothing of it slides in.
- **The same is made once.** The clock is read once a loop (`Game::awards_ms_`), so whoever is awarded the same in it is told the same bytes, and
  `AdvancementFrame` copies the last frame to who is told the very same next: `/recipe give @a *` is 395 KB for each, everything 463.
- **Which it is shown** is `evaluate_visibility` (`AdvancementVisibilityEvaluator`): a done one and everything above it, whatever its display; and what is
  one or two below a done one, if all of them have a display and none that is not done is hidden. So **a recipe's advancement that is made is told of
  as any other, and the root of them with it** (a client draws nothing of either).
- **The first packet begins anew** (`reset`), if there is anything in it, and that is whoever comes to the server. Neither a death nor another
  dimension tells anything again, and the open tab stays open: `Advancements` goes along. Who has been dead for twenty ticks is in no
  level and has no ticks: what it makes meanwhile it hears of when it is back.
- **The order is a HashSet's** where a client sees it (`in_the_order_of_a_set`: by buckets, in a bucket as they came): it lays out its tabs in
  the order in which it was sent the roots, and what is done slides in in the order of the progress it reads. That goes through two sets: what
  changed (`progressChanged`, which keeps its buckets when it is emptied: `Now::buckets`), then the packet's own map. As they came is as they
  were awarded: behind the milliseconds of a time stands which of its loop it was. `everything` goes by id, and so do the announcements of it.
- **In the file** (version 1): each criterion that is met by a key made of both its names - its number moves when a version puts an advancement in
  between, the key does not; the generator sees that no two have one -, and when, in seconds, as vanilla's file has it. A key that is
  nobody's is passed over, and the log says how many there were. Who has met nothing has no bytes there. One that a version **renames** is
  another to it: what has to be done then, and if two ever have one key, stands at `gen_advancements._key`. **What is a data pack's own is kept by its
  names** behind those (version 2): a key tells the jar's from one another, and a stranger's from nothing. A file with none of them is of version 1.
- **Announced** is what has a display that says so - all but the roots -, to every dimension (`broadcast_system`), unless the rule
  `show_advancement_messages` is off. A scenario or a probe that lists what was said meets those lines: `mcproto.is_announcement` passes over them.
  **`/advancement grant @a everything` is 121 of them for each who is online, to each**: every one is made and framed once (some 35 us) and copied,
  330 bytes to a reader. That is 16 MB in one loop with twenty online, 0.4 GB with a hundred, and with five hundred 10 GB and two seconds to make them.
  Vanilla says each as well. (What each is told of its own is little beside it: some 5 ms for the first, under one for each of the others.)
- **`/advancement`** is `Commands::advancements`; the selector's `advancements={...}` is read in `command_args.cpp` into numbers and asked in `Game::select`. A new
  command that names an advancement takes the argument type `advancement` and looks it up itself (`advancement::find`): that there is none is
  the command's error, not the parser's.

**Of data packs.** A world whose packs touch `advancement/` has a set of its own, `packs::Advancements`, a part of the packs' `Library`: the jar's and the
packs' together, read whole by `packs/read/advancements.cpp` into rows of the same kinds, with the bytes of each, its place in its tree and what is
asked of its criteria. The program's tables hold it to what it should make of the jar's (`tests/unit/packs/advancements_test.cpp`).

- **What the jar's have none of stands beside the rows**: a title and a description that are any text (`displays`), rewards (`gifts`: loot tables by name or
  written out, recipes by name, a function), more than 64 criteria (`kWide`: lists instead of masks), conditions ("Triggers"). A parent that is not
  there, or one that comes back to itself, makes no mistake: such an advancement is met, rewarded and announced, and stands in no tree - `Row::root` is
  none -, so nobody is shown it (`AdvancementTree.addAll`).
- **Loot and a function are owed** (`Game::rewards_owed_`) and given by `give_owed_rewards`: behind the packet that it happened in, behind the
  players' own ticks and ahead of what is told of advancements, behind the ticks of the connections, ahead of who leaves for another dimension, and behind the command it happened in (`Game::act`) - there
  a function comes into the run, behind the command, as in vanilla. `/advancement` gives at once what it grants. Whoever lets a trigger be said at a new place in the loop looks which of these comes next.
- **What one brings on by what it gives is given within it** (`give_reward`): a stack that awards the next, a recipe that does. Vanilla has a call inside a call there, so what the inner one's function takes away is gone before the outer one's is run, and
  most that would award one another for ever do not. So many deep at the most (`kDeepestReward`); what is deeper comes behind.
- **It ends.** All that comes of one, outside of a run, may take as many commands as one run (`max_command_sequence_length`), a reward counting for one and a loot table for `kTableCosts`; what is left then waits for the next tick (`rewards_late_`), in its order, where all
  that has waited has as much between it, and the log names one, once a minute. Nothing is lost but where more than `kMostLateRewards` wait, or their player leaves the server; who goes to another dimension takes his along. Within a run the run's own end is theirs.
- **When it is announced**: outside of a run behind the function, which has been run by then, and whoever is awarded behind one that waits is announced behind it. In a run vanilla only queues the function, so the announcement comes at once, ahead of what the command answers.
- **A function that takes its advancement back** (`tick` or `location`, the commonest use there is) is run once a tick, or a second, for each player, and its
  client hears nothing: what was awarded and taken back before it is told is told as not done.
- **A `/reload`** that changed them (another object in the `Library`: the same files make the same one, `Advancements::print`) has every player's progress counted
  anew as the game takes the library over (`Game::renumber_advancements`, `PlayerAdvancements.reload`): by names, in whole seconds, less what is gone. The
  triggers go by it at once. What its client has is told anew, all of it, two players a loop (`Packs::tell_some`), and until its turn a player is told
  nothing of its advancements. Who comes from a game that had the other library is counted anew as it arrives (`unpack_traveller`).

**Where this differs from vanilla**: the children of an advancement go by their ids - where each lies in the tree (`TreeNodePosition`), and in which order
`from` and `through` come to them. In vanilla they lie in a set by their addresses, in another order each time the server starts. What a pack's advancement gives of loot, and
its function, come behind the packet or the ticks that it was earned in, not in the middle of it: what else that packet did is done by then. Of a command that is no `/advancement` the loot comes behind its answer, and if that awards another, this
one's announcement is behind the first one's.

Tests: `tests/unit/records/advancements_test.cpp` (the tables by hand from the JSON, the packets, progress against a model, its order against one
of Java's map), `scenarios/advancements.py`; against vanilla `records_probe.py -k advancements`: `advancement_table` holds each of the 1866 to the real server's, field by
field, `advancement_shown` which are shown with each of the 126 made by itself. Of data packs: `tests/unit/packs/advancements_test.cpp`,
`scenarios/advancements_packs.py` (`--slow -k advancements_pack_crowd` prints what a function a player a tick costs with five hundred), `records_probe.py -k apacks`.

## Triggers

**What a criterion asks is a row, not code.** `gen_criteria.py` compiles the `conditions` of all 4045 into terms - a condition, and what of its
trigger it is asked of (`field::kItem`, `kEntity`, `kPlayer` ...) -, all of which have to hold; names and tags are ids by then, a block with
its properties the states it can be in. A trigger's function in `criteria.cpp` hands over what the terms ask of, `conditions.hpp` says what each
means. The jar's advancements use a small closed set of the predicates there are, and **the generator stops at any other, with its name**, as it
does at a class it was ported from that has changed (`PORTED`; of a large one, at the methods that were read). A new one is: the field in `TRIGGERS`, or the
kind in `CONDS` with the method of `Compiler` that reads it; its case in `conditions.hpp`; what a `World` has to answer for it (the game's:
`Game::Criteria::World`, a test's: `criteria_test.cpp`); and its reading in `check_criteria.py`, which holds the finished table to the pack once more, as
a second reader that shares nothing with the first - `generate` stops where the two do not agree.

**A data pack's criterion may ask anything.** `criteria::Maker` (`asks.cpp`) reads every field of every trigger with the readers of loot tables' predicates
(`server/items/predicates.hpp`) and folds what it has read into rows: whatever a row can say is one, of a predicate part by part. What none can - a
name, a score, a predicate by its name, how many there are of a stack - stays as it was read (`criteria::Beside`), behind a condition `kBeside` that names it, and
is asked of the evaluator (`mining-and-loot.md`) in a context of its own, made when the first is asked: `Game::Criteria::World::beside`, `beside_at`,
`beside_gone`. A new kind of row is worth it where many packs ask for it with every tick; a new
field of a trigger is a line in `Maker::fields` and one where that trigger's function hands it over.

- **One event has one purse** (`kWorkOfTheGame`) for all that no row says, and saves whom somebody wants as NBT once (`LootLevel::keeps`): nothing changes while criteria are asked, for what
  they award comes behind the last of them. Where the purse comes to its end the criterion that was at it has no answer - it is not met, and neither is what stands `inverted` over it (`World::met_by`) -; it is asked again with
  the next event, and the log names one of them once. Whoever asks the evaluator at a new place asks through `met_by`.
- **Which advancements somebody has made goes by number** (`kDone`, `kMet`: resolved by `Maker::finish`), and what asks for nothing else is found by a way of its own (`of_advanced`): it can change with the player's advancements alone, so it is
  asked once and then not before one that somebody asks about is another (`Advancements::to_be_asked`, `Rows::asked_about`). A pack that collects something has two or three thousand such criteria of `tick`: mob-heads' 2622 took a player 974 us a tick
  by their names; it is 36 by number, and 1.6 ns with every tick in which none of those is another.

- **The order**: the trigger's own terms, then the player's (`instance.player()`), the cheapest first; whatever matches is collected and awarded
  behind all of them. Of several that one event meets the order is that of vanilla's hash map (`kCriteria[c].order`): it is seen, a client is given
  the recipes in it. (The map of a newcomer. Who comes back with few of a trigger's criteria left has a smaller one in vanilla - of
  `inventory_changed` with 1536 or fewer, of `player_killed_entity` with 48 -, and what one event gives it may come in another order.)
- **None is looked for among all.** `of_trigger` has those of a trigger; those of a stack are found by its item (`of_item`: 29 at the most, of 1914), a biome's by the
  biome, a recipe's by the recipe (a pack's by its name), and only what is open is asked (`listening`). So what a slot costs is what its item still gives, and nothing at all once
  a player has met everything of the trigger: `Player::listens` has no bit for it. Beside that the three that ask for more than one stack look through the
  whole inventory, once for every look that finds anything, as long as one of them is open - and one is for nearly everybody, for good
  (`netherite_armor`). A trigger that comes to have hundreds gets a way of its own as well.
- **Nobody** (`kNobody`) is null: every predicate of an entity says no, also one that is turned round (`inverted`) - who has no child yet, or no
  source, is not asked (`BredAnimalsTrigger`: "child == null"). A place over or under what can be
  built in, or in a chunk that is not there, has no biome, no structure and no block (`Level.isLoaded`). What may be gone by then - who fell to
  an arrow, what blew up - is handed over as its type, and the generator lets nothing else be asked of it.
- **In a structure** is in the box of one of its pieces, and the chunk has those (`Chunk::structure_boxes`, `spawning.md`): of the structures an
  advancement asks for (`gen_criteria.structures_asked`), and of no other. (In a chunk that was imported before chunks kept those of a bastion, an end
  city and a stronghold they are where this version's generator would put one, for nothing was kept then of what the import's files said.)

**Three are said by the server itself**, and by nobody else. `TICK` behind a player's menu (`Game::sync_menus`); `LOCATION` with every twentieth of its ticks
(`Game::tick_players`), and of where its own travel has just taken it (`phys::OwnWay::at`), for it is put back behind that: who hangs in the air is found up to
four blocks further down, so a test of a place has its client fly (who looks through another's eyes is where that one is); and **`INVENTORY_CHANGED` by the menu that finds it**: every look at a menu begins with `Criteria::look`, which finds
each slot of the player's own inventory whose stack is another than when it was last looked at (`menus.md`). **Whoever changes what a player has marks
its menu** (`touch_inventory`) or has it told (`tell_menu`), as for its client's sake - and also where the client knows already, as of what it threw away itself:
a stack that nobody looks at is awarded nothing. (Who does not? With `Player::menu` made const, for once, the compiler names every place that writes to one.)
No tick asks any of the three of who is out of the level (`flag::kGone`: on its way to another dimension, or its death is over): a level ticks who is in it, and
nobody else (`ServerPlayer.tick`, `Entity.commonTick`), so that waits for the arrival, or the respawn. (What a command gives it is looked at there and then: `tell_menu`.)
What was seen is one memory for all menus of a player (vanilla: one a menu, handed on as it closes). The two differ only where an advancement is revoked
while another menu is open and its creative client then sets a slot.

Compared by `compare.py records_probe -k asks`: a newcomer's stacks one by one with the recipes in their order, menus that open and shut, where it is,
what it looks at. That the table is what the pack says is `check_criteria.py`'s to find; `tests/unit/records/criteria_test.cpp` says what a row of it means, and what
a slot costs. `scenarios/criteria.py` has the three above, and makes what no scenario of another area makes: a new advancement that is shown is a few lines in
one of its scenarios, made by what the game does (a ball that is struck, a vault that is opened) and not by `/advancement`.

## The recipe book

**Two numbers.** A recipe is `RecipeNumber`, its place among all there are (above): what is known, given and awarded goes by it, and it is another when a `/reload` brings others (`RecipeBook::follow`; `data-packs.md`, "Recipes"). What a
client calls it by is a **display**'s number, and only the packets have those: a recipe may be shown in several ways (`map_cloning` in eight), a
special one (`CustomRecipe`, and what is brewed) in none. They are numbered as `RecipeManager.unpackRecipeInfo` does, recipe by recipe in the order
of the ids, and so are the groups. `tools/mcgen/gen_recipe_book.py` writes each display out as the bytes of its `RecipeDisplayEntry`, from the
classes it holds to a digest (`PORTED`: a version that changes one of them stops the generator); of a world whose packs have recipes
`packs/read/recipes.cpp` writes them, once a reading. Both lie in the same tables (`item/recipe_tables.hpp`), and nothing is encoded as it is sent.

- **Which recipe it was.** Whatever makes something finds a row of a table of `item/recipes.hpp` - `item::craft`'s `recipe`, `item::Smelting::recipe`,
  `item::stonecut_recipe`, `item::smith`'s - and `recipe_number(RecipeTable, row)` is its number. A menu says it by itself (`Menu::award_used`): behind the statistic of what is taken, an effect with what lay in the grid
  (`Effect::kRecipeUsed`), done with the click's others in their order; a furnace by `Game::furnace_taken`. A new place that crafts for a player asks
  `Game::may_make` before it shows a result and calls `Game::recipe_used` when it is taken (`RecipeCraftingHolder`).
- **Learning goes through `Game::award_recipes`**, forgetting through `reset_recipes`: they tell the client, count what vanilla counts - displays,
  not recipes - and say `RECIPE_UNLOCKED`, which may award, and so come back in before the packet has gone out. For one that is known
  it is a bit test and allocates nothing: every stick that is made asks.
- **What a book is told of many recipes is made once** (`BookFrames`): a frame is known by the bits of what is in it and kept for whoever is to be told the
  very same - all whom `/recipe give @a *` reaches, all who join knowing the same. A long one is stored for the first, who may be the only one, and
  deflated for the second (the numbers: `recipe_book.hpp`).
- **A recipe laid into a grid** (`Menu::place_recipe`, `place_recipe.cpp`) is `ServerPlaceRecipe` whole. What serves which ingredient is
  `StackedItems`, vanilla's search by words of bits; of several items that would do vanilla takes whichever its hash map has first, and here it is the
  one that lies first in the inventory. While a crafting table's grid is filled its result is not worked out (`placing_`); the player's own is told with
  every cell, as in vanilla. What it costs is counted (`Menu::kPlacing`) and paid as whatever else a menu makes for its client: past that a click does
  nothing, and the menu is shown.
- **`limited_crafting`**: a grid asks `may_make` when it changes, not when the rule does or a recipe is learnt - what lies there stays as it is until it
  is touched, as in vanilla. Every client is told by game event 12, one that joins in its login.
- On disk (`RecipeBook::save`, version 2): the settings, how many recipes are known and how many of those are highlighted, then the name of each as 64
  bits (`item::recipe_key`), those that are highlighted first. One that there is not is left out as it is read, as in vanilla. Version 1 - a bit for each of
  the jar's recipes, until 2026-12-27 - is read and not written. Nobody who knows nothing has any bytes there.
- A recipe that goes away with a `/reload` is known all the same (`gone_`): vanilla's book is a set of names. It is in the book again when it is back.

Compared by `compare.py records_probe -k recipe` (and `-k knowledge_book`, `-k limited_crafting`): `recipe_table` holds every display to the real server's,
field by field.

**Where this differs from vanilla.** A recipe of another kind than the menu's - no client's book shows one there -: nothing is done. Vanilla lays none
either: with enough for it it throws (`recipeMatches` casts it to what it is not), and only where there is not enough it clears the grid and sends the ghost.

`limited_crafting` is told where vanilla tells it, when it changes and at the join, and at no crossing: a client forgets it with every `respawn`
(`ClientPacketListener.handleRespawn`), on either server, and nothing in it reads it.

## The scoreboard: one for the server

Every dimension's game reads and writes it and none may wait: `/scoreboard players add` in the overworld and in the nether in one tick are two
added, and the line behind either reads what was written. So it is neither a setting with a copy a game (`setting.hpp`: the last word wins, one
of the two is lost) nor mail, but **one store behind a mutex**, beside `server::Shared` and by the same rule - what the server has one of and a
game needs in the tick it asks. What keeps a tick from wanting it twice:

- **Teams are read off a snapshot.** A game has a `TeamView`, which never changes and is replaced when a team did, and a number by entity
  slot (`ents_.teams`): whose team who stands there is of. A fight, a push and a mob's look at somebody cost a load. While there is no team at
  all that is one test for everybody.
- **Who joins or leaves is one name, and no snapshot.** Most who do are a part of a cube, a vex, what a command summons: with thousands in a
  team a roll made anew for each would stand still all three games. So the store makes a `TeamRoll` (who is of which team, the UUIDs parsed)
  once, notes behind it who joined and left since (`State::since`), and hands a game what it has not seen (`Scoreboard::teams(TeamsSeen&)`).
  The roll is made anew where a team comes or goes, for that numbers them otherwise, or where as many have moved as it has members.
- **A criterion nobody asks for costs a test.** Which criteria some objective has is known to a game without the mutex; `award_stat` of a
  statistic no objective counts goes no further than its own number.
- **What a game counts is noted down and written once a loop.** `score_add` and `score_set` ask one bit without the mutex, and where an
  objective has the criterion write a line into `Game::counted_` - criterion, number, and whose: by the name its scores are kept by, since a row
  may be another's, or its player in another dimension, before the loop ends. The loop's end writes them all, in their order, in one hold
  (`write_counted`). So what vanilla sends between two of them - the `set_health` between `play_time` and `health` - stands ahead of both here:
  no client can tell. Four statistics of every player go up in every tick: 500 changes are one hold, and one packet each. Whatever of this
  game reads or writes the store in between - a command, a selector, a text, somebody who joins - reaches it through **`Game::scoreboard()`**, which
  writes first what was counted: a line reads what happened before it. Nobody of a game says `shared_.scoreboard()` but what asks without the
  mutex, and what counts itself (a kill looks up two teams, which nothing that is counted changes) or reads the teams alone (`follow_teams`).
- **What clients are told is a log**, written under the mutex in the order things happened. Each game says the log's records to its own players
  and knows how far it has come; that there is more is one atomic load a loop (`Game::tell_scoreboard`, as a loop ends). A command that wrote
  something tells it at once, before its answer, as in vanilla - but where nobody hears an answer, which is every line of a function, it is
  told as the loop ends, the last of what a score was in it; the players of other dimensions hear it with their game's next loop
  (difference 4 of `dimensions.md`) - of a frozen server, whose games begin a loop together, in the same loop or in the next, as the threads
  fall: a scenario or a probe step across dimensions waits for it and counts no loops.
- **A traveller is told nothing twice and misses nothing**: how far its client has been told goes along with it (`Traveller::scores_told`), and the
  game it arrives in says the rest (`Scores::catch_up`). Vanilla says nothing of the scoreboard to who changes its dimension or comes back from
  death, and neither does this.

Who writes what and who reads it, thread by thread, is the table at the head of `scoreboard.hpp`. The mutex is a leaf: who holds it takes no other,
sends no packet and looks up no row, so names and displays are made before it is held. It is not recursive: a function that is handed a
`Held` never calls one that makes one.

**The log.** Pieces of 64 KiB, of which the last 4 MiB are kept, whoever has read them: it knows no readers and waits for none. So a game
that stands for a minute and a traveller who waits at a portal hold nothing back. Who comes back for something older than what is kept is told
everything anew (`Reading::lost`): what its client has is taken away - a game remembers which objectives and teams that is, `ScoreboardSeen` -
and all there is follows. A game nobody is in reads nothing. The bytes are read without the mutex: a piece is written behind what anybody has
been handed (`State::unheard`), and is held by whoever reads it. A score that is written a thousand times before anybody has read the log is one
record, written over in its place - or a line of `operation` would go past the 4 MiB by itself, and a pack that counts in a hundred lines of a tick
would tell every player of each. Whatever else is told in between (an objective that is hidden, a team) stands where it was said: no score is
written ahead of it.

**How long it is held.** Every dimension that counts or tells something waits for whoever holds it. So a line looks each holder up once and not
once for each pair (`operation`), who wants all the scores of an objective stops at the last (`Kept::scores`), the file is written with the
overworld's state alone, and **what a loop walks is taken before the loop**: `for (x : Scoreboard::Held(b).tracked())` holds the mutex to the
loop's end, since C++23. What is left are tens of milliseconds where a hundred thousand names have a score: a newcomer, `players set *`, the file.

**The order of lines.** A line is done when it is answered, whichever dimensions it is about (`command-execution.md`): one about the scores of
somebody who is elsewhere, and the one behind it, are done in the order they were typed, and nobody that is named dies between the
naming and the writing. One about the scores of players needs nobody to stand still for it, if its selector asks only what the list of who is
online says (`roster_says`: name, game mode, type, `scores`).

**Several changes of one score** are one packet to who has heard none of them: a `set_score` behind which another of the same score is
written is marked dead, and passed over. Vanilla sends each. A client that shows a score shows the last either way; who counts packets sees
fewer here (what a loop counted, a line that writes one score several times, what another dimension wrote in one loop). Nothing else is
ever left out or moved.

**Orders** that a client or a line sees are vanilla's: `NameTable` is fastutil's hash map place for place - objectives and holders at a load of
a half, teams at three quarters -, a team's members a `HashSet`. Its `down()` is what a list is made of (`objectives list`, what a newcomer is
told), its `up()` a stream (`*`, the file). One list has no order in vanilla either: the scores of one holder (`players list <who>`), whose map
goes by the objects' identities.

**Whom an argument means** (`score_holders.hpp`): a score holder is any name, so an argument of it is only read - one game runs the line, whomever it
names wherever they are, as with `/bossbar`. `score_holders()` is the one way to ask - with what each is called, as an answer shows it; where nobody
reads an answer `Game::Run::score_names` has the names alone, as `/execute store score` and `if score` take them. A new argument that is a selector which
is only read gets a line in `selectors_of` (`server/commands/kept_lines.cpp`).

**A pack's lines** - `players set | add | remove | get | reset | operation` of a line whose source is silent - are carried out by
`server/commands/quick.cpp`, not by `scoreboard.cpp`: the same, less every text. **Whoever changes what one of them does changes both.**

**A score in a text** (`text::resolve`, `Scores::resolve`; whom a selector names and what somebody's data shows are filled in with it:
`commands.md`, "In a text"): what stands in its place is put there where vanilla resolves a component - a command's
argument (`Scores::resolved`: `/tellraw` for each who reads it, `/bossbar`, `/scoreboard`), a book that is opened or laid on a lectern, a sign with
`allow_op_features` that is written in a level. Anywhere else it stays as it was written, and a client shows nothing. Whoever ports a command with a
component calls `Scores::resolved` instead of taking the argument's tag. `"*"` is whoever the source is - who typed the line, who opens the book -,
and in `/tellraw` alone each who reads it; a console, a command block and a sign are nobody. A selector is looked for only where the source may use
one: a page with one stays as it was written when who opens the book is no operator, and nobody has the entities searched by reading.

**On disk**: `<level-name>/scoreboard.bin`, a version of its own, everything by its name (`scoreboard_file.cpp` has the layout). The hub writes it
where it writes `world.json`, if anything changed; a game writes what it has counted before it hands over its last state. One that cannot be
read is an empty scoreboard, and the log says so; it is moved aside (`scoreboard.bin.unreadable`), and nothing is written over it.
A vanilla world's (`data/minecraft/scoreboard.dat`) is taken over with the world: what of it
cannot be read is left out, where vanilla would begin with none.

## Teams

What a team is lies in the scoreboard; what follows from being of one is `src/server/records/teams.cpp`, `/team` is
`src/server/commands/team.cpp`.

- **Whose team somebody is of is asked by row**: `Game::team_of(row)` (`Entity.getTeam`, of what is tame its owner's where it has none of its own,
  in whichever dimension that one is), a number of `teams_.view->teams` that holds until the next `follow_teams`: nobody keeps one, nor a `team_at`,
  over anything that may write (a death does: a cube's parts join its team). What is kept is the name. Behind it lies a number by slot
  (`entity::Teams`, `ents_.teams`): `Store::create`, `set_uuid` and `destroy` keep it for whoever is no player, `seat_player` for who is.
- **Which question**: `same_team` is `isAlliedTo(team)` and is asked where vanilla compares teams; `allied` is `isAlliedTo(entity)` and has all of it -
  the team, whose somebody is, an illager's friends, a class's hook `ally`; `sides_with` is what an `ally` hook calls for `super`. Damage is
  `teams_spare(row, other)`, which is `!doTeamsAllowDamage`, and between players `can_harm_player`, which has the game rule `pvp` too - of whoever
  is behind the hit (`DamageSource::cause`): who shot, who lit the TNT (`tnt_owner`), whose thorns. A new way to hurt somebody asks what its class
  asks, and most ask nothing (a skeleton's arrow hurts a skeleton of its team).
- **Who may push whom** is `pushables_by`, of a box: `EntitySelector.pushableBy` (the push of living things has it in `push_entities`). `pushables_in` is without teams, and right for what
  vanilla looks for with `isPushable` alone (a wall to a boat, one cart beside another).
- **Two flags stand in front of all that** (`teams_hold_`, `teams_spare_`: some team has a collision rule, some spares its own) and `ents_.teams.none()`: a
  server with no teams, or with teams for their colours alone, pays a test a push and a test a hit.
- **Whoever writes of a team calls `Teams::written`** when it has let go of the scoreboard: this game goes by what was written, and its players are
  told before anything else is said - the answer to `/team join` names somebody by the team they have joined. The other games find it with their next
  loop, and ahead of whatever is said to a team there (`Teams::hear`): in one tick somebody may have been joined and spoken to.
- **A name**: `display_name(row)` is `getDisplayName`, as the team shows it, and what every message takes; `entity_name(row)` is `getName`, for what
  vanilla asks `getName` or `getPlainTextName` for (a selector's `name=`, a log line, who a cart with a command block is). Of a player who is elsewhere
  `player_display_name(name, uuid)`. What goes before a name and behind it is in every line that names a member, so no text of a team is more than
  `kMostTeamText` bytes: `/team` refuses it, and one that came by a file is not shown.
- **Said to a team, or to all but one**: `Teams::tell_death`, `Teams::message` - this game's players there and then, the others' by `tell_team` (a `Tell` whose
  audience goes by a team: `TeamTell`, the name, what is said). Who is of it the game that hears it decides.
- **Who is made of somebody** is of their team by `Teams::hand_on` (`ConversionType.convertCommon`: the old one is of it no more), behind `convert_common`;
  who is called by somebody by `Teams::join`.
- **Who is gone for good is of no team, and has no score**: `Scores::gone(g, row)`, which is `Scoreboard.entityRemoved`, and is asked by
  `remove_entity` behind what the class does of it, and by `remove_item`, `_orb`, `_shot`, `_cloud`, `_item_spawner`. Who leaves with its chunk, with its
  player (a pearl) or for another dimension stays what it is: `remove_entity(slot, true)`, `remove_shot(slot, true)`. A TNT and an end crystal are
  gone before they explode, so their team spares nobody; a creeper and a wither explode first.
- **Nothing here asks what only a client does**: whose name is over a head (`nametagVisibility`), who is seen though invisible, the colour of what glows, the
  names in the tab list, and that a player's own client does not push. The packets say it, and they are the scoreboard's.

Its scenarios are `tests/integration/scenarios/teams.py`, its steps against vanilla `tools/vanilla/record_steps/teams.py` (`compare.py records_probe -k team`).

## What items and menus say

- **A use on a block is counted in one place**, `Game::on_use_item_on`: `ItemStack.useOn` counts `ITEM_USED` of whatever succeeded, a CONSUME too,
  and then says `ITEM_USED_ON_BLOCK`. An item's own `use..._on` counts nothing. **A use on no block is counted by each item** (`Item.use` of its
  class), in its order among sound, wear and consume - an item that is entered anew has to say it itself.
- **A click that the block took** is told of as `ITEM_USED_ON_BLOCK` where its `useItemOn` took it and as `DEFAULT_BLOCK_USE` where its
  `useWithoutItem` did. A class that has only the first is in `only_takes_items` (`block_actions.cpp`); one that has both returns
  `of_item(Used::...)` from the branch that is its `useItemOn`; the rest need nothing. The statistic of such a click is the block's.
- **Menus say it by effects**: `Effect::kCrafted`, `kPotionTaken` and `kTraded` come out of `Menu::taken_out` - vanilla's `onTake`, whole: what is
  counted, then `on_take`, which uses up what it was made of - and are said in `Game::apply_effects` once the click is done. It is handed what
  vanilla's is, which behind a shift-click is what is *left* of the stack: so
  `crafted: air` by nought is a statistic a client is told of, and is passed on.
- `removeCount` counts what was asked for, not what came: a result is taken whole by the right button and counted by half. Anvil, grindstone,
  loom and cartography table count nothing.
- `Game::wear` says `ITEM_DURABILITY_CHANGED` with the number before it is held to what the stack can take, and `wear_to` counts
  `ITEM_BROKEN` (`item_broke`). Whoever wears a stack by another way says the trigger itself: a trident that is let go of or lies in no hand, a
  crossbow's shot.
- `unpack_loot` has two players: `by`, whose the maps are, and `finder`, whom vanilla hands to `unpackLootTable` - nobody for a hopper, a block
  that breaks, a creative player's shulker box. It is said of who asks first and in that tick, though a chest that waits for a map is
  filled later.
- **What a click hands on is the stack it began with** (`ANY_BLOCK_USE`): who puts another stack into the hand that was used sets
  `put_out_of_hand_` to what has become of that one (`filled_result` does).
- An eye of ender that waits for the strongholds to be found (the first seconds of a world) is counted when it flies, not when it is used.

Compared by `records_probe -k items_used`, `items_worn`, `items_made`, `items_thrown`, `items_told`.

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
  - water, a gateway of the end - is one of the two. Vanilla names every block that is no air: where a data pack asks for one that does nothing - a
  flower - its listeners have every block named (`Game::enters_any_block_`, `phys::World::names_all`). String is named by its cell and not by its shape
  (`TripWireBlock.getEntityInsideCollisionShape`), so of who is over it as well: a criterion on string would want that asked first. Who
  is dying is in no block and slides down none (`isAlive`, in `checkInsideBlocks`).
- **Nearly everybody listens for a block for good**: the gateway's advancement is few people's. So what `enter_block` does with a state no
  criterion names has to be a lookup, for who swims says "water" twenty times a second.
- **Who sneaks by**: a sensor or a warden within its reach that would have heard the same of who does not sneak, and has nothing on its way to
  it yet. A shrieker does not listen to what one can sneak past. One call an event, however many there are.
- A trial spawner's `resetStatistics` is its own count of mobs, and no statistic. A respawn anchor, an end portal's frame, a conduit, an
  enchanting table and the click on a crafter say nothing in vanilla either.

Compared by `records_probe -k blocks`.

## What mobs, their keepers and their traders say

Shared places first; a class says it itself where vanilla's class does.

| What | Where |
|---|---|
| `animals_bred`, `bred_animals` | `Game::breed` (`Animal.finalizeSpawnChildFromBreeding`: a goal's, a brain's, the fox's own) and the turtle's `bred`. Whose it is: `Game::who_bred` |
| `tame_animal` | `Game::tame_by` (`TamableAnimal.tame`), `Game::tame_horse` (`AbstractHorse.tameWithName`) |
| `player_interacted_with_entity` | `Game::on_interact`, and nowhere else: behind the entity's answer, before the arm swings |
| `thrown_item_picked_up_by_entity` | `Game::item_picked_up` (`LivingEntity.onItemPickup`), which every `pickUpItem` calls |
| `player_sheared_equipment` | `Game::shear_equipment`; the sulfur cube's own shears |
| `filled_bucket`, of somebody in it | `Game::take_into_bucket` |
| `talked_to_villager` | the villager's and the wandering trader's `interact`, for the main hand, in the click itself - though its screen may have to wait for a map (`Game::offers_ready`: `talks`) |
| `villager_trade` | `Game::merchant_traded` (`AbstractVillager.notifyTrade`): once an offer that was sold, so several times a shift-click |
| `raid_trigger`, `voluntary_exile` (no advancement asks for that trigger: the one of its name is a captain's death, `player_killed_entity`); `raid_win`, `hero_of_the_village` | `Game::absorb_raid_omen`; `Game::win_raid` |
| `cured_zombie_villager` | `ZombieVillagers::finish` |
| `allay_drop_item_on_block` | the allay's `throw_one` |
| `fishing_rod_hooked`, `fish_caught` | `Game::draw_in_hook` |

- **A stack that `Inventory.add` has taken is empty.** Vanilla goes on with the very stack it gave away: of a fish that a creative player
  takes up `filled_bucket` hears of nothing, so in creative mode there is no `tactical_fishing`. That is kept (`take_into_bucket`).
- **What nobody can see**: no advancement of the jar's asks for the shears of a sulfur cube, for a cube in a bucket, or for what a fox, a
  dolphin, a panda, an allay, a villager or a raider picks up. Those calls are read from the jar, and no client can tell whether they are
  right: no scenario and no probe asks for them.
- Boats and carts count nothing of their own: how far one rides is the player's (`checkRidingStatistics`), what a cart with a chest
  holds is `player_generates_container_loot`. The entity `interaction` answers no hand and no blow here, so what it says of one
  (`player_hurt_entity`) is not said.

Compared by `records_probe -k keepers`.

## What a body, a fight and a death say

What `ServerPlayer`, `Player` and `LivingEntity` say of a player's body, where it is said here:

- **A hit** (`entities/damage.cpp`): `after_magic` and `actually_hurt` count what resistance and golden hearts took and what got through, each
  in tenths (`server::tenths`: `Math.round(x * 10.0F)`), of a player its own and of anything else its attacker's; `tell_of_hit` is the end of
  `LivingEntity.hurtServer`, which every hit reaches that its cooldown let through - kept off whole or not, the end of its victim or not. What
  an attack by hand dealt is another count (`damage_stats_and_hearts`: `Player.attack` and `stabAttack` alone): a `/damage`, an arrow and
  thorns are in none of it.
- **A death has two players behind it that need not be one.** Whoever is *credited* with it (`Tracks::kill_credit`: `getKillCredit`) has its
  `mob_kills` / `player_kills` and `PLAYER_KILLED_ENTITY` by `Tracks::award_kill_score`, from `Game::die` and from `player_dies`; whoever *dealt the
  last blow* has `killed` by `Game::killed_entity`, which no player's death comes to. A mob whose class ends some other way than by `Game::die` is
  credited to nobody: give it that one.
- **Who is credited may be dying**: `kill_credit` asks for nobody's health, and is not `last_hurt_by_mob`, which answers a goal. The wither's rose is
  by the same one.
- **Whoever lit a TNT** (`tnt_owner`: `PrimedTnt.owner`) is behind its blast and behind the TNT that sets off; `prime_tnt` is told who.
- **How far a player has gone** is asked of the places in `Player::deeds` (`records/deeds.hpp`), and those are `Game::Tracks`' alone
  (`records/tracks.hpp`). `Tracks::tick` is what of `ServerPlayer.tick` looks at them. Whatever is added there must do nothing to a player
  who stands: it runs for everybody in every tick.
- **A player's fall ends by one function**: `Tracks::reset_fall_distance(g, row)`, never `body.fall_distance = 0` - `ServerPlayer.resetFallDistance`
  asks how far that one was (`FALL_FROM_HEIGHT`), of whoever is alive. The physics cannot call it, so it says so: `phys::Body::fall_over`, which
  `Tracks::moved` takes behind every call that moves a player's body. A new `resetFallDistance` in `src/phys` that a player can come to is
  `end_fall(b)`. A landing is no such: the fall is over behind `Block.fallOn`, and whoever that killed has none to tell of - so whoever takes
  `Body::landed` ends it.
- **An effect's source** is the third argument of `add_effect`: `EFFECTS_CHANGED` has it. What goes together is one change (`remove_all_effects`).
- `entered_nether_pos`, `last_explosion_impact_pos` and `current_explosion_impact_pos` with its grace are in the player's file, behind the three
  runs of version 18. The rest of `Deeds` vanilla keeps nowhere either.

Tried by `tests/integration/scenarios/sites_body.py`, against vanilla by `record_steps/sites_body.py` (parts `hits`, `deaths`, `changes`, `ways`).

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

(Entered by whoever leaves it out, with why. What only comes a loop later is the list of `dimensions.md`.)

- **Whoever has gone to another dimension meanwhile.** Vanilla finds the owner of what flies, whoever hurt a mob last, who fed an animal and who
  threw an item in every dimension (`EntityReference.getEntity`: `Level.getEntityInAnyDimension`; `Animal.getLoveCause`; `ItemEntity.getOwner`;
  `getKillCredit`), and counts what comes of it theirs. Here a player of another dimension is no row, and it is nobody's:
  - a target or a bell that an arrow hits once its shooter has gone through a portal gives neither `target_hit`, `bell_ring` nor "Bullseye", and a
    pearl that flies into a gateway then is nobody's step into it;
  - a kill, and so a mob that dies beside a catalyst, is credited to nobody. (The scoreboard keeps a player by its name, so its kill criteria are
    counted for one who is elsewhere: `Scores::kill_from_afar`.) A bolt's caller is nobody either;
  - an animal is bred by nobody - not by the other parent's keeper either -, and an item that a mob or a player takes up was thrown by nobody.
- **Who is between two dimensions** is counted no tick of `play_time` and the like for that loop, for it has none. Is it there as the server stops, it has not left:
  its file is the one it was sent off with, and `leave_game` in it is one less than vanilla's.
- **Of who is gone** a data pack may ask more than there is left of it: who fell to an arrow or was struck by a bolt that its trident called is asked about as it
  is while it lies there, what blew somebody up or called the blast as long as it is there, and by its type alone behind that; the zombie that is a villager now by its type alone. In vanilla
  each is the object it was.
- **A structure** that neither says what spawns in it nor is asked for by an advancement of the jar's (`worldgen::keeps_spawn_boxes`): a chunk does not keep where its
  pieces are, so nobody is ever in it, and the log says so of each advancement that asks. So it is of a data pack's own structures too: what its advancements name is not added to what chunks keep, as what a variant's `spawn_conditions` name is (`worldgen::structures_asked`).
- **Of a potion that somebody takes out of a brewing stand** `brewed_potion` is told which it is, not what effects a stack was given besides.
- **Players of a vanilla world** are not imported, nor their `stats/<uuid>.json`, `advancements/<uuid>.json` and recipe book.
- **The scoreboard**: a text in an item modifier that is resolved for an entity (`set_name` with
  `entity: this`) is refused as before, and so are a modifier's number `score` (`ScoreboardValue`) and condition `entity_scores`
  (`EntityHasScoreCondition`), which ask it (`items/item_modifier.cpp`). A selector in a sign or a book finds the entities of the dimension it is
  in, and players anywhere where the list of who is online says all it asks of them (`Game::name_listed`): only a command asks the other games. The page of a book that a resolved score makes too long is
  measured by its bytes, not by the letters of its JSON.
- **A spectator among the bystanders of a bolt** (`LIGHTNING_STRIKE`): `Level.getEntities` with a predicate of its own has them, `Game::entities_in`
  has not. No advancement of the jar asks for a player there.
