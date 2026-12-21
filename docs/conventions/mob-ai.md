# A mob's mind

**Designed 2026-12-13; steps 1 to 5 of the build order are built, and of step 6 what is new in kind** - the probe's
eyes, the path search (`pathfinding.md`), steering, the mind in the game, the farm animals (cows, mooshrooms, pigs,
sheep and chickens think, fall in love, have young and answer a hand), and a fight: whom a mob is after, how it
hits, and the four monsters that each bring a mechanism - the zombie, the creeper, the spider, the skeleton. The
rest of the goal mobs are entered by family from here. Whoever enters the next mob: "Entering a mob", at the end.
The plan the port is written by, from the 26.3 jar: what a mob thinks with, in which order, where that is kept, and
how it is held to vanilla. A part that is built keeps its paragraph as its rule; what building it shows to be
otherwise is changed here in the same commit, and what is done moves to `docs/status.md`. The pathfinder and the navigation are `docs/conventions/pathfinding.md`; how a body moves is
`physics.md`; natural spawning - that a mob comes by itself, and what it is made as in a group - is `spawning.md`.

## What vanilla has

- **90 entity types are a `Mob`.** 66 register goals (`registerGoals`: two `GoalSelector`s, one for what it does and
  one for whom it is after), 21 make a `Brain` (allay, armadillo, axolotl, breeze, camel, camel husk, copper golem,
  creaking, frog, goat, happy ghast, hoglin, nautilus, zombie nautilus, piglin, piglin brute, sniffer, tadpole,
  villager, warden, zoglin), 3 have neither (bat, ender dragon, giant).
- **Both models stand on the same things**: `PathNavigation`, the controls (`MoveControl`, `LookControl`,
  `JumpControl`, `BodyRotationControl`), `Sensing`, `TargetingConditions`, `RandomPos`, and `Mob.serverAiStep`, which
  runs both. So there is **one engine** (`src/ai`) and two things on top of it: goal rows, and brains.
- **What there is to port**: some 170 goal classes (about 70 in `ai.goal`, the rest inner classes of the mobs), some
  110 behaviours, 24 sensors, 115 memory types, 26 activities. A dozen goals are most of the rows - by how many
  mob types have one, roughly (read off the bytecode of every class of a chain, a row a subclass drops included):
  `LookAtPlayerGoal` 50, `RandomLookAroundGoal` and `WaterAvoidingRandomStrollGoal` 40 each, `FloatGoal`,
  `NearestAttackableTargetGoal` and `HurtByTargetGoal` 30 or more, `BreedGoal`, `AvoidEntityGoal`, `TemptGoal` and
  `FollowParentGoal` about 20, `PanicGoal` 15, `MeleeAttackGoal` 10.

A mob thinks as vanilla's does or not at all: a type has a mind when every class of its chain is entered in
`gen_mobs.PORTED_MOBS`, and is what it is today - it falls and is pushed - until then. Custom mobs are not planned.

## Where things are

| Where | What |
|---|---|
| `src/ai/` | the engine, pure (`pathfinding.md` has its other files): `mind.hpp` (`Mind`: what `Mob` keeps that its AI reads and writes; `Self`: what it reads of its body), `selector.hpp` (`GoalSelector`'s algorithm), `control.*` (the four controls), `navigation.*`, `random_pos.*`, `brain.hpp` (`Brain.tick`: memories, a behaviour's status and time, a gate's draw, sensors' turns, activities - "The Brain") |
| `src/server/mobs/mobs.cpp` | the game's side: `think` and `think_at_rest`, a mind made and ended with its entity, who is near, line of sight, despawning, the ambient sound, what an operator is shown - and `Mob`'s part of a fight: its target (`set_target`, `target_of`), whom it may attack, who hurt it, its reach, its blow (`mob_attack`), how hard a place is. Whose turn it is, is `tick_living`'s (server/entities/physics.cpp) |
| `src/server/mobs/goals.hpp`, `goals_*.cpp` | a kind of goal as plain functions, by family (`goals_idle.cpp`: what is after nothing, and the table of every kind; `goals_animals.cpp`: breeding, a young one's following, a sheep's eating; `goals_target.cpp`: the target selector's - `TargetGoal` and the classes of it; `goals_attack.cpp`: melee, a creeper's swelling, a leap, a bow, keeping away, the sun); what a mob's classes keep behind its mind (`AnimalOwn`, `CreeperOwn` ...) |
| `src/server/mobs/behaviors.hpp`, `behaviors_*.cpp`, `brains.cpp` | a kind of behaviour as plain functions, by family (`behaviors_core.cpp`: what moves and turns a mob, an animal's, and the table of every kind; `behaviors_fight.cpp`: a fight); `brains.cpp`: a brain made and ended with its mind, the engine's host, the sensors, position trackers, what `brains` tells an operator, what a brain saves |
| `src/server/mob_<family>.cpp` | what a class does of its own - what it counts, what a player's hand does to it, what it is made as (`mob_animals.cpp`: `Animal`, `Sheep`, `Chicken`, `AbstractCow`, `MushroomCow`, `Pig`; `mob_monsters.cpp`: `Monster`, `Zombie`, `Husk`, `Creeper`, `Spider`, `AbstractSkeleton`, a `ConversionTracker`, and the sun on what is undead; `mob_armadillo.cpp`: `Armadillo` and the behaviours of `ArmadilloAi`; `mob_hoglins.cpp`: `Zoglin`, and `HoglinBase`'s blow and throw; `mob_enderman.cpp`: `Enderman` and its four goals, and `NeutralMob`; `mob_mites.cpp`: `Endermite`; `mob_zombified_piglin.cpp`: `ZombifiedPiglin`); an age is `ageable.cpp`'s |
| `src/server/mobs/interact.cpp` | the right button on an entity: `handleInteract`, `Player.interactOn`, `Mob.interact` and what comes before a mob's own answer (a name tag, the egg of its kind), an item's `interactLivingEntity` (a dye) |
| `tools/mcgen/gen_mobs.py` | path types, a state's, the maluses of a type (`pathfinding.md`); `PORTED_MOBS` and `GOALS`, each held to the bytecode -> `mobs.hpp`: rows, a bit a ported class (`kClass*`), and what a class says of itself - its food, its young, its sounds, how large a young one is. To come: `NAVIGATIONS`, `CONTROLS`, with the first mob that has one of its own |
| `tools/mcgen/gen_brains.py` | a brain as tables, each entry held to the bytecode -> `mobs.hpp` too: `MEMORIES`, `SENSORS`, `BEHAVIORS` (a kind), `BRAINS` (a mob class's activities, their rows in the order `Brain.tick` walks them) |
| `tools/vanilla/mob_probe.py` | the probe: `paths`, `walk`, `goals`, `idle`, `breed`, `farm`, `fight`, `brain`; `mob_perf.py`, the comparison of speed, is not there |

## The tick, in vanilla's order

One mob's whole tick before the next mob's, in the order of `Game::tick_entities` (creation: `EntityTickList`) -
what a mob does to another within a tick comes out differently in another order, and no pass over "all minds" or
"all goals of a kind" is made for speed. `Game::tick_living` of a mob that has a mind, with what it follows:

```
despawn_check                 Mob.checkDespawn - before the chunk is asked whether it ticks, as ServerLevel.tick has it
(a chunk that does not tick: nothing more)
mob_before                    what a monster's class does before the rest of its tick: Creeper.tick (its fuse - and its
                                end), Monster.aiStep's updateNoActionTime (in the light it counts itself idle faster)
phys::living_begin            Entity.baseTick and LivingEntity's: the fluids, the fire; aiStep down to the velocity cut-off
ambient sound                 Mob.baseTick: a draw in 1000 against a count that goes up from minus the class's interval
think:                        LivingEntity.aiStep
  xxa *= 0.98, zza *= 0.98      applyInput
  dead: no input, no thought    isImmobile
  ++no_action_time              Mob.serverAiStep from here
  what was seen is forgotten    Sensing.tick
  the two selectors             targets first. On the mob's even ticks ((tickCount + id) % 2 == 0, and its first):
                                GoalSelector.tick; on the others: tickRunningGoals(false) - the goals that ask for every tick
  ai::nav_tick                  PathNavigation.tick
  the class's step              customServerAiStep - a Brain ticks here (Game::brain_tick), then the class's own
  ai::move_control, look_control, jump_control
phys::living_move(steer)      the jump (jumpFromGround / jumpInLiquid, noJumpDelay), travel(xxa, yya, zza), applyEffectsFromBlocks
ai::body_rotation             the tail of LivingEntity.tick: tickHeadTurn -> BodyRotationControl (a body's
                                rotation asks only where the mob was and is: its place among what follows changes nothing)
health, pushEntities          as tick_living has them
refresh_attributes            ...and Mob.onAttributeUpdated: the navigation's count of nodes (mind_attributes)
the class's aiStep            its own - Game::own_step, for the ticks a class counts something down that is shown
                                (the mind's kOwnStep; what a class counts over minutes is not counted tick by
                                tick: "A class's own code") - then, of a monster, mob_after: Mob.aiStep's burnUndead
                                (#burn_in_daylight: a draw a tick in the light; what it picks up is not built),
                                and what its class does behind its tick (Spider: is it at a wall; Zombie: a husk's
                                drowningTracker - it may be another now, and gone)
every 5th tick: control flags Mob.tick: updateControlFlags (nothing rides: no flag is ever disabled)
```

- **`checkDespawn`** is part of a mind: it is what sets `no_action_time` back (a player within 32 blocks), and a
  stroll is not begun by a mob that has not been near one for 100 ticks. In peaceful what is not allowed there
  goes; a mob that is not persistent goes at once beyond its category's `despawn_distance`, and by one draw in
  800 a tick after 600 ticks beyond `no_despawn_distance` (`gamedata` `categories`). What is summoned for a test is
  `PersistenceRequired`.
- **`tickCount`** is `entity_tick_ - born + 1`; **the id** is the network id (`slot + 1`): which of two mobs thinks
  on even ticks is another draw here than there, and nothing more.
- **A tick is cut around the mind**, as a projectile's is around who is in its way: `phys::living_tick` becomes
  `living_begin` and `living_move`, and `living_tick` stays their sum with no input - what the recordings of
  `physics.md` replay, and what moves a type that has no mind.
- **What a thought does to its mob's body it does to the entity** (`ents_.vx` ...: a leap sets its velocity, a
  blow that throws back slows it, thorns throw it): `tick_living` writes the velocity its base tick left into the
  table before the thought and reads it back behind it. And a thought may make entities - an arrow, a calf, what a
  kill drops: nothing `tick_living` holds by reference across `think` is used behind it (`Mover* mvp`, the row by
  the slot again).
