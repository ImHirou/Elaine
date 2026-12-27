# A mob's Brain

What a mob thinks with whose class makes a `Brain`: the engine and its tables, what a brain remembers and sees, a long
jump, how the next of these mobs is entered, and what has to be known to compare one with vanilla. `mob-ai.md` holds
here too - the tick, mind and body, a class's own code, the probe: such a mob has a mind like any other, the same
navigation, controls and body, with no goal rows and a brain behind it.

21 entity types make one, and all are entered. A class without a `makeBrain` of its own has that of the nearest above
it and is entered nowhere again: a camel husk's is the camel's.

## Where things are

| Where | What |
|---|---|
| `src/ai/brain.hpp` | the engine, pure: `Brain.tick` over generated rows - memories and their times, sensors' turns, a behaviour's status and time, a gate's draw, activities |
| `src/ai/long_jump.hpp` | the arithmetic of a long jump (`LongJumpUtil`), and which block of a box about a mob it tries next |
| `src/server/mobs/brains.cpp` | the game's side: a brain made and ended with its mind, the engine's host, the sensors, position trackers, what `brains` tells an operator, what a brain saves |
| `src/server/mobs/behaviors.hpp`, `behaviors_*.cpp` | a kind of behaviour as plain functions, by family: `core` (what moves and turns a mob, an animal's, and the table of every kind), `fight`, `away` (what a memory drives a mob from, what makes it passive, what makes it forget), `jump` (a long jump), `water` (what lives where land meets water), `shared` ("What brains share": doors, wanted items, meeting somebody, places it keeps to, the time of day) |
| `src/server/mobs/mob_<name>.cpp` | what is one class's: its step behind its brain's tick, its states, the inner classes of its `Ai`, a sensor that is its alone |
| `tools/mcgen/gen_brains.py` | a brain as tables, each entry held to the bytecode -> `mobs.hpp`: `MEMORIES`, `SENSORS`, `BEHAVIORS` (a kind), `BRAINS` (a mob class's activities, their rows in the order `Brain.tick` walks them) |

## The engine and its tables

- **The engine is `src/ai/brain.hpp`**, pure, a port of `Brain`, `Behavior`, `OneShot`, `GateBehavior`,
  `ShufflingList` and `DoNothing` (`gen_brains.PORTED` holds each to its digest). `ai::brain_tick` is `Brain.tick`:
  memories that have run out are forgotten, the sensors whose turn it is look, every behaviour of an active
  activity that does not run tries to start, every one that runs ticks or stops. The game is its host
  (`BrainHost`, brains.cpp): what a kind's functions are, the draws, the time. Then the class picks its activity
  (`<Mob>Ai.updateActivity`: `ai::set_active_to_first_valid` over the generated list, `update`, of seven at the most:
  `gen_brains.MOST_UPDATES`) and does what is its own (its hook `step`; of the first that were entered `Game::armadillo_step` and its like).
  A brain begins at IDLE, or at what its entry's `default` says ("fight": a breeze).
  Where nothing of that list may be active it stays at what it was: a frog whose leap ends in water is at LONG_JUMP
  until `LongJumpMidJump` is over.
- **The order is a table**: behaviours by priority (a `TreeMap`), within a priority by activity in a `HashMap`'s
  order (`Activity.hashCode` is its name's: `kActivityBucket`; of two in one bucket the one that was added last is first, for
  `computeIfAbsent` puts it ahead: a villager's rest before its core), within an activity as they were added.
  `gen_brains.py` flattens that into one list of rows a brain (`kBehaviorRows`); a row runs when its activity's
  bit is set. Beside its rows an activity may say `requires`, `erases` (what is forgotten as another takes its place: an axolotl's
  PLAY_DEAD) and `before` (the lines in front of the one that makes it). Nothing of a brain is worked out at run time - which memory types it registers neither.
- **A behaviour is a row and a kind.** The row (`gen_brains.BRAINS`) is the expression that makes it, as the
  bytecode has it - `generate` compares the line of every activity - and what the port reads of it. The kind
  (`BEHAVIORS`, `kBehavior*`) is its class, by shape: `behavior` (a class of `Behavior`: `can_start`, `start`,
  `can_still_use`, `tick`, `stop` in `kBehaviorOps`, a duration drawn between its two bounds, an end tick), `oneshot`
  (`BehaviorBuilder.create`: its memory conditions as rows of `kConditions`, then one `trigger` - started and stopped
  in a tick), `nothing` (`DoNothing`), `gate` (its children are the rows behind it: of a `RunOne` drawn as
  `ShufflingList` draws - a float a child, kept sorted -, of a `GateBehavior` made in full, `gen_brains.gate`, in their
  order, each of them tried or up to the first that starts (`run_one`), and `erases` is what it forgets as it stops),
  `triggers` (`TriggerGate`) and `sequence` (`BehaviorBuilder.sequence`): one-shots over one-shots, which are the rows behind
  them - asked to trigger, none of them ever runs. A `TriggerGate` registers no memory of its children's, a sequence only
  its second's: a type nothing else of the brain names is not there for them, as in vanilla.
- **How much a brain may have**: 256 rows (`ai::RowSet`), 64 memory types of its own (a word says which are present), sixteen
  children a gate.
- **What a row says**, beside its numbers (`f`, `n`, `type`):
  - `pre`: what `BehaviorBuilder.triggerIf` asks first (`PREDICATES`: is it grown, young, does it not refuse to move,
    does it stand on the ground, is it in water), answered in `BrainHost::pre`. A `triggerIf` of no behaviour is a kind
    too (`TriggerIf`): in a `RunOne`, a turn on which nothing else starts;
  - `memory`: the memory type its kind is made with, which the kind's `requires` calls `OWN`;
  - `finder`, `forgets`: whom a `StartAttacking` takes and what an `EraseMemoryIf` asks - a word of the port for the
    method it names (`FINDERS`, `FORGETS`);
  - `duration`: the two bounds, of a class whose constructor is given them (`new Digging(160, 180)`; the kind's is
    `args`). A row that a method of the `Ai` class makes (`createIdleMovementBehaviors()`) is `of_method(name, row)`:
    the call is held to the activity's line, the row to what the method returns (`made_first`: the lines it has before that).
- **An inner class that does something before `super.start`** (`CamelAi$CamelPanic`, the anonymous `SnifferAi$1`) is a
  kind of its own, with the functions of the class it extends and the digests of both. An operator is told a class's
  simple name, and of an anonymous one none. **A shared behaviour that its class hands something** is a kind of its family's over the
  shared functions: a warden's `StopAttackingIfTargetInvalid`, which tells it whom it let be (`WardenLetsBe`); an axolotl's, which are told
  how fast by where it is ("isInWater() ? 0.5f : 0.15f": the shared function is handed a copy of the row in which `f[0]` is what it is
  now, `by_water`).
- **What a behaviour keeps on the heap** (a map of the places tried, the offers shown) is given back in `BehaviorOps::end(state)`, the last of its
  fields: it is called of every row of a brain that is gone or made anew, begun or not.
- **What a behaviour keeps** between its ticks, and a one-shot between its turns, is in the brain's bytes, its size in the
  row (`MoveToTargetState`, `BallUpState`, `FindLandState`: when it may look again). What a `stop` asks with `timedOut` it
  reads off the `ai::RunState` that lies before its state.
- **The steps of a brain to the engine are two behaviours**: `MoveToTargetSink` (the `WALK_TARGET` memory to the
  navigation, `ai::nav_create_path` / `nav_move_to`) and `LookAtTargetSink` (the look control). A behaviour sets
  memories; it does not steer.
- **Draws** come from the game's one generator, in the form and the place vanilla has them (a gate's shuffle, a
  duration, a sensor's first delay): what a draw decides is not the same number as on a vanilla server, and is
  compared as "did it happen".
- **Where it is kept**: the `ai::Brain` record lies in the mind's bytes, behind what its classes keep
  (`own_offset(classes)`) and before the goal rows' states (there are none); `Mind::bits & kHasBrain` says so.
  `Game::make_brain` / `end_brain` with the mind. A mob with a brain asks it where a goal mob asks its goals:
  `target_of` (`Mob.getTargetFromBrain`: `ATTACK_TARGET`), `panicking` (`IS_PANICKING`), the ambient sound.
- **Goals beside a Brain**: a tadpole has a fish's three. The selectors have their turn first, then the Brain, as in vanilla. **A Brain for
  a part of its mob's life** (a happy ghast's, while it is young): the hook `brain_ticks` says whether it has a tick, `Game::still_brain` is
  stopAll and clearMemories, and the goals come and go by `Game::register_goals`, `remove_goals`.

## What it remembers

- **Memories** are slots by a dense index a brain (at most 64: a word says which are present), a value and a time to
  live that counts down (`Long.MAX_VALUE` for one that stays - and for one that is absent, which is why "more than 75
  ticks left" holds of a memory that is not there). The value is of the kind its type has (`gen_brains.MEMORIES`,
  `VALUE_KINDS`): a flag, a number, a time, an entity's handle, a position tracker, a walk target, a damage source, the
  path's presence, a list of entities, a block (`pos`), a place (`place`: a `Vec3`), a list of blocks each in its
  dimension (`places`), nothing at all (`unit`: that it is there is all it says), and a few entities by their UUIDs
  (`uuids`, kept as handles in the memory itself: `ai::HandleList`, five of them), one place in its dimension (`global`: a
  `GlobalPos` as an `ai::Place`), somebody by their UUID (`uuid`: `ai::Named`, found by `Behaviors::named` and
  `living_named` - they may be elsewhere, and come back). **Every type of `MemoryModuleType` is entered**: nobody adds one. A
  `Set<GlobalPos>` is `places` too: written with `ai::add_place`, which holds nothing twice, and `ai::remove_place`; it stays a
  memory when nothing is left in it, as vanilla's does, which nobody sets again. What a list needs of the heap is its
  slot's, taken once and given back with the brain (`ai::free_lists`).
- **An entity that is gone.** A handle that no longer resolves reads as vanilla's dead entity does to the behaviour that
  asks. Where its *place* is asked for also then (`AVOID_TARGET`, `NEAREST_VISIBLE_ADULT_PIGLIN`) the memory is an
  `ai::Remembered`: the handle, where every memory of an entity has it, and where that was when it was last asked for
  (`Behaviors::remember`, `refresh`) - vanilla's memory is the object, which has a place for as long as it is held. The
  row that walks from one refreshes it every tick it is asked, also while the mob is let walk, so somebody who goes is
  remembered where they went.
- **A list of places** is as long as whoever writes it makes it. A sniffer's holds `ai::kPlacesMost`, twenty-one: what
  `Sniffer.storeExploredPosition` leaves (`ai::remember_place`, the new one first). Vanilla's codec has no bound; of a tag's
  list the first that can be read and name a dimension there is are taken, twenty-one of a sniffer's and `ai::kPlacesOfTag` of
  any other. It is set with `ai::set_places` and read with `ai::places_of`.
- **What a brain saves** (`Brain.Packed`: the memories that have a codec - `kSavedMemories`) is the `Brain` compound
  of its mob's tag: `write_brain_tag` / `read_brain_tag` / `load_brain`, in the three places a class's own keys
  are written and read. A type without a codec is in no tag, neither written nor read, and is not set by one.
- **What a brain begins with** (`<Mob>Ai.initMemories`) is `finalizeSpawn`'s: a mob a command makes with a tag has none
  of it. An egg's mob has it, with what the egg's tag says of a memory put over that one: `initMemories` is written
  without asking what is there. A frog with no `long_jump_cooling_down` is asked for a leap in its second tick, does not
  stand yet, and waits half a wait ("What a step or a scenario has to know").

## What it sees

- **Sensors** (`SENSORS`, `Behaviors::sense`) have a rate (20 ticks unless the class says another) and a first delay
  drawn below it; the range their `TargetingConditions` look to is one for every mob in the game - the `FOLLOW_RANGE`
  of whichever mob's sensor looked last (`Game::sensor_range_`), as vanilla's static conditions are.
- **A sensor that looks for a block** asks the palettes of the sections it reaches into first, as
  `LevelChunkSection.maybeHas` does (`Behaviors::nearest_repellent`, a hoglin's and a piglin's, each with what repels it: eight sections at the most), walks the cells in the
  order of `BlockPos.withinBoxByManhattanDistance`, and takes a chunk that is not loaded for one that holds none.
- **What a sensor finds that no behaviour asks for and no tag keeps** is looked for only while an operator is told of
  brains (`NEAREST_VISIBLE_WANTED_ITEM` of a goat: `Behaviors::sense_items`). The generator sees whether a row of the brain
  asks for it (`mobs::Brain::seeks_items`); a class whose own code alone does says `"seeks_items": True` in its entry.
- A sensor whose `SensorType` field is of a class above its own names that one (`typed`: a happy ghast's `AdultSensorAnyType`).
- **A sensor has no state of its own.** The one that needs some (`NearestBedSensor`) has it in the state of the first row of the behaviour it
  serves (`JumpOnBedState::sensor`). And a list of entities has another `stamp` each time it is made (`commit_list`): who has been through all
  of one need not go through it again.
- **What one mob does to another's brain** (`HoglinAi.broadcastAttackTarget`, `broadcastRetreat`) goes through
  `Behaviors::brain_at(g, row, brain, def)`, over the list its own sensor left: no search. (A piglin's by `told(g, row, mind)`, a tick of
  the other one.)

## What an operator is told

`brains` (`DebugBrainDump`, `Game::brain_dump`, the layout `cb::DebugBrain`): the name a debug screen gives an entity
(`DebugEntityNameGenerator`: two words of its UUID's hash), its health, the active activities, the behaviours that run by
their class's simple name (a gate as `RunOne: [child]`), a line a memory, sorted - `-` for an empty one,
` (ttl: <game time>)` for one that runs out, 255 characters at the most with its three dots among them
(`StringUtil.truncateStringIfNecessary`). The dump is built for every brain mob somebody sees while somebody asks, and
told when its hash changes. Left as they are: a subscriber who comes is told a dump made then (vanilla: the last one
told), and a damage source that is no entity's reads `DamageSource` (vanilla prints an object's address). What an `InventoryCarrier`
carries is in the dump by its class's hook `inventory`. A breeze tells `breezes` besides - whom it is after, where it jumps to -, a bee,
which has no Brain, `bees`: the hook `debug`.

## What brains share

`behaviors_shared.cpp`. Each is a kind of `gen_brains.BEHAVIORS`; a row of one is the text the bytecode has, and:

| Row | Says |
|---|---|
| `b("InteractWithDoor.create()", "InteractWithDoor")` | nothing. The class's constructor lets its navigation open doors (`Nav::can_open_doors`), or its path never leads through one |
| `go_to_wanted_item(text, speed, interrupts, distance)` | `interrupts`: `interruptOngoingWalk`; `pre`: its predicate. It asks `Behaviors::can_pick_up_loot` |
| `b(text, "InteractWith", type=, n=[range, stop], f=[speed], memory="interaction_target")` | `meets="canBreed"`: both its filters are `AgeableMob::canBreed` (`Behaviors::can_breed`) |
| `b(text, "SetLookAndInteract", type="player", n=[range])` | |
| `b(text, "GoToTargetLocation", memory=, n=[close], f=[speed])` | the memory is a `pos` |
| `b("StopBeingAngryIfTargetDead.create()", "StopBeingAngryIfTargetDead")` | |
| `b(text, "StrollToPoi", memory=, n=[close, far], f=[speed])` | the memory is a `global` |
| `b(text, "StrollAroundPoi", memory=, n=[far], f=[speed])` | |
| `b(text, "StrollToPoiList", memory=, memory2=, n=[close, far], f=[speed])` | the list, and the place it keeps near |
| `b("UpdateActivityFromSchedule.create()", "UpdateActivityFromSchedule")` | the entry's `schedule` |
| `trigger_one_shuffled([(row, weight) ...])`, `sequence(first, second)` | one-shots over one-shots |
| `b("RandomStroll.stroll(1, 2, 2)", "RandomStroll", f=[1.0], n=[2, 2])` | how far across and up, where that is not 10 and 7 |
| `b(text, "SetEntityLookTarget", category="monster", f=[8.0])` | a `MobCategory`; a class's own predicate is a word of its family's `LOOKS` (`looks=`), `kLookFn<word>` |

- **What a class answers for them** are hooks of its own (`mob-ai.md`, "A class's hooks"): `wants` (`Mob.wantsToPickUp`),
  `picks_up` (`canPickUpLoot`), `can_breed`.
- **What a Brain does with items**: `Behaviors::throw_item(g, slot, stack, at[, speed, below_eyes])` is `BehaviorUtils.throwItem`;
  `Game::take_item(row, item, count)` is `LivingEntity.take` with the count taken off what lies there: for a `pick_up` hook that is
  `InventoryCarrier.pickUpItem`.
- **Of those that fly**: `RandomFly` (`RandomStroll.fly(speed)`, `flying.cpp`: an allay's, a young happy ghast's; `mobs/shared.py` has its row
  with `CrossbowAttack`'s). A happy ghast's own are the shared ones another way: `FlyingPanic` (`AnimalPanic` with a height to fly to),
  `FollowTemptationByEyes` (`lookInTheEyes`), `BabyFollowSomebody` (`BabyFollowAdult` with a memory of its own).
- **Of those that swim**: `TryFindLiquid` (`behaviors_water.cpp`): `n` how far, `f` the speed.
- **A schedule is an environment attribute** (`gameplay/villager_activity`, `baby_villager_activity`): a timeline says it by
  the overworld's clock, in every dimension (a data pack's by any: `time.md`, "The attributes of a place"). `gen_brains.SCHEDULES` has the keyframes as tables, `Game::scheduled_activity`
  reads them, the brain asks once in twenty-one ticks. `ai::set_active_if_possible` is `setActiveActivityIfPossible`,
  `Brain::default_activity` what `setDefaultActivity` sets.
- **A class that makes more than one brain** (a villager: by its age, its trade) has an entry each, behind one another,
  `variant_of` the first; `Game::change_brain(row, mobs::kBrain<Name>)` is `refreshBrain`: all that runs stops, what a tag
  would keep is remembered, and it is at what its schedule has for it at once, not idle for a tick (`ai::begin_schedule`: so is
  every brain that is made). Called from its own brain's tick it waits for the end of it. A hook that has a `MobTick` of the mob
  hands that (`change_brain(t, ...)`): the memories lie elsewhere in the new brain, and `t.def` has to say so.
- **A door is opened and shut by a mob** through `Game::set_door_open(row, pos, open)` (`DoorBlock.setOpen`), whoever asks: a
  goal too. `Behaviors::close_doors` is `closeDoorsThatIHaveOpenedOrPassedThrough`, for one that lies down (`SleepInBed`).

## A long jump

`LongJumpToRandomPos` and `LongJumpMidJump` (`behaviors_jump.*`) are a goat's and, with a choice of its own, a frog's.

- **It chooses in the tick it starts in.** Every block of a box about the mob (a goat's: five blocks each way) is a
  candidate, drawn by how far it is, until one is found that it can land on, that one of four angles reaches by a way that
  is clear, and that it has no path to within eight blocks. Level ground is the dear case: a goat finds about 120 landings
  there, asks a path to each and jumps nowhere - and is asked again after half its wait.
- **The jump is a velocity set once**, forty ticks later, and `phys::Body::discard_friction` until the mob is on the
  ground. Its pose (`Pose.LONG_JUMPING`) makes a goat's body seven tenths of its size at once - another size than its
  type's (`mob-ai.md`, "Mind and body") - and a frog's no other.
- **A class that chooses otherwise** (`LongJumpToPreferredBlock`: a frog's, which one time in two asks about the lily
  pads and the big dripleaves first) is a kind of its own with its own next candidate (`ai::PreferredJumps`) and landing
  test: the head of `behaviors_jump.hpp` says how it is built.
- **A jump that asks nothing of the way** (a breeze's: `calculateJumpVectorForAngle` with `checkCollision` false) is `ai::jump_vector` with
  `ai::Unchecked{}`: no block is asked, nor how long it is in the air.

## Entering a mob with a Brain

"Entering a mob" of `mob-ai.md` holds, and "A class's hooks" there: a family's sensors, behaviours, brain and words are in
`tools/mcgen/mobs/<family>.py` under the names used below, its functions by name in its own files (`kSensorFn<id>`,
`kBehaviorOps<id>`, `kPreFn<word>` ...: `behaviors.hpp`), its own step is its `step` hook. In place of step 3:

1. **Read `makeBrain`, the provider and the `<Mob>Ai` class** (`mcgen.py pseudo`): the sensors in the provider's
   order, every `init*Activity`, `updateActivity`, and each behaviour class a row names.
2. **A sensor that is new**: `SENSORS` with its digest, its function `kSensorFn<id>`. (The memory types are all
   there. One whose value should be kept in another way: a kind of `VALUE_KINDS`, a member of `ai::MemoryValue`, and in
   brains.cpp how it is told, written, read and carried over to a new brain.)
3. **A kind of behaviour that is new**: its class's methods as functions (`behaviors_<family>.cpp`, or the mob's
   own file for an inner class of its `Ai`), handed over in a `constinit const BehaviorOps kBehaviorOps<id>` beside them, entered
   in `BEHAVIORS` with its shape, its
   `requires` in the order the class asks, its duration, and the digest `generate` names. A one-shot returns what
   its trigger returns; a behaviour that may remove or make an entity reads its row again by slot.
4. **The brain**: an entry of `gen_brains.BRAINS` - the rows as the bytecode has them, `update` - and the class
   in `gen_mobs.PORTED_MOBS` with `brain`, every declared method with its word. An ambient sound that the `Ai` class
   names is found there by the entry's `ambient_class`.
5. **Its own step** behind `brain_tick` (`step`), and the hooks a brain needs of the
   rest of the game: what a hit sets (`HURT_BY` is the sensor's, an `ATTACK_TARGET` of who hurt it is the
   class's `hurtServer`), what its body may not do while it is in a state (`turn_body`, `self_of`), how large it is in
   one, what `finalizeSpawn` and a birth give its brain.
6. **Compared** in the probe's `brain` part or in one of its own: the dump after each thing done to it - activities, the
   behaviours that run, the memories a step names, with names put as who they are to the step - and a walk tick by tick
   where a behaviour sets the walk target.

## What a step or a scenario has to know

- **All its sensors have to have looked.** The first turn of each is drawn within its rate (ticks 1 to 19:
  `Sensor.randomlyDelayStart`). One that reads what another makes (`HOGLIN_SPECIFIC_SENSOR`, `NEAREST_ADULT`: the list
  of `NEAREST_LIVING_ENTITIES`) may have its turn before that one's first, and then knows nothing for twenty ticks more.
  Forty ticks settle every pair of turns (`SETTLED` in run.py), twenty-five three of four. So a test waits forty before
  it asks what a mob makes of who stands by it, and a step says *whether* something came, never in which tick.
  Until then it has nobody in mind and strolls (`RandomStroll`, up to ten blocks any way), and what it is to follow waits for that
  walk to end; one that flies a twentieth of a block a tick is under way for two hundred ticks, and may be out of sight at the end
  of it. Who is to come to somebody is given a room in which it sees them from everywhere (`_ghastling_room`), not a longer wait.
- **Whatever begins with a sensor's turn begins in a tick that is drawn**: a path is made then, and 101 ticks later the
  navigation asks whether the mob has come far enough (`doStuckDetection`). A way that is compared tick by tick is that of
  a mob that stood - `MOVEMENT_SPEED` nought - until it wanted to go, and is given its speed back when that question is
  answered the same whichever tick it was. It is the same way on both servers then, to the bit.
- **A mob that strolls is not where it was put.** Give it no speed (`NO_SPEED`), or put it back every tick.
- **A stroll's speed stays**, whatever a new walk target asks for, while that is within two blocks of the last one:
  `MoveToTargetSink.tick` makes a new path, and takes a new speed, for a target further off alone. It ends when that
  walk is given up (150 to 250 ticks). What counts the ticks of a walk puts the mob over twelve blocks from its target
  (a stroll goes ten, and the two), or lets it stand until no walk of before is left.
- **A memory with n ticks to live is gone in the (n + 1)th**: two blows of `MeleeAttack.create(40)` are 41 ticks apart, of
  `create(15)` 16.
- **A blow throws**, and who has no speed does not come back: a piglin 1.3 blocks from such a hoglin is out of its reach
  after one blow, one 1.1 blocks off is not. Blows on a mob are counted by its entity event (4), not by its health: a
  player of the probe mends by itself, one of a scenario does not.
- **No tag brings a mob to where a memory without a codec is what it goes by** - a sniffer that digs. It has to come to
  it by itself: several at once in pens of their own, and the first that does is taken (`_sniffers_in_pens` in run.py,
  `pens` and `digging` in the probe). Nothing of the wait is compared.
- **What is new stands on nothing until its second tick is over.** It has no velocity in its first, so `Entity.move`
  finds no ground under it, and in its second - the first in which an activity that was chosen runs, for a brain chooses
  behind its tick - it does not stand, whatever `OnGround` its tag gave it: a frog that is asked for a leap waits half a
  wait (`LongJumpToRandomPos.checkExtraStartConditions`), one that is pregnant lays in its third tick at the earliest, a
  goat finds no way to where it would run from and gives up. Both servers have it so: a step in which neither frog leaps
  is the same and has compared nothing. Whoever is to leap or to ram is given a wait of a tick or of three
  (`"minecraft:long_jump_cooling_down":{value:1}`, `ram_cooldown_ticks`) and is asked when that is over.
- **A frog or a goat that is not to jump** says so in its tag
  (`Brain:{memories:{"minecraft:long_jump_cooling_down":{value:100000}}}`).
- **A warden** whose tag says nothing of `dig_cooldown` digs in its third tick; one that a sniff would decide wants `sniff_cooldown`; whom
  its tag's `anger` names it looks for in its twentieth or its fortieth tick, which of the two is drawn.
- **Whether piglins dance** is a function of the game's time (`wantsToDance`): a scenario runs to a tick in which they do, and says from
  which numbers.
- **What walks and swims finds no path straight down to a cell that touches the ground** (a `WATER_BORDER`, `pathfinding.md`): from the
  block over it a path to prey on the bottom ends above that, and the hunter swims rounds. A test keeps the hunter still (`NO_SPEED`) until
  its walk is to the prey, and lets one that is to get back into water begin nearer than it goes in 150 ticks: two blocks, for an axolotl.
- **In the tick between two `LookAtTargetSink`s** the look does not turn the pitch by its one degree: a pitch compared tick by tick differs in it.
- **A villager with `NO_SPEED` keeps the walk it cannot make for 150 to 250 ticks** (MoveToTargetSink), and InteractWith wants none: two that are to
  find each other stand in a pen and walk. Without a village about it one that rests wanders off (GoToClosestVillage: fifteen blocks): a bed that
  its tag gave it is held by nobody, makes no village and is another's to take; one it found itself is its own. Whoever has no trade and no bell
  is idle from the tenth tick of a day to the twelve thousandth; what a farmer works at waits for the three hundredth tick of a world
  (WorkAtPoi counts from nought), what one tells another for the twelve hundredth.
- **The range sensors look to is one for all** ("What it sees"), and a brute's follow range is 12 where a piglin's is 16: a test with both asks
  at distances where both say the same.
- **A dump names entities**: a step puts the names it knows as who they are to it (`A`, `B`, `the cow` - the name
  `debug_name` makes of the UUID the client was shown) and says apart whether the mob's own name is the one its UUID
  makes. A memory that runs out is told with the game time it runs out at: left out. Which of two parents has the young
  one is drawn too (the other is a tick younger as a parent, or not).

## A creaking and its heart

The two are one thing in two files: `server/mobs/mob_creaking.cpp` (what looks at it, whom it is after, a blow, its end) and
`server/blocks/creaking_hearts.cpp` (the block, its entry in `Game::hearts_`, whose creaking it is, its tick).

- **Whether it may move is asked once a tick**, at the head of its step (`Game::creaking_looks`: `Creaking.aiStep`, also of one
  that is dying or whose tag says NoAI), of the players its sensor last found, and kept as a bit it shows
  (`entity::creaking::kFrozen`). What its class holds back meanwhile asks `Game::creaking_frozen(row)`, which is the type and then
  the bit: its navigation, its three controls, its body's turn, a push, a knock. Whoever adds something that moves a mob from
  outside asks it too, where `Creaking` overrides that.
- **Who holds whom**: the creaking has the heart's block (`home_pos`: `Cold::home_pos`, shown and saved), the heart has the
  creaking - the entity while it is in the level, else its UUID (`CreakingHeart::info`), for which it waits thirty of its ticks.
  `Game::heart_protector` is the only way to ask a heart, `Game::has_heart` the only way to ask a creaking.
- **A heart's end has four ways in**, each with its own source, all through `Game::remove_protector`: a player's hand
  (`heart_will_be_destroyed`) and an explosion (`heart_blown_up`), of which the creaking dies and twitches for forty-five ticks;
  the block gone otherwise (`Game::set_block`, `BlockEntity.preRemoveSideEffects`) and the heart's own tick (too far, by day,
  somebody in it), at which it is torn down at once.
- **What sees through what** is `ClipContext.Block.VISUAL` (`world::ClipBlock::kVisual`, the generated `kVisualShapes`):
  not the collision shape an enderman's stare goes by. `Game::looking_at` is `LivingEntity.isLookingAtMe` for both.
- **In a test**: a heart makes nothing where no monster spawns by itself (`isSpawningMonsters`: the scenarios' servers have
  `spawn-mobs=false`, the probe turns the rule off - it is on for as long as a heart is to make one); what it makes may stand
  further off than a client with a view of two chunks is shown, so the heart is asked (`/data get block ... creaking`). One
  that is looked at is idle, whatever it is after, and may think of a stroll meanwhile: its way behind a look is drawn.

## Piglins

`ClassCode<Piglin>` (`server/mobs/piglin_ai.hpp`) has `PiglinAi` and what `PiglinBruteAi` shares with it, each function named for its method, over a
tick: its own, or one made for another piglin that is told something (`told`). What makes an item moves rows: `t.row` is asked for again
behind it.

- **AVOID_TARGET** is an `ai::Remembered`; of what type it was is kept beside it (`PiglinOwn::flees_from`), for `wantsToStopFleeing` asks that
  of one that is gone too. It is set by `flee_from` alone.
- **`stopHoldingOffHandItem` is where it barters.** What it cannot carry it throws, and where it could carry all that is an item of nothing:
  whoever looks is shown it, for a tick, as in vanilla.
- **A tag that says nothing of `CanPickUpLoot` says that it does** (`AbstractPiglin.readAdditionalSaveData`): it is written where it does not.
- What the rest of the game tells them is `server/mobs/piglins.hpp`: `anger_nearby` (who opened what is theirs: `menus.md`), `guarded`.

## In the probe

`mob_probe.py` has `brain` (the armadillo, the zoglin and - `-k brain -k hoglin` alone - the hoglin), `camel`,
`sniffer`, `goat`, `frog` and `creaking`; its head says what each asks, and the others are parts of their family's (`mob-ai.md`, "Tests and
probes"). What they ask is the same on both servers - how a player whom
a goat throws is told to go, too (architecture.md, "A player's body"). A
camel is led over six of the fixtures of `walk`, on stone - on grass it would graze, and stand; `walk_test.cpp` plays
`FollowTemptation` and `MoveToTargetSink` for whoever is led by a Brain. How high it holds its head is left out of the
live comparison: whether it sees who leads it over a wall is asked at the turns of a sensor whose first is drawn (the
replay lets it look when the recording did). Those walks are recorded with the others (`mob-ai.md`, "Recorded walks"),
and so are the seventeen paths of a frog (`pathfinding.md`).
