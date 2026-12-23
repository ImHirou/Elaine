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

Compared by `records_probe -k items_used`, `items_worn`, `items_made`, `items_thrown`, `items_told`.

## Whose it is

`Records` is the player's: no life ends it (`restoreFrom` takes the same `ServerPlayer`'s counters), no dimension keeps it (it moves with the
`Player` in a `Crossing`; what the file that travels beside it says of it is not read). It holds **no stack, no row, no handle and no tick of
a game** - whatever is a number of one of those is what a traveller may not carry (`dimensions.md`, "What crosses").

On disk it is three runs of bytes near the end of the player's file (version 18; behind them stand the places of `Deeds`), each written and read by its own class and begun with a
version of its own: one that cannot be read begins anew, and says so in the log, and takes nothing else with it. Ids in them are this data
version's, as everywhere in that file.

## The numbers

An advancement's number is its place among all: those with a `display` first, by id, then the rest (1740 recipes' advancements, which no
client is ever told of). A criterion's: the criteria of all advancements in that order, each advancement's in the order of its file - so an
advancement's criteria are a range, and what must be kept only of what a client sees (when a criterion was met) is kept below one bound. A
recipe's: its place among all ids of `data/minecraft/recipe`, sorted.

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

**Three are said by the server itself**, and by nobody else. `TICK` behind a player's menu (`Game::sync_menus`); `LOCATION` with every twentieth of its ticks
(`Game::tick_players`), and of where its own travel has just taken it (`phys::OwnWay::at`), for it is put back behind that: who hangs in the air is found up to
four blocks further down, so a test of a place has its client fly; and **`INVENTORY_CHANGED` by the menu that finds it**: every look at a menu begins with `Criteria::look`, which finds
each slot of the player's own inventory whose stack is another than when it was last looked at (`menus.md`). Whoever changes what a player has marks
its menu (`touch_inventory`), as for its client's sake - and also where the client knows already, as of what it threw away itself.
No tick asks any of the three of who is out of the level (`flag::kGone`: on its way to another dimension, or its death is over): a level ticks who is in it, and
nobody else (`ServerPlayer.tick`, `Entity.commonTick`), so that waits for the arrival, or the respawn. (What a command gives it is looked at there and then: `tell_menu`.)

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
| `raid_trigger`, `voluntary_exile`; `raid_win`, `hero_of_the_village` | `Game::absorb_raid_omen`; `Game::win_raid` |
| `cured_zombie_villager` | `ZombieVillagers::finish` |
| `allay_drop_item_on_block` | the allay's `throw_one` |
| `fishing_rod_hooked`, `fish_caught` | `Game::draw_in_hook` |

- **What is no longer there is nobody**: the zombie that is a villager now, the fish that is in the bucket. Vanilla hands over the object
  it has let go of; no advancement of the jar's asks for one of these.
- **A stack that `Inventory.add` has taken is empty.** Vanilla goes on with the very stack it gave away: of a fish that a creative player
  takes up `filled_bucket` hears of nothing, so in creative mode there is no `tactical_fishing`. That is kept (`take_into_bucket`).
- **What nobody can see**: no advancement of the jar's asks for the shears of a sulfur cube, for a cube in a bucket, or for what a fox, a
  dolphin, a panda, an allay, a villager or a raider picks up. Those calls are read from the jar, and no client can tell whether they are
  right: no scenario and no probe asks for them.
- **What was used may be air**: the sulfur cube counts `ITEM_USED` of the stack behind its use, which of the last fire charge is
  `used/minecraft:air`. That is kept too.
- Boats and carts count nothing of their own: how far one rides is the player's (`checkRidingStatistics`), what a cart with a chest
  holds is `player_generates_container_loot`. The entity `interaction` answers no hand and no blow here, so what it says of one
  (`player_hurt_entity`) is not said.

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
- **What is gone and vanilla still holds** goes by its type: a wind charge that threw somebody (`Deeds::thrown_by`), whom an arrow killed
  (`Pierced::killed`), whom a bolt struck.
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

## The recipe book

**Two numbers.** A recipe is `RecipeNumber`, its place among all ids (above): what is known, kept on disk, given and awarded goes by it. What a
client calls it by is a **display**'s number, and only the packets have those: a recipe may be shown in several ways (`map_cloning` in eight), a
special one (`CustomRecipe`, and what is brewed) in none. They are numbered as `RecipeManager.unpackRecipeInfo` does, recipe by recipe in the order
of the ids, and so are the groups. `tools/mcgen/gen_recipe_book.py` writes each display out as the bytes of its `RecipeDisplayEntry`, from the
classes it holds to a digest (`PORTED`: a version that changes one of them stops the generator); nothing is encoded at run time. Only
`recipe_book.cpp` reads that table.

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
- On disk (`RecipeBook::save`, version 1): the settings, how many recipes there are - another number is another data version, whose bits mean
  other recipes: begun anew - and two bits a recipe. Nobody who knows nothing has any bytes there.

Compared by `compare.py records_probe -k recipe` (and `-k knowledge_book`, `-k limited_crafting`): `recipe_table` holds every display to the real server's,
field by field.

**Where this differs from vanilla.** A recipe of another kind than the menu's - no client's book shows one there -: nothing is done. Vanilla lays none
either: with enough for it it throws (`recipeMatches` casts it to what it is not), and only where there is not enough it clears the grid and sends the ghost.

`limited_crafting` is told where vanilla tells it, when it changes and at the join, and at no crossing: a client forgets it with every `respawn`
(`ClientPacketListener.handleRespawn`), on either server, and nothing in it reads it.

## What is left out

- **Whoever fed an animal and is in another dimension when it is bred**: in vanilla the statistic and the criterion are that player's all the
  same (`Animal.getLoveCause` looks in every dimension). Here they are nobody's - not the other parent's keeper's either. So with an
  item that a mob takes up whose thrower has gone to another dimension (`ItemEntity.getOwner`).

(Entered by whoever leaves it out, with why.)

- The statistics of a vanilla world's players (`stats/<uuid>.json`) are not imported: its players are not.
- Who is between two dimensions as the server stops has not left: its file is the one it was sent off with, and `leave_game` in it is one less
  than vanilla's.
- **Whoever has gone to another dimension meanwhile**: vanilla finds the owner of what flies and whoever hurt a mob last in every dimension
  (`EntityReference.getEntity`: `Level.getEntityInAnyDimension`), and counts it theirs. Here they are nobody's: a target or a bell that an
  arrow hits once its shooter has gone through a portal gives neither `target_hit`, `bell_ring` nor "Bullseye", a pearl that flies into a
  gateway then is nobody's step into it, and a mob that dies beside a catalyst nobody's kill.
- **A kill of somebody who has gone to another dimension since**: `getKillCredit` finds a player in whichever level it is, and counts it there.
  Here it is nobody, and so is a bolt's caller, an arrow's shooter and whoever threw an item: a player of another dimension is no row.
- **A spectator among the bystanders of a bolt** (`LIGHTNING_STRIKE`): `Level.getEntities` with a predicate of its own has them, `Game::entities_in`
  has not. No advancement of the jar asks for a player there.