- **A monster at rest** has `mob_before` and `mob_after` with its thought alone too (`think_at_rest`): a creeper
  that stands swells, and the sun finds a zombie that stands.

## Mind and body

- **The seam is `phys::Steer`**: `xxa`, `yya`, `zza`, `speed` (`LivingEntity.speed`: what `setSpeed` wrote),
  `jumping`, `no_jump_delay`. The mind writes it and the mob's `yRot`; `phys::living_move` reads them, and knows
  no goal. Everything else of `travel` with an input is `src/phys`'s and is recorded (`physics.md`): `moveRelative`
  by `getFrictionInfluencedSpeed`, the jump, a liquid.
- **The controls are arithmetic over the mind** (`ai/control.*`), a tick each, in that order. `MoveControl`: an
  operation of four (wait, move to, strafe, jumping); moving to a place turns `yRot` towards it by at most 90
  degrees a tick, sets the speed to the attribute times the modifier, and asks for a jump where the way goes up
  more than a step within reach or the block it stands in is in the way - and with nothing wanted it sets `zza`
  to nought. `LookControl`: the pitch is nought again every tick (`resetXRotOnTick`); two ticks of looking for
  every `setLookAt`, the head by `yMaxRotSpeed` and the pitch by `xMaxRotAngle`; else the head goes back to the
  body by 10 degrees a tick; while a path is followed the head stays within `getMaxHeadYRot` of the body.
  `JumpControl`: a wish that lasts one tick. `BodyRotationControl`: the body follows `yRot` while the mob moves,
  and the head once that has been still for ten ticks. A class with a control of its own (a rabbit's, a slime's,
  a fish's, the swimmers' smooth ones) is entered in `gen_mobs.CONTROLS` with it - a control class nobody
  entered stops the generator.
- **`NoAI` is a mind that is not asked, and no travel** (`isEffectiveAi`): such a mob has its goals - an operator
  is told of them, none running - is heard (`Mob.baseTick`) and may be gone for being far away, and is never asked
  what it wants; and it is not moved (`phys::living_stay`): it stays where it is put, in the air too, burns and is
  hurt, and a hit throws it nowhere. So of every `Mob`, thinking type or not. (A scenario that wants a mob to
  stand and be thrown gives it no speed instead: docs/testing.md.)
- **A class that moves in a way of its own** (`gen_physics.OWN_MOVEMENT`: what flies, swims, climbs, flops) gets
  its mind with its movement, never before it: a mind that steers a body the port cannot move is not made.
- **At rest, with a mind.** A mob that stands is not ticked in full (`physics.md`), and that stays: a tick of
  `think` alone (`Game::think_at_rest`) - despawn, the ambient sound, the selectors, the controls, the body's
  rotation. It is woken, and the rest of that same tick run, when the mind gives an input that moves
  (`getInputVector`: `xxa^2 + yya^2 + zza^2 >= 1e-7`), jumps, counts a jump's delay down, turns `yRot`, or has
  a class that counts something down this tick (`kOwnStep`). A head that turns wakes nothing. `tick_order_` carries a bit for "at rest and thinks" (`kAsleepThinks`), so the
  pass looks nothing up for what does neither. (What it reads of its body - on the ground, in water - it still
  reads from its `Mover`: a thought that touches the mind alone is `bench`'s to ask for.)

## Where a mind is kept

```cpp
struct Mind {                        // ai/mind.hpp: plain data, by entity slot (Game::mind_of_slot_)
    // ---- the first line: all that a tick with nothing to do reads and writes
    u32 running[2];                       // a bit a row of each selector: goals, targets
    u8  locked[2][4];                     // GoalSelector.lockedFlags: the row that holds MOVE, LOOK, JUMP, TARGET
    u8  disabled, move_op, look_cooldown, bits;   // disabledFlags; MoveControl.operation; lookAtCooldown; the jump wish
    i32 no_action_time, ambient_sound_time;
    float body_yaw, last_stable_head; i32 head_stable_time;   // yBodyRot, BodyRotationControl
    phys::Steer steer;
    // ---- the second: the navigation (ai::Nav - a tick with no path touches its first sixteen bytes), the target
    // ---- then: what the controls want, whose mind it is, and behind it what its classes keep, then the state of its rows
};
```

- **By slot, beside the table** - not columns every row pays for (`entity::Store`'s rule). `Mind` is plain C data
  and a target is a handle: what a plugin will read (`docs/plugins.md`).
- **Made with its entity and gone with it**, whoever makes the entity - `/summon`, an egg, a chunk that comes
  back, a mob that becomes another - if its type is ported and its tag does not say `NoAI`; a tag that takes
  `NoAI` away makes one then. A mind that is made starts as vanilla's does: no goal running, nothing wanted.
- **In blocks that never move**, a cache line or more each, hot fields first (a `static_assert` holds the first two
  lines); the size of a mind is its type's - the record and the state of its rows, laid out once from the size
  of each kind's state (`kGoalOps`). A mind that is made takes the place of one of its type that is gone, else
  the next room of the last block: in the order of creation while none is removed. (Packing them between passes,
  so that the pass is a walk down the minds, is what the design asked for and `bench` has not yet: the engine's
  share of an idle tick is 37 ns - `bench 'ai: idle'`, a busy i5-9300H; it was 90 before the fields a tick with
  nothing to do touches were put on two lines and an angle under a turn stopped calling `fmod`.)
- **What a mob's classes keep** - `Animal.inLove` and whose hand it was, `Chicken.eggTime`, `AgeableMob`'s forty
  ticks of particles - is behind the mind, before the states of its rows: a struct a class (`goals.hpp`:
  `AgeableOwn`, `AnimalOwn`, `ChickenOwn`, in `kOwnStates`), laid out by the ported classes of the type's chain
  (`gen::mobs::Mob::classes`, a bit a class: `kClass*`), reached by `own<AnimalOwn>(mind, mobs::kClassAnimal)`.
  A class mask is a `mobs::ClassMask` - sixty-four bits, a class's bit by the order `PORTED_MOBS` enters it (a new
  class takes the next) - wherever it is held or passed (`own`, `is_a`, `own_offset`, `OwnState`, a local): never a
  `u32`, which would drop the classes past the thirty-second unseen. Past sixty-four the generator stops and says
  what to change. No mask is saved or sent: it is what this build calls a type's classes, nothing more.
  A tick with nothing to do must not go and read it: what such a tick would ask is a bit of the mind's first
  line (`Mind::bits`: `kInLove` - `BreedGoal.canUse` is one test for an animal that is not in love - and
  `kOwnStep`). What a class **shows** is not the mind's: a variant, a sheep's wool, whether it is a baby are the
  entity's (`entity::Cold`), set through setters that mark them dirty (`set_variant`, `set_wool`, `set_age`).
- **A mind does not move while entities tick**: a goal may make a mob (a baby, a reinforcement) and with it a mind;
  minds are in blocks, an append moves none of them.
- **Rows move** (`projectiles.md`: "a hit may move rows"). A goal works on a `MobTick` - the game, the slot, the
  row, the mind - and after anything that may create or remove an entity (`hurt`, `add_*`, `remove_entity`,
  `set_block` of something that drops) asks for its row again by slot, and may find that its mob is gone.
- **Whom a mind refers to is a handle** (`entity::Handle`), resolved when used: a target, a parent, a partner.
  `isAlive()` is "resolves, and is not dying".
- **Who hurt it, and with what**, is not the mind's: `LivingEntity.lastHurtByMob` with the tick of its own it was
  set at (`Vitals::by_mob`, `by_mob_tick`: what `HurtByTargetGoal` asks - forgotten after a hundred of its ticks
  or when that one is dead, which `Game::last_hurt_by_mob` answers when asked: nothing counts) and
  `lastDamageSource` with its stamp (good for 40 ticks: what `PanicGoal` asks, by the tag `#panic_causes`) are
  `entity::Vitals`' - a player has them too, a wolf asks its owner's - written by `Game::hurt`
  (`hurt_by_mob`: `resolveMobResponsibleForDamage`), which also sets `no_action_time` to nought (`mind_hurt`).
  A tag gives them (`last_hurt_by_mob`, `ticks_since_last_hurt_by_mob`), and `/data get` shows them.
- **Its target** is the mind's (`Mind::target`, a handle), and has one way in and one out: `Game::set_target`
  (`Mob.setTarget`: none that it may not attack - `can_attack`: no ghast, no player in a peaceful game or who
  cannot be hurt, nothing invulnerable or dead; a creeper is never after a goat) and `Game::target_of`
  (`Mob.getTarget`: asked anew every time - a target that has died, gone, or been given everything is none).

## Goals are rows

- **A mob type's goals are generated rows** (`gen::mobs::kRows`, from `tools/mcgen/gen_mobs.py`): priority, kind,
  flags, parameters, the class's name - in the order `addGoal` is called in, which is the order a selector walks
  them in (`ObjectLinkedOpenHashSet`), not by priority. `PORTED_MOBS` enters them by class, by hand - with the
  constructor's arguments as the bytecode has them, and what the port makes of them - and the generator reads that
  class's `registerGoals` and stops at another sequence of selector, priority and class, or another argument. A
  lambda is entered by its body (`return i.is(ItemTags.COW_FOOD);`) and what it means beside it (`items`); a goal
  the class keeps in a field (`this.eatBlockGoal = new EatBlockGoal(this)`) is read where it is added; what a
  class calls from `registerGoals` is read where it is called: `this.addBehaviourGoals()` of the nearest class that
  declares it, `super.registerGoals()` of the class above (`WitherSkeleton`'s piglin row, then `AbstractSkeleton`'s). A
  speed modifier is the row's `speed`, a double as the classes have it (a float of 1.1 is another speed).
- **A kind of goal** is entered once (`gen_mobs.GOALS`): its flags (`setFlags`), whether it asks for every tick
  (`requiresUpdateEveryTick`), and the methods of `Goal` its classes declare - each read off the class, and held to
  the digest of the bytecode its functions were written from: a class that reads otherwise stops the generator.
  (Whether it may be interrupted is a bit of `ai::SelectorRow`; every kind that is built may.) What making it
  does to the mob (a `FloatGoal` sets the navigation's `canFloat`) is its `made` in C++.
- **In C++ a kind is plain functions and a state** (`server/mobs/goals.hpp`): `can_use`, `can_continue` (none: `can_use`),
  `start`, `stop`, `tick`, over a `MobTick`, its row and its own state - a POD behind the mind, laid out by the size
  each kind says (`GoalOps::state_size`), zeroed when the mind is made. One table by kind (`kGoalOps`), one
  indirect call a goal that is asked. Goals of a family share a file (`server/mobs/goals_idle.cpp`:
  strolls, looks, floating; `goals_animals.cpp`: `BreedGoal`, `FollowParentGoal`, `EatBlockGoal`; to come:
  `goals_target.cpp`, `goals_attack.cpp` ...); a goal that is an inner class of a mob is in that mob's file. The
  table of every kind (`kGoalOps`) is at the end of `goals_idle.cpp`: a kind of another file gives the size of
  its state as a constant of `Goals` (`kBreedState`).
- **The selector is `GoalSelector`, method for method** (`ai/selector.hpp`):
  1. every running goal that has a disabled flag, or whose `canContinueToUse` says no, stops;
  2. flags whose holder no longer runs are free;
  3. every goal that does not run, in row order: none of its flags disabled, each of its flags free or held by a
     goal that may be interrupted and has a **greater** priority number, and `canUse` - asked last, because it
     draws; then the holders of its flags stop, it holds them, it starts;
  4. the running goals tick - all of them in `tick()`, only those that ask for every tick in
     `tickRunningGoals(false)`.
  A goal with no flag runs beside anything.
- **A delay counts selector ticks**: a goal that does not ask for every tick halves what it waits
  (`adjustedTickDelay`, `reducedTickDelay`: `ceil(n / 2)`). Use those two, never a number divided by hand.
- **A row that comes and goes** - a class that adds or removes a goal while it lives (`AbstractSkeleton`'s bow or
  melee goal by what it holds, the killer rabbit's, a tamed cat's) - is a row of the type all the same: entered
  as `late` beside its class (held to the constructor that makes it), laid behind the type's other goal rows -
  which is where `addGoal` puts what is added later - and a bit of the mind says that it is not there
  (`Mind::absent`: not asked, not told to an operator); taking it away stops it first (`Game::remove_goal`:
  `GoalSelector.removeGoal`). The class says when (`Game::reassess_weapon`: as it is made, read from a tag, and
  whenever what it holds is another stack - `equipment_changed`).
- **A class of a kind is a kind** where it declares a method of `Goal` (`ZombieAttackGoal`, `Spider$SpiderAttackGoal`,
  the anonymous `AbstractSkeleton$1`: each entered with its own digest and `MeleeAttackGoal`'s), and its functions
  are the base's with the row's kind asked where they differ. What an operator is told of a goal is
  `Class.getSimpleName` - of an inner class the name behind the `$`, of an anonymous one nothing (`goal_told`).
- **A path a goal asks for in its `canUse`** (`MeleeAttackGoal.path`, `AvoidEntityGoal.path`) is kept in its state
  until its `start`, which follows in the same look of its selector - and may be the navigation's own
  (`createPath` answers with the path it has), which the goals that stop for this one would give back:
  `ai::nav_lend` in `canUse`, `ai::nav_take` in `start` (`pathfinding.md`).
- **A goal left out** is entered as left out, with why (`left_out="no turtle eggs are trampled yet"`): its row is
  there and never runs, the type is "in part" on the site (`site_areas.MOBS_DONE` is for those with none left
  out), and nothing is silently missing.

## What a goal may ask

- **Players near.** `getNearestPlayer` walks every player there is, and `checkDespawn` asks it of every mob every
  tick. Here the players within two chunks of a chunk are found once a tick a chunk that asks
  (`Game::players_near`: one walk over the players, kept for the tick however many mobs of the chunk ask), and
  whether any is within eight: no player within two chunks is no player within 32 blocks, and most mobs most
  ticks are answered by an empty list. A question of a range of 32 blocks or less (`nearest_player`) looks at
  that list, with vanilla's test on what it holds - the nearest by `distanceToSqr`, the first of two as near;
  a longer range, and a mob that may be gone for being far, walk the players. (Counts kept as a player's chunk
  changes - the design's first word - are what comes if the walk shows in a profile.)
- **The living near** are `push_grid_`'s (and `still_grid_`'s, until every type moves): `getEntitiesOfClass` is a
  box over it (`push_grid_.for_each` over the cells the box touches, no list made) and a test of the type - its
  own type where a goal asks for "its class" (`BreedGoal`, `FollowParentGoal`: the classes that are built are a
  type each), `gen::mobs::Mob::classes` where it asks for a class several types share. Items are `item_grid_`'s.
  The nearest is the nearest; of two as near, the first the grid gives, where vanilla has the first of its
  sections - as `pushEntities` differs.
- **Whether it may be a target** is one function for everybody (`Game::can_target`: `TargetingConditions.test`):
  the range times `getVisibilityPercent` (sneaking, invisible, a head that is worn - a skull to a skeleton, a
  zombie's head, a creeper's) and never under 2, line of sight; of a fight (`Targeting::combat`) also
  `can_attack`. There are no teams: nobody is anybody's ally.
- **The living of a class** - whom a `NearestAttackableTargetGoal` of `IronGolem.class` is after, whom an
  `AvoidEntityGoal` keeps away from, whom a `HurtByTargetGoal` calls - are a row's `types`: the entity types of
  that class, from the jar's chains (`gen::mobs::kTypes`). `Game::nearest_of` is `getNearestEntity` over
  `getEntitiesOfClass`: the two grids, a box, the conditions - and where there is none of those types anywhere
  (`type_counts_`, kept as an entity enters and leaves a grid) it is one test: a zombie looks for a golem, a
  villager and a turtle every ten ticks, and nearly never is there one.
- **Whether it sees its target** is asked once a tick of each target (`Game::sees`: `Sensing.hasLineOfSight` - the
  one last asked about is kept for the tick, in the `MobTick`).
- **The light, the sky, how hard a place is**: `brightness_of` (`getLightLevelDependentMagicValue` at its eyes),
  `sees_sky`, `bright_outside`, `monsters_burn` (the day's timeline: `gen::mobs::kBurnFrom`),
  `effective_difficulty` / `special_multiplier` (`DifficultyInstance` - with a chunk's inhabited time nought: it
  is not counted).
- **Line of sight** is `LivingEntity.hasLineOfSight`: `world::clip` from eye to eye, collision shapes, no fluid, not
  beyond 128. (`Sensing` remembers the answer for the tick, per target: not kept - the goals that are built ask
  once in fifty looks.)
- **A place to go** is `ai/random_pos.*`: `RandomPos`, `DefaultRandomPos`, `LandRandomPos` as pure functions with
  their draws handed in - ten tries, the best `getWalkTargetValue` (`Game::walk_target_value`, a column of the type:
  an animal's is grass below, 10, else the light; a monster's, the dark, comes with monsters). A mob with a home
  (a leash, a village's golem) and the places towards or away from something come with who asks for them.
- **Draws** come from the game's generator, in the form vanilla draws them and as often: `nextInt(bound)`,
  `nextFloat()`, `nextDouble()`. A draw skipped or made twice changes how often a thing happens, which is the one
  thing of a draw that can be compared. `canUse` is asked in vanilla's place in the order for the same reason.

## What a goal may do

Nothing that has one way in gets another: a mob hits through `Game::hurt` (`Mob.doHurtTarget` is one function,
`mob_attack`, over the tables of `combat.md` - with its class's part in it: a creeper's blow is nothing, a zombie
that burns sets alight), sets blocks through `Game::set_block` and `break_block`, shoots through `add_shot`
(`ranged_attack`: an arrow that is its shooter's and nobody's to pick up), blows up through `explode`, makes a mob
through `summon`'s way, is heard through `play_sound` / `entity_sound`, changes an attribute through
`change_attribute`, holds a stack through `set_mob_item`, and takes a target through `set_target` (`Mob.setTarget`:
`asValidTarget`). What a viewer is shown of a mind - `Mob`'s aggressive flag (`set_aggressive`), a class's own
values - is the entity's (`entity::Cold::monster`), written through `entity::Store::set_monster` like any
synchronized value; the tracker reads no mind.

## A class's own code

A mob class overrides more than `registerGoals`: `customServerAiStep`, `aiStep`, `tick`, `doHurtTarget`,
`hurtServer`, `mobInteract`, `finalizeSpawn`, its sounds, what it saves. `PORTED_MOBS` enters a class **with the
methods it declares**, each with a word for what was done about it - ported, a table, left out and why - and the
generator compares that with the class (as `gen_physics.LIVING_DECLARES` does for movement): a method nobody
entered stops it, and so does a version that adds one. The code of a class is `server/mob_<family>.cpp`
(`mob_animals.cpp`: love, breeding, food, wool, eggs, milk; `mob_zombie.cpp`; ...), reached by a bit of the type
(`gen::mobs::Mob::classes & mobs::kClassSheep`) - one bit test where a class has none.

What the engine asks of a class is a table, not a call: its navigation and its options, its maluses
(`setPathfindingMalus` in constructors), `getMaxHeadXRot` / `getMaxHeadYRot` / `getHeadRotSpeed`, its ambient sound
and interval, `removeWhenFarAway`, `getWalkTargetValue`, `getMaxFallDistance` - and, of an animal, its food (an
item tag), the type of its young, how large a young one is (`BABY_DIMENSIONS`), the registry its sounds are of.
Each of these is entered beside the class and held to the method it is read from (`gen_mobs._check_facts`) - so
are a skeleton's least ticks between two shots (`bow`: `getHardAttackInterval`, `getAttackInterval`) and what its
`getArrow` does to an arrow (`arrow`: an effect the arrow carries, or seconds alight).

How a class's own code is built (`mob_animals.cpp` is the model):

- **A hand on a mob** is `Game::on_interact` -> `interact_on` (`Player.interactOn`) -> what `Mob.interact` asks
  first (a name tag, the egg of its kind) -> `mob_interact`: one function, the classes of the mob from the
  nearest up, each `return super.mobInteract(...)` the next paragraph - then the item's own
  `interactLivingEntity`. Its answer is a `Used` (`InteractionResult`): `kSuccess` swings the arm for the others,
  `kSuccessServer` for the player too, `kConsume` and `kPass` for nobody. What a hand gives or takes is the
  inventory's ways (`consume`, `filled_result`, `hurt_and_break`): a creative player keeps what it held.
  The egg of its kind (`egg_on_mob`, `SpawnEggItem.spawnOffspringFromSpawnEgg`) makes a young one of an
  `AgeableMob` by its offspring (`getBreedOffspring`) and of any other by its class's `setBaby`, which
  `egg_on_mob` names class by class (Zombie and what extends it, Zoglin): a class ported later whose `setBaby`
  makes one young (Piglin's) is entered there, and nothing of `finalizeSpawn` is run for it. What the egg's
  components give it (`applyComponentsFromItemStack`) comes after: a class ported later whose
  `applyImplicitComponent` takes one (a wolf's variant, a frog's) is a case of `Game::take_stack_components`,
  which an egg on the ground asks too - and so, when they are ported, a mob's bucket (`MobBucketItem.spawn`).
- **What a class counts over minutes is a tick, not a count**: `inLove`, an age above nought, `eggTime` are kept
  as the pass over the entities in which they are over (`Game::next_pass()`), and asked for as the difference -
  an animal that stands costs nothing for being in love or about to lay. What happens when such a count is over
  is a heap (`growing_`, `laying_`), looked at as a pass begins. (Vanilla counts where an entity ticks; here one
  in a chunk that is loaded and does not tick is counted all the same.) Whether this tick's count is in is part
  of a result that is compared: a parent's age after it was bred is 5999 for the one whose `aiStep` is still to
  come in the pass, 6000 for one that has had it (`Game::breed`).
- **What a class counts over a second, and shows, is counted** (`own_step`: forty ticks of particles) - under the
  mind's `kOwnStep`, which keeps the mob awake for as long.
- **What a class is made as** where it spawns with nothing said (`finalizeSpawn`: a sheep's colour and a cow's
  variant by the biome, a sound variant drawn) is `finalize_animal`, before `Mob`'s part of `finalize_spawn` -
  of `/summon` without a tag and of a spawn egg, not of what a tag describes, and not of what is bred - and
  `finalize_monster` behind it. `finalize_spawn` is told why (`SpawnReason`: natural, a new chunk, a spawner, or
  another) where a class asks (a husk's camel husk is tried for one that spawns naturally).
- **Its sounds** are its type's (`ambient`), or - where its class takes them from a sound variant - a row of
  `gen::mobs::kSoundSets` by the variant it has and by whether it is young (`Game::sound_set`: the ambient
  sound, what it says when hurt and dying, when eating); a young one's voice is half as high again.
- **A table the game names** for what a mob gives while it lives - shears, an egg - is entered in
  `gen_mining.MOB_TABLES` and run by `Game::mob_loot`, which tells it what it asks of the mob (`loot_who`).
- **One mob that becomes another** is `Game::convert_mob` (`Mob.convertTo`, `ConversionType.SINGLE`: with `keep`,
  `ConversionParams.single(mob, true, true)` - what it holds and wears, and whether it picks things up). **One that
  becomes another by itself** (`ConversionTracker`: a husk under water) has its tracker behind its mind
  (`ConversionOwn`, by the class whose field it is) and its flag on the entity (`cold::kConverting`: the client
  shakes it); `Game::conversion_tick` runs where its class's `tick` runs it - `mob_after` for `Zombie.tick` ("super.tick();
  ... tick()"), `mob_before` for one that ticks it first - at rest too, and its tag is `write_conversion` and
  `monster_loaded`'s. A conversion into a type that does not think is left out, and its tracker does not run (a
  zombie's into a drowned). A tracker that ticks before its class's tick (`Skeleton.tick`) asks what the last tick
  left - a skeleton loaded from a chunk is in no powder snow then, and stops converting on its first tick, here as in
  vanilla.
- **What is neutral** (`NeutralMob`: an interface, so no class of a chain) keeps a `NeutralOwn` - until when it is
  angry, at whom - **first in the own state of the class that implements it**, and `Game::neutral_of` says where:
  a new neutral class is a line there (four: the enderman, the zombified piglin, the polar bear, the iron golem), and one in
  `forgive_dead_player`'s list and `neutral_type`'s - and where its class is no monster, its tag's two keys in
  `read_entity_tag`, `apply_entity_tag` and its own writer (a polar bear's: `write_polar_bear_tag`; an iron golem's, `write_iron_golem_tag`, with its `PlayerCreated`). Its anger is one function each: `update_persistent_anger` (where the class's `aiStep` or
  `customServerAiStep` calls it, and with the `stayAngryIfTargetPresent` it passes), `angry` (is it, now),
  `angry_at`, `stop_being_angry`, `forgive_dead_player` (a player's death: `player_dies`). The game rules it asks -
  `universal_anger`, `forgive_dead_players` - are as they are made. Its tag is `anger_end_time` and `angry_at`:
  `write_anger_tag` and `anger_loaded`, and `read_anger` in `save/entity_tags.cpp`. Where it begins is by how the
  mob came: 0 (the field's own) where no tag was loaded, -1 where one without the key was - `/summon`, which loads
  `{id}` with no tag given: `loaded_without_tag` -, and an egg's tag carries the 0 a fresh one saves (`neutral_type`). A target goal that is only after
  whom it is angry at (`this::isAngryAt`) is the selector `kSelectAngryAt` of its row.
- **Calling the others of its kind** (`HurtByTargetGoal.alertOthers`, and a class's own walk of the same box:
  `ZombifiedPiglin.alertOthers`) is `Game::alert_others`: the types it calls, the follow range across and ten blocks
  up and down from its block, each one there with no target set on whom it is after - and `grown_only`, a polar
  bear's `alertOther` (`!other.isBaby()`).
- **A goal of a class's own that is a vanilla goal with a method or two changed** (a polar bear's three) is a kind
  of its own in `GOALS` whose digest holds the inner class and the classes it extends, and in `kGoalOps` the shared
  functions with the one that differs - or the shared one asking `row.kind` where the difference is a line in its
  middle (`melee_tick`, `target_can_continue`, `nearest_target_can_use`).
- **A class whose `setTarget` or `hurtServer` is its own** has its part behind the one way: `Game::set_target` calls
  it after `Mob`'s (an enderman's: by whether it was *given* a target, not by whether that became one), and
  `Game::hurt` hands the hit to the class, which calls `hurt_living` (`LivingEntity.hurtServer`) where it says
  `super` (`enderman_hurt`, `shulker_hurt`, `silverfish_hurt` - whose goal is told it was hurt: what a class tells
  its goal is behind the mind with the class's state, `SilverfishOwn::look_for_friends`). What it changes that a thought reads from `MobTick::self` - its speed - is read again before the
  controls (`enderman_step`).
- **A mob that is elsewhere at once** (`Entity.teleportTo`: `snapTo`) is `Game::snap_mob` - not `/tp`'s teleport,
  which stops it. In a thought, `tick_living` moves on from where it is now, and what the thought reads of its
  place is set again (`moved` in `mob_enderman.cpp`).
- **What water hurts** is a fact of the type (`water_sensitive`, held to `isSensitiveToWater`), asked in `mob_after`
  - of one at rest too - by `Game::water_hurts`: in water, or in the rain at its feet or its head.
- **What keeps a mob beside its tag** (`requiresCustomPersistence`: an enderman that carries a block) is
  `Game::persistent(row)`: who is taken for being far away, and who counts for a category's cap, ask that.
- **What is said of a mob in the tick it is made** (`Mob.spawnAnim` right behind `addFreshEntity`: a spawner's mob,
  a silverfish out of its block) is `Game::entity_event_of_new`, not `entity_event`: a vanilla server shows a new
  entity there and then, this one with the tracker's next pass, and an event before that reaches nobody.
- **A goal that removes its own mob** does it behind the tick, not in the goal: the selector goes on with the mob's
  other rows, as vanilla's does with one that is discarded (`SilverfishOwn::merged`, taken in `mob_after`).
- **A mob that never moves** (a shulker: its `getDeltaMovement` is nought, its `setDeltaMovement`, `push` and `move`
  nothing) is a fact of the type (`gen_physics.NEVER_MOVES` -> `EntityPhysics::never_moves`, `phys::Kind`): its tick
  is that of a mob that stays where it is put - no travel, no push, no knockback (`Game::push`, `knockback`) - with
  its class's own tail behind it (`shulker_step`: can it stay, how far it is open by now), which one at rest has
  too. Whatever would put it elsewhere goes through its `setPos` (`shulker_set_pos`: the middle of a block - a
  summon, `/tp`, a piston, a load) or asks it to go (`shulker_teleport`: a lid). Its box is not its type's
  (`Game::box_of`, `size_of`: by the face it sits on and how far it is open), and its look control is its own
  (`ai::look_control_on_face`: the head turns about the line out of that face; the frames are JOML's arithmetic in
  floats, and where it looks from each of the six faces is compared with vanilla).
- **What a class does before and behind its tick** (`Creeper.tick`, `Monster.aiStep`, `Spider.tick`, `Mob.aiStep`'s
  sun) is `Game::mob_before` and `mob_after`, under one test of the type's classes - and of a mob at rest too.
  What a class counts tick by tick there (a creeper's `swell`) is behind its mind (`CreeperOwn`).
- **A class that moves in a way of its own** is ported with its mind: a spider is out of
  `gen_physics.OWN_MOVEMENT` (`WALL_CLIMBERS`), `phys::Body::climbs` is its `onClimbable` - the game sets it
  behind every tick from what the tick ran into (`spider_climbs`) - and what `LivingEntity.travel` does of it is
  `src/phys`'s.
- **A method that is ported in part** is entered `left out: <what is missing>`: what a monster picks up, a zombie's
  reinforcements and its drowning, lightning - each in its entry, and the type is "in part".
- **What a mob is made holding and wearing** is one path, `server/mobs/equipment.cpp`: `Game::populate_equipment`
  (`populateDefaultEquipmentSlots` - Mob's armour, then what the class adds or puts in its place: a zombie's weapon, a
  skeleton's bow, a wither skeleton's sword, a zombified piglin's gold), `Game::enchant_spawn_equipment`
  (`populateDefaultEquipmentEnchantments`, of the provider `mob_spawn_equipment`, read from the jar by
  `gen_mining.emit_enchantments`) and `Game::halloween_head`, each a branch by the class the mind is of, called from
  `finalize_monster` in the order its class's `finalizeSpawn` has them. A class that overrides one of them gets its
  branch there, and the draw order is the class's to the draw. What it drops is each slot's
  `entity::Cold::drop_chance` (`DropChances`: the tag's `drop_chances`), read by `loot::drop_death_loot`, the
  experience of it and a conversion. The date is the clock's, looked at as the game starts and once a minute
  (`Game::look_at_the_date`: `localtime_r` takes glibc's lock), never as a mob is made. A spawn egg's tag is put
  over what `finalizeSpawn` made, as `EntityType.create` has it: the rest of the tag is read first, its `equipment`
  and `drop_chances` are merged over what was drawn last (`Game::put_tag_equipment`, `CompoundTag.merge`: a slot it
  names is its stack over the drawn one, a slot it does not name keeps what was drawn). Only an egg meets both: a
  `/summon` with a tag and a spawner's entry with more than its id are not finished by `finalizeSpawn`.

## The Brain

A mob whose class makes a `Brain` has a mind like any other - the same navigation, controls and body - with no
goal rows and a brain behind it. The armadillo and the zoglin were built first; the rest are entered as below.

- **The engine is `src/ai/brain.hpp`**, pure, a port of `Brain`, `Behavior`, `OneShot`, `GateBehavior`,
  `ShufflingList` and `DoNothing` (`gen_brains.PORTED` holds each to its digest). `ai::brain_tick` is `Brain.tick`:
  memories that have run out are forgotten, the sensors whose turn it is look, every behaviour of an active
  activity that does not run tries to start, every one that runs ticks or stops. The game is its host
  (`BrainHost`, brains.cpp): what a kind's functions are, the draws, the time. Then the class picks its activity
  (`<Mob>Ai.updateActivity`: `ai::set_active_to_first_valid` over the generated list) and does what is its own
  (`Game::armadillo_step`, `zoglin_step`).
- **The order is a table**: behaviours by priority (a `TreeMap`), within a priority by activity in a `HashMap`'s
  order (`Activity.hashCode` is its name's: `kActivityBucket`), within an activity as they were added.
  `gen_brains.py` flattens that into one list of rows a brain (`kBehaviorRows`); a row runs when its activity's
  bit is set. Nothing of a brain is worked out at run time - which memory types it registers neither.
- **A behaviour is a row and a kind.** The row (`gen_brains.BRAINS`) is the expression that makes it, as the
  bytecode has it - `generate` compares the line of every activity - and what the port reads of it (`f`, `n`,
  `duration`, `memory`, `type`, `pre`, `finder`). The kind (`BEHAVIORS`, `kBehavior*`) is its class, by shape:
  `behavior` (a class of `Behavior`: `can_start`, `start`, `can_still_use`, `tick`, `stop` in `kBehaviorOps`, a
  duration drawn between its two bounds, an end tick), `oneshot` (`BehaviorBuilder.create`: its memory conditions
  as rows of `kConditions`, then one `trigger` - started and stopped in a tick), `nothing` (`DoNothing`), `gate`
  (`GateBehavior`, `RunOne`: its children are the rows behind it, drawn as `ShufflingList` draws - a float a
  child, kept sorted). What `BehaviorBuilder.triggerIf` asks first is the row's `pre` (`PREDICATES`). A behaviour
  that keeps something keeps it in the brain's bytes (`MoveToTargetState`, `BallUpState`: its size in the row).
- **Memories** are slots by a dense index a brain (at most 64: a word says which are present), a value of the kind
  its type has (`gen_brains.MEMORIES`: a flag, a number, a time, an entity's handle, a position tracker, a walk
  target, a damage source, a list of handles in the brain's own arena, the path's presence) and a time to live
  that counts down (`Long.MAX_VALUE` for one that stays - and for one that is absent, which is why "more than 75
  ticks left" holds of a memory that is not there). A handle that no longer resolves reads as vanilla's dead
  entity does to the behaviour that asks. **Sensors** (`SENSORS`, `Behaviors::sense`) have a rate (20 ticks unless
  the class says another) and a first delay drawn below it; the range their `TargetingConditions` look to is one for every mob in
  the game - the `FOLLOW_RANGE` of whichever mob's sensor looked last (`Game::sensor_range_`), as vanilla's static
  conditions are.
- **Where it is kept**: the `ai::Brain` record lies in the mind's bytes, behind what its classes keep
  (`own_offset(classes)`) and before the goal rows' states (there are none); `Mind::flags & kHasBrain` says so.
  `Game::make_brain` / `end_brain` with the mind. A mob with a brain asks it where a goal mob asks its goals:
  `target_of` (`Mob.getTargetFromBrain`: `ATTACK_TARGET`), `panicking` (`IS_PANICKING`), the ambient sound.
- **The steps of a brain to the engine are two behaviours**: `MoveToTargetSink` (the `WALK_TARGET` memory to the
  navigation, `ai::nav_create_path` / `nav_move_to`) and `LookAtTargetSink` (the look control). A behaviour sets
  memories; it does not steer.
- **Draws** come from the game's one generator, in the form and the place vanilla has them (a gate's shuffle, a
  duration, a sensor's first delay): what a draw decides is not the same number as on a vanilla server, and is
  compared as "did it happen".
- **What a brain saves** (`Brain.Packed`: the memories that have a codec - `kMemorySaved`) is the `Brain` compound
  of its mob's tag: `write_brain_tag` / `read_brain_tag` / `load_brain`, in the three places a class's own keys
  are written and read.
- **What an operator is told** (`brains`: `DebugBrainDump`, `Game::brain_dump`, the layout `cb::DebugBrain`): the
  name a debug screen gives an entity (`DebugEntityNameGenerator`: two words of its UUID's hash), its health, the
  active activities, the behaviours that run by their class's simple name (a gate as `RunOne: [child]`, an
  anonymous class as nothing), a line a memory, sorted - `-` for an empty one, ` (ttl: <game time>)` for one that
  runs out. The dump is built for every brain mob somebody sees while somebody asks, and told when its hash
  changes. Left as they are: a subscriber who comes is told a dump made then (vanilla: the last one told), and a
  damage source that is no entity's reads `DamageSource` (vanilla prints an object's address).

### Entering a mob with a Brain

"Entering a mob" below holds; in place of its step 3:

1. **Read `makeBrain`, the provider and the `<Mob>Ai` class** (`mcgen.py pseudo`): the sensors in the provider's
   order, every `init*Activity`, `updateActivity`, and each behaviour class a row names.
2. **A memory type that is new**: `gen_brains.MEMORIES`, by the kind of its value. **A sensor that is new**:
   `SENSORS` with its digest, its function in `Behaviors::sense` (brains.cpp).
3. **A kind of behaviour that is new**: its class's methods as functions (`behaviors_<family>.cpp`, or the mob's
   own file for an inner class of its `Ai`), declared in `struct Behaviors` (behaviors.hpp), a row of
   `kBehaviorOps` and the `static_assert` under it, entered in `gen_brains.BEHAVIORS` with its shape, its
   `requires` in the order the class asks, its duration, and the digest `generate` names. A one-shot returns what
   its trigger returns; a behaviour that may remove or make an entity reads its row again by slot.
4. **The brain**: an entry of `gen_brains.BRAINS` - the rows as the bytecode has them, `update` - and the class
   in `gen_mobs.PORTED_MOBS` with `brain`, every declared method with its word.
5. **Its own step** after `brain_tick` (`Game::brain_tick` calls it by class), and the hooks a brain needs of the
   rest of the game: what a hit sets (`HURT_BY` is the sensor's, an `ATTACK_TARGET` of who hurt it is the
   class's `hurtServer`), what its body may not do while it is in a state (`turn_body`, `self_of`).
6. **Compared** in the probe's `brain` part: the dump after each thing done to it - activities, the behaviours
   that run, the memories a step names, with names put as who they are to the step - and a walk tick by tick
   where a behaviour sets the walk target (a mob that stood, `MOVEMENT_SPEED` nought, until it wanted to go:
   its walk is the same walk on both servers, to the bit).

## What is shown, and kept

- **To viewers**: where it is and how turned (the tracker, as for anything), the head (`yHeadRot`), the flags.
- **To an operator who asks** (`debug_subscription_request`, `ServerDebugSubscribers.hasRequiredPermissions`): what
  vanilla tells (`Game::tell_minds`, behind the entities' ticks, in a game that stands too) - `goal_selectors`
  (every goal of the goal selector: priority, whether it runs, the class's simple name - so a row carries that
  name), `entity_paths` (`pathfinding.md`); `brains` of a mob that has one ("The Brain"). A value is told when it is not the one last
  told (`TrackingDebugSynchronizer.ValueSource`), to whoever sees the entity and has asked; an entity is
  registered anew - and told again - when a player comes to see it, and no more once one stops seeing it
  (vanilla's `registerEntity` / `dropEntity`, read off the count of who sees it: one who leaves as another comes
  in the same tick is not seen). One test a loop when nobody asks.
- **On disk and in a tag**: nothing of a goal or a path (vanilla saves none; a mob that comes back starts over).
  What vanilla does save is `Mob`'s and the class's - `PersistenceRequired`, `LeftHanded`, `CanPickUpLoot`, the
  home, love and anger, a brain's memories - and it is a key of the entity's tag: read in `read_entity_tag`
  (into `entity::Cold`, or into `EntityTag` for what is behind the mind: `in_love`, `egg_time`), put on the
  entity in `apply_entity_tag`, written by `write_cold_tag` (the chunk's bytes: only what is not what the type
  is made as) and by `saved_tags.cpp` (what `/data get` shows: every key vanilla writes). A mob that keeps
  something behind its mind and nothing else says so (`Game::has_own_tag`), or it would be saved without it.
- **A plugin's goal** is registered as the server's own: a kind is its functions and the size of its state, a row
  is added to a type; the selector does not know who entered a row (`docs/plugins.md`).

## Tests and probes

- **`tools/vanilla/mob_probe.py`**, by `compare.py mob_probe -k <part>`: bot A is an operator and subscribes, B
  acts, the game stands still but for the ticks a step asks for. Parts: `paths` (`pathfinding.md`), `walk` (a cow
  or a pig led by its food over each of 22 fixtures: where it is, how fast and how turned, tick by tick, as
  `/data get` prints it - the same to the bit on both servers), `goals` (what runs when: nobody about, wheat in
  a hand, the wheat put away, a hit, deep water, `NoAI` - the goals by name, and where the cow stands), `idle`
  (a herd of forty for six hundred ticks: how often a stroll, a look at a player, a look about, a sound - counts
  of what is drawn, the same when within a third: 108 / 113, 24 / 29, 114 / 95, 103 / 107 the day it was built -
  but the looks at a player, which are as many as cows strolled to within six blocks of one, 18 to 41 on one
  server from one recording to the next: held to having happened, and to no more than three times as often),
  then a part a family: `breed` (two cows fed - hearts, six hundred ticks of love - and their calf: the tick it
  is born in and the place, to the bit, both parents' ages; a parent that is fed again; a calf that follows; a
  calf led by wheat, tick by tick - a smaller body; a calf fed, and its forty ticks of sparkles; a golden
  dandelion; the egg of its kind on a cow), `farm` (a sheep shorn, dyed, the lamb of a red and a yellow one;
  how often twelve lambs eat in four hundred ticks; a chicken's fall tick by tick, and its egg in the tick it
  is due; milk, a mooshroom's stew and what shears leave of it; what spawns in a plain; a name tag), `fight`
  (a zombie: its goals, its walk to who hurt it tick by tick and the tick it hits in, a target that is given
  everything, a baby, a player on a fence post hit every twenty ticks, who it finds by itself and who not behind
  a wall, one that is hit calling another, the sun and a helmet; a husk: its goals, its walk to the hit and the hunger it gives - the
  effect's length as the player is told it -, the sun, and under water how far it has counted, the tick it shakes in
  and the tick it is a zombie, where, a young one's, a husk that does not think; a creeper: its walk, its swelling,
  the tick it is gone in and what the blast leaves of the player's health - to the float -, a fuse that burns back, a flint and
  steel, a charged one, the heads a charged one's blast leaves of what it kills - `-k fight -k heads` alone: of each
  of the five types, a baby zombie, two zombies, three kinds and two husks with a zombie in one blast, a husk, an
  uncharged one, a zombie a player kills beside one -, a cat; a spider: by day, its walk, a wall - how fast it rises - and a leap; a cave
  spider: its goals, its walk and the poison of its bite, a wall, and what a command makes of it with nothing said;
  a skeleton:
  its goals with a bow and without, its approach, the tick of its first arrow and how many follow, its melee,
  the sun, a wolf; a stray and a bogged: their goals, how soon and how often they shoot and the colour their arrows
  are shown in, a skeleton in powder snow - how far it has counted, the tick it shakes in and the tick it is a stray,
  where, with what -, a bogged shorn twice; a wither skeleton: its goals, what a command makes it with nothing said
  (its sword, its hit), its walk to the hit and the wither it gives, its burning arrows, a piglin it is after, the
  sun; a parched: its goals, its arrows; a zombified piglin - `-k fight -k piglin` alone -: its goals and tag, what a
  command makes it with nothing said and how angry, an egg's and how angry, a survivor in sight let be, its walk to who hurt it tick by tick with a golden
  sword, the target given everything, a baby's speed, one hit beside one of its kind and one twelve blocks above,
  one that comes later called in the window of the alert, anger from the tag that runs out: 10 steps, 0 differ, noise
  0, 2026-12-21; a polar bear - `-k fight -k polar` alone -: its goals and tag, made by a command and by an egg, an egg
  on one, a survivor let be by one alone, after her with a cub beside it - not fifteen blocks off, nor with the cub
  ten blocks from it -, its walk to who hurt it tick by tick until it touches her, the ticks it stands and growls in,
  the tick of its blow and its six, no swing, the target given everything, a grown one hit that does not run, a cub
  hit that runs and calls the grown one it is near - not a cub, nor one twelve blocks up; the grown one beyond half
  its follow range from B, so that only the call makes it angry -, a fox, anger that runs out in one that thinks and
  one that does not. What a draw decides is asked as whether it happened in a bound: whom it is after within 400 ticks,
  its attack within 21 of that, the goals five ticks on. 15 steps, 0 differ four times and with `--noise`, 2026-12-21), `brain` (what `brains` tells of a mob with a Brain after each thing done
  to it - the activities, the behaviours that run, the memories a step names: an armadillo with nobody about, led by
  what it eats and the way it comes tick by tick, with something undead beside it - the tick it rolls up in to the
  tick it is scared, a peek, the tick it unrolls in to the tick it is itself -, hit by a sword twice, in fire, two fed
  and their young one, a brush; a zoglin with nobody it may attack, a player it may - the sound, its arms, the hit -
  and its walk there tick by tick to the hit, the player given everything, a creeper and a cow, a baby, one that is
  hit: 18 steps, 0 differ, 2026-12-19), `end` (an enderman: with nobody about; stared at from nine blocks - the
  tick it is creepy in, its speed, that it stands, tick by tick -, the player looking away - its walk tick by tick
  to the hit -, given everything; one that was hurt, tick by tick, and its target dead; stared at from three
  blocks, an arrow, water - the trail, the puff, its health; the block it carries, as shown and as its tag has it,
  and what it leaves; twenty-five among dirt - how many take a block - and by day - how many put one down, none
  gone before its six-hundredth tick, one under a roof never: 12 steps, 0 differ five times over, 2026-12-21; a
  shulker: made off the middle of a block, by a wall and with the wall gone - the trail -, a player it is after -
  the shot nineteen ticks after it opened, the hit, its armor open and shut -, where its head looks from each of
  the six faces, one that is hurt shut - a blow, an arrow - and one that is hurt badly, a bullet after a player
  tick by tick, one that turns - down, then towards its target - tick by tick, one after nobody, one that is
  hit, a peaceful game, an arrow at one, an open shulker that a bullet hits - the other one, its colour: 13 steps, 0 differ,
  2026-12-21), `golem` (a snow golem: its goals; beside a cow - after none - and a zombie: the ticks of its snowballs
  from the start of its `RangedAttackGoal` and how many are heard; the snow it leaves; shears - the drop, the pumpkin
  shown and in its tag, a second time -; what a tag's `Pumpkin` says, byte by byte; its health in water tick by tick;
  the first snowball - where it is made, to the bit, and whether its speed and way are within what an uncertainty of
  twelve allows -; a wall between it and the zombie when a throw is due, gone 25 ticks later - the throws, by their
  ticks: 8 steps, 0 differ, and 0 with `--noise`, 2026-12-21; an iron golem: its goals, what it shows and its tag
  says; a creeper beside it - after none - and a zombie; six blows on an endermite that resists every throw - their
  ticks from the first, each within 7.5 and a whole number below fifteen more, not all the same, how many are
  heard -; one that resists none thrown up - its height, how fast it rises and whether it stands, tick by tick -;
  hurt by B, one not built and one built by a player - after B, angry at B, until when -; its cracks at each quarter
  and an ingot, whole and not; what a tag's `PlayerCreated` says, byte by byte, and an anger in its tag; one built
  of blocks - shown and in its tag -; under water - its air -; twelve hundred ticks where no village is - whether it
  strolled, whether it went back to a village: 10 steps, 0 differ, 2026-12-21. What
  a draw decides is counted or asked as "did it"; a step a stroll got into is played again). The other seven parts: 0 steps differ (2026-12-13) but for the paths of
  the mob that does not think yet (a horse); the paths of an iron golem: 0 differ, 2026-12-21 (of the two that are
  not its attack's, which of its attack and its walk towards the target asks first is drawn: compared is that one did).
- **...of a brain.** A dump names entities: a step puts the names it knows as who they are to it (`A`, `B`, `the
  cow` - the name `debug_name` makes of the UUID the client was shown) and says apart whether the mob's own name is
  the one its UUID makes. A memory that runs out is told with the game time it runs out at: left out. When a sensor
  has its turn is drawn (a first delay below its rate), so a step waits for what must come within the rate and a
  little, and says whether it came; which of two parents has the young one is drawn too (the other is a tick
  younger as a parent, or not). A walk is exact from the tick the mob is given its speed back.
- **What a probe must not take for a difference.** This server hands an entity the id of one that is gone, a
  vanilla server never: what is new is what was shown since a mark (`Watcher.added`), not an id unseen - and one that
  is gone may be another by the same id in the same tick (two husks that become zombies together: the second zombie
  has the first husk's id), so a mob that became another is found by its type, and what an arrow is shown as is read
  in the tick it is added (a later one may have its id). What is
  put out of the world (`tp ... -300`) dies there when ticks run, and what it drops is shown: items are counted
  near the plot. There is no `/data merge` here: a state a step needs is summoned with it.
- **...of a fight.** A monster is after a player at once, and by no draw, when it is summoned as one that player
  has hurt (`last_hurt_by_mob`, with `ticks_since_last_hurt_by_mob` not nought): `HurtByTargetGoal` draws nothing,
  `NearestAttackableTargetGoal` looks one time in five. Summon it `OnGround:1b`, in a game that is twenty ticks
  old: a `MeleeAttackGoal` whose first look finds no path - a mob in the air is asked for none - looks again
  twenty ticks of the game later, and strolls off meanwhile. **Two that touch are noise**: a player pushes what
  stands in it with every loop of a game that stands still, on both servers, so a walk is compared to the tick of
  the first hit (a mob's reach is longer than its box) and no further; hits again and again are compared with
  the player where nothing gets to it (on a fence post, the zombie beside it with no speed). What a player mends
  by itself it mends in its own ticks: the ticks of the hits are compared, not its health between them. A head's
  pitch before an attack has its LOOK flag is a draw (`LookAtPlayerGoal`); so is when an attack asks for its path
  again (`4 + nextInt(7)` ticks, then one tick in twenty) - a spider at a wall is held to how fast it rises, not
  to the tick it got there.
- **What is exact and what is drawn.** A path is exact. A walk is exact from the tick it begins. Which goal runs
  is exact where nothing is drawn before it (`TemptGoal`; that `FloatGoal` and `PanicGoal` start, not when the
  one jumps or where the other runs to) and `chance=True` where a draw gates it; which tick a mob thinks on is
  the parity of an id, so a step is compared where it ends. Summon with a tag: without one `finalizeSpawn` draws
  a follow range and a hand.
- **Recorded walks**: the probe's `walk` part (`compare.py mob_probe -k walk --keep <dir>`, then `mob_probe.py
  emit-walks`) -> `tests/unit/data/walks.bin` -> `Steering.ReplaysTheWalksAVanillaServerRecorded`
  (`tests/unit/walk_test.cpp`): the navigation, the controls and `living_move` replayed with no game - the test
  plays `TemptGoal`'s part (it asks the navigation every other tick and stops 2.5 blocks off), and the recording
  carries the mob's id, whose parity says which ticks those are (the probe summons until it is even). 26 walks,
  2049 ticks, every double by its bits: this is what holds `Steer`, the controls and following a path to vanilla -
  and, with a chicken's four (flat, a block to jump, off a drop of three, down stairs), what its class does to
  its fall (`phys::Kind::fall_kept`). The speed a mob is led at is its `TemptGoal` row's. No water: a mob that
  floats draws for every jump.
- **Unit** (`tests/unit/mind_test.cpp`): the selector over scripted goals (priorities, flags, a goal that may not
  be interrupted, a disabled flag, a stopped goal's flag held until the next look, a row that is left out), the
  head and the body's arithmetic, `random_pos` against its draws, a navigation that keeps the path it has;
  `ai::slow::` beside every shortcut. `tests/unit/brain_test.cpp`: the engine over a scripted brain - made idle with
  its sensors' turns spread, memories kept and run out, a behaviour that runs for its time, a one-shot asked every
  tick, activities that choose what starts, a gate that runs one of its children.
- **Scenarios** (run.py, "mobs that think"): they freeze the game and count ticks - a cow comes to wheat and
  stands, and an operator is told its goals and its path; a mob whose tag says `NoAI` hangs where it is put; a
  cow in deep water keeps itself up, one that is hit runs; a herd strolls, looks and is heard; two cows that
  are fed have a calf, and a survivor's wheat is used up (`animals_fall_in_love`); a calf follows, is kept young
  by a golden dandelion, comes of an egg (`a_calf_follows`); a sheep is shorn and dyed, and a red and a yellow
  one have an orange lamb; a chicken flutters down and lays; a cow is milked, a mooshroom shorn, a cow named;
  what an animal is and counts is there after a restart (`animals_are_kept`); a zombie comes and hits, lets a
  creative player be, finds one it sees, and a baby is there sooner (`a_zombie_comes_and_hits`); a husk's hit makes hungry, and
  under water it shakes and is a zombie on the tick (`a_husk_makes_hungry_and_drowns`); the sun
  (`the_sun_burns_what_is_undead`: and not a husk); a creeper is lit, swells, blows up, and its fuse burns back
  (`a_creeper_goes_off`); a spider goes over a wall (`a_spider_goes_up_a_wall`); a cave
  spider's bite poisons by the difficulty, and it is made as nothing (`a_cave_spider_poisons`); a stray's and a
  bogged's arrows, a skeleton that freezes into a stray on the tick, a bogged's mushrooms (`strays_and_boggeds`); a wither skeleton's
  sword, hit and burning arrows, a parched's weakening ones (`wither_skeletons_and_the_parched`); a skeleton draws and shoots,
  and has the goal of what it holds (`a_skeleton_shoots`); `monsters_are_kept`; an armadillo is told as its Brain
  has it, comes to a spider eye, breeds, gives a scute to a brush (`an_armadillo_thinks_with_a_brain`), rolls up at
  a sprint and at a hit, unrolls, runs from fire (`an_armadillo_rolls_up`); a zoglin fights a survivor and a cow,
  lets a creeper and a creative player be, a baby (`a_zoglin_fights`); `brains_are_kept`; an enderman is after who
  stares at it, stands, lets a creative player be, is elsewhere at an arrow and in water, carries a block
  (`an_enderman_is_stared_at`), and in the end is never out by day where one in the overworld is
  (`an_enderman_in_the_end_knows_no_day`); an endermite bites and calls its kind, lives two minutes, climbs out of powder
  snow (`an_endermite_bites_and_calls_its_kind`, `an_endermite_lives_two_minutes`,
  `an_endermite_climbs_out_of_powder_snow`); a silverfish that is hurt wakes what is infested about it, and one with
  nothing to do goes into stone (`a_hurt_silverfish_wakes_what_is_infested_about_it`,
  `a_silverfish_with_nothing_to_do_goes_into_stone`); a blaze charges and shoots three fireballs, falls slowly and
  rises to whom it is after (`a_blaze_charges_and_shoots_three_fireballs`,
  `a_blaze_falls_slowly_and_rises_to_whom_it_is_after`); a shulker sits on a face, is elsewhere with nothing to sit on, opens
  and shoots what finds the player, has its shell when it is shut (`a_shulker_sits_and_shoots`), and is kept with
  its bullet (`a_shulker_and_its_bullet_are_kept`); a snow golem throws at a zombie and not at a cow,
  from where and which way it throws, and not through a wall (`a_snow_golem_throws_snowballs_at_what_is_an_enemy`), leaves snow, gives its pumpkin to shears, reads its tag's
  `Pumpkin` byte by byte, and water hurts it (`a_snow_golem_leaves_snow_and_its_pumpkin_to_shears`), melts in a
  desert (`a_snow_golem_melts_in_a_desert`: a world made again with the flat biome of its `world.json`) and in the
  nether (`a_snow_golem_melts_in_the_nether`: on a stone beside a player who went there), and one
  without its pumpkin is kept (`monsters_are_kept`); an iron golem goes for a zombie and not a creeper, hits once a
  second for what its draw may take and throws what it hits up (`an_iron_golem_goes_for_what_is_an_enemy_and_not_a_creeper`),
  is angry at a player who hurts it unless a player built it - of blocks or by its tag's `PlayerCreated` - and
  throws her up by what she does not resist (`an_iron_golem_hurt_by_a_player_is_angry_unless_a_player_built_it`) -, cracks and is mended by an ingot and keeps its
  breath under water (`an_iron_golem_cracks_and_an_ingot_mends_it`), strolls where no village is
  (`an_iron_golem_strolls_where_no_village_is`), and one a player built and angry is kept (`monsters_are_kept`); `--slow`: a herd
  of a thousand with a player among them keeps the tick (1.0 ms a tick, all of the server's, a busy laptop).
  Unit: what a farm animal is shown as (`Tracker.AFarmAnimalIsShownAsWhatItIsOneOf`) and a monster
  (`Tracker.AMonsterIsShownAsWhatItsClassSays`, `Tracker.AnEndermanIsShownWithItsBlock`,
  `Tracker.AShulkerIsShownWithItsFaceItsLidAndItsColour`, `Tracker.ASnowGolemIsShownWithoutItsPumpkin`,
  `Tracker.AnIronGolemIsShownBuiltByAPlayer`), what shears and a hen give
  (`Loot.WhatAMobGivesWhileItLives`), a place away from something, a wall climber's navigation, a path that
  ends where the sun begins and one that is lent (`Mind.*`), a spider's rise up a wall
  (`Physics.ASpiderGoesUpWhatItRanInto`).
- **Speed**: `bench 'ai: idle'` (the engine's share of a mind with nothing to do: 27 M minds a second, 37 ns
  each, a busy i5-9300H - of a budget of 50 ns a tick with the game's share, which only a server with a herd
  far from every player measures: not measured), `'ai: walk'` (a cow led along a line: 1.3 M ticks a second,
  most of it the body's move), `'ai: paths'`. Against vanilla, `tools/vanilla/mob_perf.py` - the same herds on
  both under `/tick sprint` - is not built.

## Build order

Each step ends compared with vanilla and through `tools/check.py full`.

1. **Eyes.** *Done.* `debug_subscription_request` and `debug_entity_value` in `mcproto.py`
   (`debug_subscription_request()`, `read_debug_entity_value()`; the ids of `minecraft:debug_subscription` are in
   `static_ids.hpp`); `mob_probe.py` records what a vanilla server says of paths and goals; the path fixtures are
   recorded. Nothing of the server changes.
2. **The pathfinder.** *Done.* `gen_mobs.py` with `state_path.bin`, `ai/path*`, `walk_nodes.cpp`; `paths.bin` replays;
   `bench 'ai: paths'`.
3. **Steering.** *Done.* `phys::Steer`, `living_begin` / `living_move`, the controls, the ground navigation; the
   recorded walks replay.
4. **The mind in the game.** *Done.* `Mind`, the thought in `tick_living`, rest, the selector, `PORTED_MOBS` (the
   cow and the pig, "in part": what is left out is in their entries), the queries, despawn, ambient sounds, the
   debug values on this server; the goals that draw on nothing else - float, panic, tempt, stroll, look at a
   player, look around. `NoAI` stops moving.
5. **Farm animals.** *Done.* `Animal` (love, breeding, a baby follows, what is fed to a young one), `AgeableMob`
   (an age above nought, the golden dandelion), cow, mooshroom, pig, sheep, chicken; the hand on an entity
   (`interact.cpp`); variants and sound variants; a chicken's fall and its eggs. Each of the five is still "in
   part": leashes and footsteps (every mob's), a pig's saddle, a chicken's jockey, lightning, a brown
   mooshroom's flower, a stack made of a mob (`get` of its components: no path asks) - `gen_mobs.PORTED_MOBS` has
   each method with a word. Natural spawning is another area (`spawning.md`).
6. **Monsters**: *the core and the four that bring a mechanism are done* - the target goals
   (`NearestAttackableTargetGoal`, `HurtByTargetGoal`), melee, `mob_attack`, the sun; the zombie (a baby, what it
   is made with), the creeper (its fuse and its blast), the spider (the wall climber, out of `OWN_MOVEMENT`), the
   skeleton (a bow, goals that come and go) - each "in part": `gen_mobs.PORTED_MOBS` has every method with its
   word. Entered since: the husk (`ConversionTracker`: under water it becomes a zombie), the cave spider, the stray (and
   the skeleton's tracker that makes one), the bogged, the parched, the wither skeleton - every class below
   `AbstractSkeleton` and `Spider` there is - and the enderman (the first that is neutral, that teleports, that
   carries a block; no splash of water hurts it yet: no potion is thrown) and the endermite (a life of two
   minutes, `ClimbOnTopOfPowderSnowGoal`), and the shulker (the first that never moves, whose box and look are
   its own, and that shoots a projectile with a mind: `ShulkerBullet`), and the silverfish (goals that break and
   set blocks, one that ends its own mob), and the blaze (a class step behind its navigation's, a fall cut at the
   head of its tick - `gen_physics.FALL_KEPT_FIRST` - and a projectile of a new kind; `MoveTowardsRestrictionGoal`
   is a row that never runs until a mob has a home), and the zombified piglin (the second that is neutral, the first
   whose goals are `addBehaviourGoals` alone below `registerGoals`, and who calls its kind by a walk of its own),
   and the snow golem (the first that is no monster and has an aiStep of its own behind Mob's - `mob_after` is run
   of it too -, `RangedAttackGoal`, a target that is an `Enemy` - the types of a class that implement an interface,
   from the jar: a row's `of` -, an environment attribute: `SNOW_GOLEM_MELTS` as a dimension's flag and a list of
   biomes; the game rule `mob_griefing` it asks is not there, as it is made, on), and the iron golem (neutral and no
   monster, as the polar bear; a target row's `not` - "&& !(target instanceof Creeper)" -, a class's
   `doPush`, `MoveTowardsTargetGoal`, and the goals that ask a village - `MoveBackToVillageGoal`,
   `GolemRandomStrollInVillageGoal`, both RandomStrollGoals, draw as vanilla's do and are answered where no village is
   in one place, `sections_to_village` in goals_idle.cpp: there are no points of interest; `DefendVillageTargetGoal` is
   a row that never runs, as nobody keeps gossip). A goal that ends in
   `RangedAttackMob.performRangedAttack` (`RangedAttackGoal`, `RangedBowAttackGoal`) calls `Game::perform_ranged_attack`,
   which calls the class's own: a mob entered with one of them has a class in `gen_mobs.RANGED_ATTACKERS` that ported
   it, or the generator stops (a witch, a wither); and the polar bear (an animal that is neutral and eats nothing - `food:
   "nothing"` -, three goals of its class's own as kinds, a synchronized value of its own kept with a monster's bits,
   a herd all cubs after the first). *To do*: the rest of the
   goal mobs by family (the drowned, the stray and the other classes of these four first: each is a class entered,
   a row or two, and what its class overrides), each navigation kind with its first mob; and of these four what is
   left out - what a mob picks up, a zombie's conversion into a drowned, a
   zombie's reinforcements and doors (`BreakDoorGoal`: a row that comes and goes),
   `SpearUseGoal`, `MoveThroughVillageGoal`, `RemoveBlockGoal`.
7. **Brains**: *the engine and the two first mobs are done* - `ai/brain.hpp`, `gen_brains.py`, the sensors, 22
   kinds of behaviour, `brains` told to an operator, a brain's memories in its tag; the armadillo (an animal's
   brain: idle, tempted, in love, a young one's following, panic, and its own - rolling up, the scute, the brush)
   and the zoglin (a fight: `StartAttacking`, the walk to its target, `MeleeAttack`, `HoglinBase`'s blow and
   throw) - each "in part": `gen_mobs.PORTED_MOBS` has every method with its word. *To do*: the other 19, from
   the simplest ("Entering a mob with a Brain") - the hoglin (the zoglin's family, with `Animal`), the camel and
   the sniffer, the goat and the frog (jumps: `LongJumpToRandomPos`), the axolotl and the tadpole (water), the
   piglins (items, anger); villagers and the warden are areas of their own.

## Entering a mob

What a mob type needs before it thinks, in the order that keeps every step compared (the farm animals were entered
so; `gen_mobs.py` stops at whatever is missing):

1. **Read every class of its chain below `Mob`** (`mcgen.py pseudo <class>`; its chain: `mcgen.py data entities
   '^minecraft:<type>$' --field class`). Not from memory, and not from another version.
2. **Its movement.** A class of `gen_physics.OWN_MOVEMENT` is not moved, and gets no mind before it is: port
   what it does to its body (a factor of `phys::Kind`, as a chicken's `fall_kept`), take it out of the set, and
   record walks of it (`mob_probe.py walks()`, then `compare.py mob_probe -k walk --keep <dir>` and `mob_probe.py
   emit-walks`: `walk_test.cpp` replays them).
3. **Its goals.** A kind that is new: its class's methods as functions (`goals_<family>.cpp`, `Goals` in
   `goals.hpp`, a row of `kGoalOps`, the `static_assert` under it), entered in `gen_mobs.GOALS` with its flags,
   what it declares and the digest `generate` names. A draw in the form and the place vanilla has it; a delay
   through `ai::adjusted_tick_delay`; after anything that may make or remove an entity, the row again by slot
   (`t.row`: `mob_attack` and `ranged_attack` set it, and it is `kNone` when the mob is gone). What a row's
   constructor is given goes into `GoalRow` through `gen_mobs.row_of` - a class it names (`types`), a selector
   (`SELECTORS`: a word of the port for a lambda or a field), its numbers.
4. **Its classes**, each in `gen_mobs.PORTED_MOBS`: the rows of `registerGoals` as the bytecode has them, every
   declared method with its word, and the facts it says of itself. A method that is not done is `left out: why`.
5. **Its own code**, `server/mob_<family>.cpp` ("A class's own code"): what it counts, what a hand does to it,
   what it is made as, what it saves (three places: `read_entity_tag`, `write_cold_tag`, `saved_tags.cpp`), its
   synchronized values (`gen.ENTITY_DATA_CLASSES`, the tracker, `mcproto.py`'s reader).
6. **The scenarios that used it as something that stands**: a type that begins to think strolls, panics, floats
   and is heard (`grep "summon <type>" tests/integration/run.py`: give them `NO_SPEED`, or another type).
7. **Compared**: steps in the probe part of its family (a monster's: `fight`, with what "...of a fight" above
   says of making one exact) - what nothing draws exactly, what a draw gates as "did
   it happen" or as a count (`ABOUT`) - until `compare.py mob_probe -k <part>` says 0 steps differ, and
   `--noise` says the server agrees with itself; then
   scenarios in run.py for what a client sees, a line in a restart scenario for what is kept, unit tests for a
   new table or packet value.
8. **Said**: its row of `docs/status.md`, its entry of `site_areas.MOBS_PART` (or `MOBS_DONE`), `roadmap.py`,
   and this file where building it showed the design to be otherwise.
