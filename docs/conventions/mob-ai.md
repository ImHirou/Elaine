# A mob's mind

**Built: all that a mob thinks with** - the path search and the navigation (`pathfinding.md`), steering, the mind in the
game, goals, a fight, the Brain (`mob-brains.md`) - and the mobs that `docs/status.md` names (its Mobs row says of each
what it lacks). The rest are entered by family from here. Whoever enters the next: "Entering a mob", at the end. This is
the plan the port is written by, from the 26.3 jar: what a mob thinks with, in which order, where that is kept, and how
it is held to vanilla. A part that is built keeps its paragraph as its rule; what building it shows to be otherwise is
changed here in the same commit. Beside it: `pathfinding.md`, how it finds its way and follows it; `mob-brains.md`, the
mobs whose class makes a `Brain`; `physics.md`, how a body moves and what is heard of it as it goes; `spawning.md`, that
a mob comes by itself, what a group makes of it, and the zombie a hurt zombie calls.

## What vanilla has

- **90 entity types are a `Mob`.** 66 register goals (`registerGoals`: two `GoalSelector`s, one for what it does and
  one for whom it is after), 21 make a `Brain` (allay, armadillo, axolotl, breeze, camel, camel husk - the camel's -, copper golem,
  creaking, frog, goat, happy ghast, hoglin, nautilus, zombie nautilus, piglin, piglin brute, sniffer, tadpole,
  villager, warden, zoglin), 3 have neither (bat, ender dragon, giant) - the first and the last have a mind all the same:
  a row with no goals; a bat's `step` is all it thinks. A tadpole has a fish's goals beside its Brain, a happy ghast goals once
  its Brain is over.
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
`gen_mobs.PORTED_MOBS`. All have, but the ender dragon, which has a tick of its own (`end.md`); a type that is new with a version falls and
is pushed until then. Custom mobs are not planned.

## Where things are

| Where | What |
|---|---|
| `src/ai/` | the engine, pure (`pathfinding.md` has its other files): `mind.hpp` (`Mind`: what `Mob` keeps that its AI reads and writes; `Self`: what it reads of its body), `selector.hpp` (`GoalSelector`'s algorithm), `control.*` (the four controls, and what swims smoothly), `navigation.*`, `random_pos.*`; `brain.hpp` and `long_jump.hpp` are `mob-brains.md`'s |
| `src/server/mobs/mobs.cpp` | the game's side: `think` and `think_at_rest`, a mind made and ended with its entity, who is near, line of sight, despawning, the ambient sound, what an operator is shown - and `Mob`'s part of a fight: its target (`set_target`, `target_of`), whom it may attack, who hurt it, its reach, its blow (`mob_attack`), how hard a place is. Whose turn it is, is `tick_living`'s (server/entities/physics.cpp) |
| `src/server/mobs/goals.hpp`, `goals_*.cpp` | a kind of goal as plain functions, by family (`goals_idle.cpp`: what is after nothing, and the table of every kind; `goals_animals.cpp`: breeding, a young one's following, a sheep's eating; `goals_blocks.cpp`: what wants a block; `goals_doors.cpp`: what breaks a door; `goals_target.cpp`: the target selector's - `TargetGoal` and the classes of it; `goals_attack.cpp`: melee, a creeper's swelling, a leap, a bow, keeping away, the sun; `goals_weapons.cpp`: a crossbow, a spear; `goals_water.cpp`: what swims; `goals_tame.cpp`: what is tame; `goals_village.cpp`, `goals_raid.cpp`: a village, a raid; `flying.cpp`: a stroll in the air); what a mob's classes keep behind its mind (`AnimalOwn`, `CreeperOwn` ...) |
| `src/server/mobs/mob_<name>.cpp` | what a class does of its own - what it counts, what a hand does to it, what it is made as, a goal that is an inner class of it: a file a mob or a family. `mob_animals.cpp` has what is every animal's, `mob_monsters.cpp` what is every monster's; which has what is in `docs/layout.md` |
| `src/server/mobs/` `ageable.cpp`, `equipment.*`, `pickup.*`, `interact.cpp` | an age, and how large anybody is now; what a mob is made holding and wearing; what it takes of what lies by it, and what a dispenser puts on whom; the right button on an entity: `handleInteract`, `Player.interactOn`, `Mob.interact` and what comes before a mob's own answer (a name tag, the egg of its kind), an item's `interactLivingEntity` (a dye) |
| `src/server/mobs/item_use.cpp` | what a mob uses in a hand: "What a goal may do" |
| `src/server/mobs/brains.cpp`, `behaviors.hpp`, `behaviors_*.cpp` | a Brain and what it does: `mob-brains.md` |
| `src/server/mobs/class_hooks.*`, `own_states.hpp`, `own/`, `tools/mcgen/mobs/` | how a family of mobs hooks itself in from files of its own: "A class's hooks" |
| `tools/mcgen/gen_mobs.py` | path types, a state's, the maluses of a type (`pathfinding.md`); `PORTED_MOBS` and `GOALS`, each held to the bytecode -> `mobs.hpp`: rows, a bit a ported class (`kClass*`), and what a class says of itself - its navigation (`NAVIGATIONS`), its food, its young, its sounds, how large a young one is. (`gen_brains.py` has the brains, `gen_steps.py` what is heard of a type as it goes, whether it thinks or not) |
| `tools/vanilla/mob_probe.py` | the probe: "Tests and probes". `mob_perf.py`, the comparison of speed, is not there |

## The tick, in vanilla's order

One mob's whole tick before the next mob's, in the order of `Game::tick_entities` (creation: `EntityTickList`) -
what a mob does to another within a tick comes out differently in another order, and no pass over "all minds" or
"all goals of a kind" is made for speed. `Game::tick_living` of a mob that has a mind, with what it follows:

```
despawn_check                 Mob.checkDespawn - before the chunk is asked whether it ticks, as ServerLevel.tick has it
(a chunk that does not tick: nothing more - and it is no older)
mob_before                    what a monster's class, or a sniffer's, does before the rest of its tick: Creeper.tick (its fuse -
                                and its end), Sniffer.tick (its seed), Monster.aiStep's updateNoActionTime (in the light it
                                counts itself idle faster, a raider anywhere)
phys::living_begin            Entity.baseTick and LivingEntity's: the fluids, the fire; aiStep down to the velocity cut-off
ambient sound                 Mob.baseTick: a draw in 1000 against a count that goes up from minus the class's interval
what it uses in a hand        LivingEntity.updatingUsingItem (mob_use_tick)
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
                                tick: "A class's own code") - then mob_after, of a class that has something there and
                                of whoever may pick something up: Mob.aiStep's burnUndead (#burn_in_daylight: a draw
                                a tick in the light) and what lies by it (pick_up_loot), then what its class does
                                behind its tick (Spider: is it at a wall; a husk's drowningTracker - it may be
                                another now, and gone; a horse mends, grazes,
                                comes down from its hind legs)
every 5th tick: control flags Mob.tick: updateControlFlags (Game::update_control_flags: of who carries or is carried)
```

- **`checkDespawn`** is part of a mind: it is what sets `no_action_time` back (a player within 32 blocks), and a
  stroll is not begun by a mob that has not been near one for 100 ticks. In peaceful what is not allowed there
  goes; a mob that
  is not persistent goes at once beyond its category's `despawn_distance`, and by one draw in
  800 a tick after 600 ticks beyond `no_despawn_distance` (`gamedata` `categories`). What is summoned for a test is
  `PersistenceRequired`.
- **`tickCount`** is asked of `Game::tick_count(row)`, whenever that is: nought until its first tick begins, with that
  tick in it from there on (`Entity.commonTick` counts before anything of the tick), and between two ticks, or in a pass
  that has not come to it yet, the number of the last. So a mob that is hurt before its first tick is hurt at nought - to
  `HurtByTargetGoal`, whose own `timestamp` begins at nought too, by nobody: it lets that be, as in vanilla. (In its own
  turn: `tick_count_in_turn`, a subtraction from `Mover::born`, the pass its first tick is in.) A player has a turn in the
  pass as well, where it came into the level (`Mover::order`): a mob that came after it finds it a tick older.
- **Where a chunk does not tick nothing of a mob counts** (`Entity.commonTick` is behind `inEntityTickingRange`):
  `Game::passed_by` has every stamp of it go along with the pass that goes by - `Mover::born`, so whatever goes by
  `tickCount` (who hurt it last, the seed a sniffer digs for, an effect that lasts for ever); an age,
  love, a hen's egg. A stamp that is new goes along there too, or it runs on: what is counted down in a tick waits by
  itself. (Whoever ages is moved by something: a `static_assert` in `ageable.cpp`.) Nothing rests in such a chunk, or it would be passed
  over and not come by: whoever does is up again as the chunk stops (`tend_chunks`). A time of the world's goes on, as in
  vanilla.
- **The id** is the network id (`slot + 1`): which of two mobs thinks on even ticks is another draw here than
  there, and nothing more.
- **A tick is cut around the mind**, as a projectile's is around who is in its way: `phys::living_tick` becomes
  `living_begin` and `living_move`, and `living_tick` stays their sum with no input - what the recordings of
  `physics.md` replay, and what moves a type that has no mind.
- **What a thought does to its mob's body it does to the entity** (`ents_.vx` ...: a leap sets its velocity, a
  blow that throws back slows it, thorns throw it): `tick_living` writes the velocity its base tick left into the
  table before the thought and reads it back behind it. And a thought may make entities - an arrow, a calf, what a
  kill drops: nothing `tick_living` holds by reference across `think` is used behind it (`Mover* mvp`, the row by
  the slot again).
- **A mob at rest** has `mob_before` and `mob_after` with its thought alone too (`think_at_rest`), where its class or
  what it may pick up asks for them: a creeper that stands swells, the sun finds a zombie that stands, a sniffer digs
  where it stands.

## Mind and body

- **A goal that goes somewhere asks `t.way()` and `t.goer()`**, never `t.mind.nav` and `t.self`: `Mob.getNavigation` and
  `getMoveControl` are those of what the mob sits on where it steers that (`riding.md`, "Who steers"). `t.self` is where it
  is, looks from and hits from. What a class does in its constructor (`setCanFloat`) and `AvoidEntityGoal` have its own.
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
  Of a mob that a command has turned (`/rotate`, `tp ... facing`) it does nothing for one tick (`kLookHeld`: `Mob.disableLookControlThisTick`, 26.4).
  `JumpControl`: a wish that lasts one tick. `BodyRotationControl`: the body follows `yRot` while the mob moves,
  and the head once that has been still for ten ticks. **A mob that a command turned** (`/rotate`, `/tp ... facing`:
  `Game::force_set_rotation`, `look_at` -> `kLookHeld`, `Self::look_held`) is let be in its next tick: neither its look control ticks
  then nor does its move control turn it (`Mob.isLookControlActive`).
- **A control of a class's own** is a case of `Game::think` or `turn_body` (a shulker's look, a camel that gets up before
  it goes, a frog that keeps its head up while its tongue is out: `look_control(.., keeps_pitch)`), or a fact of its type:
  `SmoothSwimmingMoveControl` is `ai::smooth_swim_control`, for a class whose entry has `smooth_swim` - the five numbers
  its constructor hands it, held to the bytecode. That one never goes back to waiting: whether a mob wants to go anywhere
  is `ai::move_control_idle`, never `move_op == kMoveWait`. (`smooth_look`, `move_control`, `look_control`: `physics.md`, "What swims";
  `fly_control`: `pathfinding.md`, "What flies".) **Any other is a hook** - `move_control`, `look_control`, `jump_control` -, and a class
  that makes one of its own and has no hooks stops the generator (`OWN_CONTROLS` has those that `think` knows).
- **`NoAI` is a mind that is not asked, and no travel** (`isEffectiveAi`): such a mob has its goals - an operator
  is told of them, none running - is heard (`Mob.baseTick`) and may be gone for being far away, and is never asked
  what it wants; and it is not moved (`phys::living_stay`): it stays where it is put, in the air too, burns and is
  hurt, and a hit throws it nowhere. So of every `Mob`, thinking type or not. (A scenario that wants a mob to
  stand and be thrown gives it no speed instead: docs/testing.md.)
- **A class that moves in a way of its own** (`gen_physics.OWN_MOVEMENT`: what swims or flops; `FLIES`) is moved from the day every
  class of its type is in `PORTED_MOBS`, and stays where it is put until then: nothing is taken out of those sets by hand
  (`physics.md`, "What flies", "What swims").
- **At rest, with a mind.** A mob that stands is not ticked in full (`physics.md`), and that stays: a tick of `think`
  alone (`Game::think_at_rest`) - despawn, the ambient sound, the selectors, the controls, the body's rotation. It is
  woken, and the rest of that same tick run, when the mind gives an input that moves (`getInputVector`: `xxa^2 + yya^2 +
  zza^2 >= 1e-7`), jumps, counts a jump's delay down, turns `yRot`, or has a class that counts something down this tick
  (`kOwnStep`). A head that turns wakes nothing. `tick_order_` carries a bit for "at rest and thinks" (`kAsleepThinks`),
  so the pass looks nothing up for what does neither. (What it reads of its body - on the ground, in water - it still
  reads from its `Mover`: a thought that touches the mind alone is `bench`'s to ask for.)
- **How large it is now** is asked of `Game::size_of(row)` (width, height, eyes) and `box_of(row)`, of anybody: a
  player's pose, a shulker's lid, a young one, a camel that lies, a sniffer that digs, a goat in the middle of a leap.
  The body the physics moves and the one a path is looked for with is `kind_of(slot, row)` - also where the path is made
  anew because a block changed (`paths_near`). `kInfo[type]` is the type's, and right in three places: what a summon
  wakes and what a change of a block may reach, which want an upper bound, and what is asked before there is an entity
  (`EntityType.getSpawnAABB`). A body that is built for the physics takes its size by `phys::resize`. **One predicate
  says that a body is another than its type's**, `Game::has_own_size(row, cold)`, and `size_of_ageable` which: a class
  whose size goes by what it does is entered in those two - and where a thought of its own changes it, in `resizes` of
  `tick_living`, which reads the size again behind the thought. `is_small` is another question, whether it is a baby:
  its voice, a brain's `isBaby`. What changes a size in the middle of a thought tells the rest of the thought
  (`Behaviors::set_pose`, `camel_size_changed`, `sniffer_to`), and one that grew is moved to where it fits
  (`Game::grown`: `fudgePositionAfterSizeChange`).
- **What holds it still** (`Camel.refuseToMove`: one that lies, or is on its way down or up) is
  `phys::Body::holds_still`, set by the game at the top of its tick and again behind its thought, which may change it.
- **What its search for a path goes by for the length of the search** (`Mob.onPathfindingStart`: a sniffer in water or
  on fire does not mind water) is `Self::search_malus`. The search alone reads it: `random_pos` and the navigation go on
  asking `malus`, as vanilla's do.
- **How its jump differs** (`Sniffer.jumpFromGround`: one that jumps while it all but stands is pushed a tenth of a
  block ahead) is a field of `phys::Steer`, set by the class's step (`pushes_off`).

## Who dozes

Ours, and by an option alone (`mobs.awake_within`, `docs/config.md`; off, as vanilla has it, unless somebody says how far): **a mob at rest that is
further than that from every player is not asked what it wants.** What a tick of the pass does with it is what it does with an armor stand
that rests: it reads the list's entry and goes on (`Game::doze`: the entry loses `kAsleepThinks`, `Mover::dozes` is its place in
`dozing_`).

- **Only from rest** (`may_doze`, asked where `think_at_rest` would be): so nobody stops in the middle of a way, in water it has to keep itself up in, in
  the air, on a lead or on somebody's back, and no state of a mind is left half done - it is what it was, and goes on from there. What never rests,
  what flies and what swims, never dozes. Nor does anybody for a hundred ticks (`kStaysAwake`, `Mover::awake_until`) after it was made or
  something woke it. What a mob does of itself in its own thought does not count as that (`tick_entities` puts `awake_until` back): a mob that strolls now and then
  would never doze.
- **Who ends it.** Whatever wakes a body (`Game::wake`: a hit, a push, a block beside it, a lead, a teleport, its chunk that stops ticking) ends
  it too: it has its whole tick again. What reaches a mind and leaves the body alone says **`Game::stir(slot)`**: `set_target`, a noise it hears
  (`mob_hears`, `tell_mob`), a bell, what a piglin or a hoglin tells the others, who it is to walk to. A new way for one mob, a block or a
  command to write in another's mind says it too - and says it only where it writes: two that look into each other's minds with every tick would keep each
  other awake for ever.
- **Who never does** is `keeps_awake`, asked as one would doze and with every look at one that does: who has a target (a brain's is in its memory: `brain_target`);
  what is tame, free to follow and has its owner in the level (`FollowOwnerGoal` puts it beside them from any distance); a raider for as long as it is of
  a raid, on or stopped; and of whom something has to come to its end by its own tick, `under_way`.
- **`under_way` and `go_on`**: a fuse that is lit, an endermite's two minutes, a trap, a trader's llama - and a class's hooks `under_way` (is there anything?) and `goes_on` (one
  tick of that and nothing else): a wither that gathers its strength, a warden that comes up - and with its mind any that would go down again -, a trader whose
  time runs out, a zombie villager that is cured, a vex. A class that counts down something without which it would be there for ever, or could never be hurt, has both.
- **Who comes near** is looked for by turns (`tend_dozing`): each of them once in twenty ticks at the least - where few doze, more often -, by the chunk it is in
  (`Near::awake`, of the same cells as `despawn_check` asks: a chunk, never a distance - so a mob is awake at least as far as was said). Who
  watches and who is dead count.
- **What goes by the clock goes on**: an age, a hen's egg (`growing_`, `laying_`), whatever is a stamp of its ticks - it is not `passed_by`, for its chunk
  ticks. **It may be gone as ever**: the same turn counts the ticks that have passed since the last look (`Dozing::looked`: never a fixed number) onto
  `no_action_time` and asks `despawn_check` for as many draws at once, or the caps would be full of those nobody sees. What else a class counts in its tick waits.

**`mobs.think` off** is the same list with everybody on it: a mob still has its mind - what its class keeps, a villager's offers, a
horse's temper, lies there and is saved from there -, and nothing asks it. `tick_living` moves its body as if it had had its thought and wanted nothing
(`thinks`), and all that is a mind's is passed over: what its class does before and behind its tick, the sun, what lies by it. Two things go on: it is idle for
every tick (`idle_for`: what hovers never rests, and would fill a cap for good), and what is `under_way` (`go_on`: it does not rest before that is over). Who comes by a
clock of its own and would never leave does not come (`tick_custom_spawners`, `skeleton_trap_at`): a new one of these asks `has_.think` too. (`NoAI` is another
thing: such a mob is not moved at all, and is never idle.)

Tested by `tests/integration/scenarios/features.py`. A server's own account of its ticks (`--debug`) says how many doze.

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
  A class mask is a `mobs::ClassMask` - three words of sixty-four bits, a class's bit by the order it is entered in (a new
  class takes the next) - wherever it is held or passed (`own`, `is_a`, `own_offset`, `OwnState`, a local). With more
  classes than it has bits the generator stops and says what to change (`gen_mobs.CLASS_WORDS`). No mask is saved or sent: it is what this build calls a type's classes, nothing more.
  A tick with nothing to do must not go and read it: what such a tick would ask is a bit of the mind's first
  line (`Mind::bits`: `kInLove` - `BreedGoal.canUse` is one test for an animal that is not in love - and
  `kOwnStep`, which stands for one tick too when a tag gave a love beside an age: `AnimalOwn::love_ends`). What a class
  **shows** is not the mind's: a variant, a sheep's wool, whether it is a baby are the
  entity's (`entity::Cold`), set through setters that mark them dirty (`set_variant`, `set_wool`, `set_age`).
- **A mind does not move while entities tick**: a goal may make a mob (a baby, a reinforcement) and with it a mind;
  minds are in blocks, an append moves none of them.
- **Rows move** (`projectiles.md`: "a hit may move rows"). A goal works on a `MobTick` - the game, the slot, the
  row, the mind - and after anything that may create or remove an entity (`hurt`, `add_*`, `remove_entity`,
  `set_block` of something that drops) asks for its row again by slot, and may find that its mob is gone.
- **Whom a mind refers to is a handle** (`entity::Handle`), resolved when used: a target, a parent, a partner.
  `isAlive()` is "resolves, and is not dying". What a tag or a chunk names is an `entity::Ref`, or a UUID that
  `Game::entity_with` finds: never a walk over `ents_.uuid`. While a chunk's entities are read none of them is in the level
  (`Game::read_from_`): what is looked for at that moment (`angry_at`) is not found among them, as in vanilla.
- **Who hurt it, and with what**, is not the mind's: `LivingEntity.lastHurtByMob` with the tick of its own it was set
  at (`Vitals::by_mob`, `by_mob_tick`: what `HurtByTargetGoal` asks - forgotten after a hundred of its ticks or when
  that one is dead, which `Game::last_hurt_by_mob` answers when asked: nothing counts, and a player that has come back
  from its death since the hit is dropped too, `Player::back_pass`) and `lastDamageSource` with its stamp (good for 40
  ticks: what `PanicGoal` asks, by the tag `#panic_causes`) are `entity::Vitals`' - a player has them too, a wolf asks
  its owner's - written by `Game::hurt` (`hurt_by_mob`: `resolveMobResponsibleForDamage`), which also sets
  `no_action_time` to nought (`mind_hurt`). A tag gives them (`last_hurt_by_mob`, `ticks_since_last_hurt_by_mob`), and
  `/data get` shows them. `Vitals::by_mob` is an `entity::Ref` - the UUID, and the handle it was last found by
  (`Game::referred`) -, so one that comes back, or whose chunk comes later, is the one: written by
  `Game::hurt_by_mob`, read by `Game::last_hurt_by_mob` alone. Ask `by_mob_tick` first where the answer may be known
  by it (`hurt_by_can_use`): a lookup is a hash and two cache misses.
- **Its target** is the mind's (`Mind::target`, a handle), and has one way in and one out: `Game::set_target`
  (`Mob.setTarget`: none that it may not attack - `can_attack`: no ghast, no player in a peaceful game or who cannot be
  hurt, nothing invulnerable or dead, for an illager no villager's child, for what is tame not its owner; a creeper is never
  after a goat) and
  `Game::target_of` (`Mob.getTarget`: asked anew every time - a target that has died, gone, or been given everything is
  none).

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
  (One that may not be interrupted says `"kept": True`: a bit of `ai::SelectorRow`.) What making it
  does to the mob (a `FloatGoal` sets the navigation's `canFloat`) is its `made` in C++.
- **In C++ a kind is plain functions and a state** (`server/mobs/goals.hpp`): `can_use`, `can_continue` (none:
  `can_use`), `start`, `stop`, `tick`, over a `MobTick`, its row and its own state - a POD behind the mind, laid out by
  the size each kind says (`GoalOps::state_size`), zeroed when the mind is made. One table by kind (`kGoalOps`), one
  indirect call a goal that is asked. Goals of a family share a file; a goal that is an inner class of a mob is in that
  mob's file. The table of every kind (`kGoalOps`) is at the end of `goals_idle.cpp`: a kind of another file gives the
  size of its state as a constant of `Goals` (`kBreedState`).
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
- **A row that comes and goes** - a class that adds or removes a goal while it lives (`AbstractSkeleton`'s bow or melee
  goal by what it holds, a zombie's `BreakDoorGoal`, that of keeping away from players: a stray cat's, an ocelot's until it trusts) - is a row of the type all the
  same: entered as `late` beside its class (held to the constructor that makes it), laid behind the type's other goal
  rows - which is where `addGoal` puts what is added later - and a bit of the mind says that it is not there
  (`Mind::absent`: not asked, not told to an operator); taking it away stops it first (`Game::remove_goal`:
  `GoalSelector.removeGoal`). **One function of the class changes it, with whatever else changes then.**
  `Game::reassess_weapon`: as it is made, read from a tag, and with every `setItemSlot`, of whichever slot
  (`onEquipItem`: `equipment_changed(.., set)`) - what only wore, broke or was used up where it is, is none: a helmet
  the sun wears does not begin the drawing of a bow anew. `Game::set_can_break_doors`: the flag, the navigation's
  `can_open_doors` and the row, as it is made, read from a tag, and over from the zombie it was converted from; it asks
  the row whether it is so already, for a tag's reader has set the flag by then.
- **A class of a kind is a kind** where it declares a method of `Goal` (`ZombieAttackGoal`, `Spider$SpiderAttackGoal`,
  the anonymous `AbstractSkeleton$1`: each entered with its own digest and `MeleeAttackGoal`'s), and its functions
  are the base's with the row's kind asked where they differ. What an operator is told of a goal is
  `Class.getSimpleName` - of an inner class the name behind the `$`, of an anonymous one nothing (`goal_told`).
- **A path a goal asks for in its `canUse`** (`MeleeAttackGoal.path`, `AvoidEntityGoal.path`) is kept in its state
  until its `start`, which follows in the same look of its selector - and may be the navigation's own
  (`createPath` answers with the path it has), which the goals that stop for this one would give back:
  `ai::nav_lend` in `canUse`, `ai::nav_take` in `start` (`pathfinding.md`).
- **A goal that wants a block** (`MoveToBlockGoal`: `goals_blocks.cpp`) says of itself a `BlockGoal` (`goals.hpp`):
  which block it wants, by its state alone (`wanted`), what must be about it (`fits`), how far it looks (`range`: less
  than that to each side), from which level, and how near is there (`accepted`); its speed and `verticalSearchRange` are
  the row's (`speed`, `n`). Its state begins with a `MoveToBlockState`, its `can_use` is made of `next_start_tick` and
  `find_nearest_block`, its others end in `move_to_block_can_continue`, `_start` and `_tick`. The search is vanilla's
  box, ring by ring - after the palettes of the sections it reaches into were asked whether they name such a block; a
  chunk that is not loaded is asked nothing. A zombie's on a turtle's eggs is one (`RemoveBlockGoal`, whose
  `canUse` is its own), a cat's two (`mob_felines.cpp`), a turtle's two, a fox's berries, a drowned's beach - and a strider's to lava, which has `MoveToBlockGoal`'s (`move_to_block_can_use`), asks for its way every
  twenty ticks (`recalculate`: `shouldRecalculatePath`, a fox's and a turtle's too) and goes into the block and not on it
  (`itself`: `getMoveToTarget`). `wait` is `nextStartTick` where that is no draw (a cat's: forty looks). What another class overrides
  besides becomes a field of `BlockGoal` with it.
- **A goal left out** is entered as left out, with why (`"left_out": "<why>"`; there is none at present): its row is there and
  never runs, `roadmap.py` stops unless `site_areas.MOBS_MAY_LACK` names it with why, and nothing is
  silently missing.

## What a goal may ask

- **Players near.** `getNearestPlayer` walks every player there is, and `checkDespawn` asks it of every mob every tick.
  Here the players within two chunks of a chunk are found once a tick a chunk that asks (`Game::players_near`: one walk
  over the players, kept for the tick however many mobs of the chunk ask, or until a player comes, goes or enters
  another chunk: `forget_near`), and whether any is within eight: no player within two chunks is no player within 32
  blocks, and most mobs most ticks are answered by an empty list. A question of a range of 32 blocks or less
  (`nearest_player`) looks at that list, with vanilla's test on what it holds - the nearest by `distanceToSqr`, the
  first of two as near; a longer range, and a mob that may be gone for being far, walk the players. (Counts kept as a
  player's chunk changes - the design's first word - are what comes if the walk shows in a profile.)
- **The living near** are `push_grid_`'s (and `still_grid_`'s, until every type moves): `getEntitiesOfClass` is a box
  over it (`push_grid_.for_each` over the cells the box touches, no list made) and a test of the type - its own type
  where a goal asks for "its class" (`BreedGoal`, `FollowParentGoal`: the classes that are built are a type each),
  `gen::mobs::Mob::classes` where it asks for a class several types share. How far beyond its box a search of either
  grid has to look is `physics.md`'s ("Who touches whom"). Items are `item_grid_`'s. The nearest is the nearest; of two
  as near, the first the grid gives, where vanilla has the first of its sections - as `pushEntities` differs.
- **Whether it may be a target** is one function for everybody (`Game::can_target`: `TargetingConditions.test`): the
  range times `getVisibilityPercent` (sneaking, invisible, a head that is worn - a skull to a skeleton, a zombie's head,
  a creeper's, a piglin's to a piglin and a brute) and never under 2, line of sight; of a fight (`Targeting::combat`) also `can_attack`. An armor stand that
  is invisible or a marker is nobody's (`canBeSeenByAnyone`). An ally is none (`Game::allied`: its team's, whose it is, and an illager is an illager's
  where neither is of a team, `AbstractIllager.considersEntityAsAlly`: `gen::mobs::kIllagers`; `records.md`, "Teams").
- **The living of a class** - whom a `NearestAttackableTargetGoal` of `IronGolem.class` is after, whom an
  `AvoidEntityGoal` keeps away from, whom a `HurtByTargetGoal` calls - are a row's `types`: the entity types of that
  class, from the jar's chains (`gen::mobs::kTypes`). `Game::nearest_of` is `getNearestEntity` over
  `getEntitiesOfClass`: the two grids, a box, the conditions - and where there is none of those types anywhere
  (`type_counts_`, kept as an entity enters and leaves a grid) it is one test: a zombie looks for a golem, a villager
  and a turtle every ten ticks, and nearly never is there one. A class that is most of what there is (`Mob.class`,
  `LivingEntity.class`) is no list of types but an option of the row (`kOptMobs`, `kOptLiving`), looked for by
  `Game::nearest_where`, which `nearest_of` calls (a `LookAtPlayerGoal` of neither a player nor of those has `types` too: a strider's
  of its own kind); so is a class whose hits a `HurtByTargetGoal` lets be
  (`Raider.class`: `kOptIgnoreRaiders`).
- **Whether it sees its target** is asked once a tick of each target (`Game::sees`: `Sensing.hasLineOfSight` - the
  one last asked about is kept for the tick, in the `MobTick`).
- **The light, the sky, how hard a place is**: `brightness_of` (`getLightLevelDependentMagicValue` at its eyes: with
  the dimension's ambient light in it, so that the end is a quarter bright where there is no light at all),
  `sees_sky`, `bright_outside`, `monsters_burn` (the day's timeline: `gen::mobs::kBurnFrom` - in the overworld alone),
  `effective_difficulty` / `special_multiplier` (`DifficultyInstance` - with the chunk's inhabited time, `Chunk::inhabited`; by the
  overworld's clock everywhere, and by a full moon where there is no other). What of these is
  the dimension's own: `dimensions.md`, "What of a dimension is its type's".
- **Line of sight** is `LivingEntity.hasLineOfSight`: `world::clip` from eye to eye, collision shapes, no fluid, not
  beyond 128. **Whose eyes**: each one's own, `size_of(row).eyes` over its feet, and so of every look at somebody - by
  its type's a calf behind a wall one block high is seen. (`Sensing` remembers the answer for the tick, per target: not
  kept - the goals that are built ask once in fifty looks.)
- **Which block a state is of**: `gen::block::kX` is a *state*, the default one of its block, and
  `world::block_of(state)` is a block's number. "Is it honey" is `block_of(state) == block_of(gen::block::kHoneyBlock)`;
  the number against the state is never so, and nothing says that it is wrong. A set of blocks from a tag is a list of
  numbers (`kSnifferDiggable`).
- **A place to go** is `ai/random_pos.*`: `RandomPos`, `DefaultRandomPos`, `LandRandomPos` as pure functions with their
  draws handed in - ten tries, the best `getWalkTargetValue` (`Game::walk_target_value`, a column of the type: an
  animal's is grass below, 10, else the light; a monster's is the dark). Who has a home (`ai::Self::home_radius`: who is on
  a lead, or gave itself one by `Game::set_home`: `leashes.md`) has its way bent towards it, by two draws more a try, and goes to no place outside it. Whether a place is one to stop at is asked of the navigation, `ai::nav_stable_destination(nav, blocks, pos)`:
  what swims has other places than what walks. The form without a `Nav` is the ground's, for a long jump's landing
  alone.
- **Draws** come from the game's generator, in the form vanilla draws them and as often: `nextInt(bound)`,
  `nextFloat()`, `nextDouble()`. A draw skipped or made twice changes how often a thing happens, which is the one
  thing of a draw that can be compared. `canUse` is asked in vanilla's place in the order for the same reason.

## What a goal may do

Nothing that has one way in gets another: a mob hits through `Game::hurt` (`Mob.doHurtTarget` is one function,
`mob_attack`, over the tables of `combat.md` - with its class's part in it: a creeper's blow is nothing, a zombie that
burns sets alight), sets blocks through `Game::set_block` and `break_block` - and shows the cracks of one it is at
through `destroy_block_progress(row, ..)`, as a player's mining does -, shoots through `add_shot` (`ranged_attack`: an
arrow that is its shooter's and nobody's to pick up), blows up through `explode`, makes a mob through `summon`'s way, is
heard through `play_sound` / `entity_sound`, changes an attribute through `change_attribute`, is made with a stack
through `set_mob_item` and is given one in the world through `equip_in_world` (what is put on is heard), and takes a
target through `set_target` (`Mob.setTarget`: `asValidTarget`). `Game::hurt` may make a mob - a zombie that is hurt
calls another, one that is infested lets a silverfish out -: a row held over it is asked for again, like one held over
anything that makes or removes. What a viewer is shown of a mind - `Mob`'s aggressive flag (`set_aggressive`), a class's
own values - is the entity's (`entity::Cold::monster`), written through `entity::Store::set_monster` like any
synchronized value; the tracker reads no mind.

**What a mob does to the world** asks the game rule first where vanilla does: whoever breaks or changes a block `g.mob_griefing_`, and what a
mob's hit spares without it is `spared_by_rule`. A blast of a mob's is `Blast::interaction = Blast::kMob`.

**What it uses in a hand** is `server/mobs/item_use.cpp`: any mob, any item. A goal or a behaviour begins it (`mob_start_using(row, mind,
hand)`), ends it (`mob_stop_using`) or lets go of it (`mob_release_using`: a crossbow has a tick more); its tick is the mob's, at rest too
("The tick"). For how long: `Mind::use_ticks`. Whether: `mob_uses(row)`, which is the flag it shows.

- **A crossbow**: `RangedCrossbowAttackGoal`, or the behaviour `CrossbowAttack`. The class has the hooks `ranged` (which ends in
  `Game::perform_crossbow_attack(t, 1.6f)`), `charging` and `non_melee`. It loads what its other hand holds, and a plain arrow out of
  nowhere - of a `Monster` alone.
- **A spear**: `SpearUseGoal` (a zombie, a husk, a zombified piglin), or `SpearApproach`, `SpearAttack`, `SpearRetreat` with the four memories
  the brain's entry names in `memories`. A mob's reaches half as far as a player's and needs a fifth of the speeds. How fast somebody
  comes on is `known_speed`, noted only while a spear is held out (`note_known_speed`). Whose mount charges faster than it walks:
  `Goals::charge_speed`.
- **What it eats or drinks out of a slot at once**: `Game::mob_consumes(slot, equip_slot)`, and what that does to it, however it came to it,
  `Game::mob_consumed` (`items/eating.cpp`: a chorus fruit takes a mob elsewhere). The first item about it that a goal wants is
  `Game::first_item_in` (`pickup.cpp`).

## A class's own code

A mob class overrides more than `registerGoals`: `customServerAiStep`, `aiStep`, `tick`, `doHurtTarget`, `hurtServer`,
`mobInteract`, `finalizeSpawn`, its sounds, what it saves. `PORTED_MOBS` enters a class **with the methods it
declares**, each with a word for what was done about it - ported, a table, left out and why - and the generator compares
that with the class (as `gen_physics.LIVING_DECLARES` does for movement): a method nobody entered stops it, and so does
a version that adds one. The words of what is heard of it as it goes (`playStepSound`, `getStepSound`, `getSwimSound`,
`playSwimSound`, `nextStep`, `getMovementEmission`) are `"engine"`: `gen_steps.py` has them by class for the whole jar
(`physics.md`, "What is heard of it"). The code of a class is `server/mobs/mob_<name>.cpp`, reached by its hooks (below) or, of
the mobs that were ported first, by a bit of the type (`gen::mobs::Mob::classes & mobs::kClassSheep`) - one test where a class
has none.

What the engine asks of a class is a table, not a call: its navigation (a class of one that nobody entered in
`NAVIGATIONS` stops the generator) and its options, its maluses (`setPathfindingMalus` in constructors),
`getMaxHeadXRot` / `getMaxHeadYRot` / `getHeadRotSpeed`, its ambient sound and interval, `removeWhenFarAway`,
`getWalkTargetValue`, `getMaxFallDistance` - and, of an animal, its food (an item tag), the type of its young, how large
a young one is (`BABY_DIMENSIONS`; of a class without, `("half",)`), the registry its sounds are of. Each of these is
entered beside the class and held to the method it is read from (`gen_mobs._check_facts`) - so are a skeleton's least
ticks between two shots (`bow`: `getHardAttackInterval`, `getAttackInterval`) and what its `getArrow` does to an arrow
(`arrow`: an effect the arrow carries, or seconds alight).

### A class's hooks

A mob is entered **by family, in files of its own**; what is left to touch of the shared ones is little. A family
`wolf` (its name is in `tools/mcgen/mobs/__init__.py`, `FAMILIES`) has:

| File | What |
|---|---|
| `tools/mcgen/mobs/wolf.py` | its tables, under the names `mobs/__init__.py` lists: `CLASSES` (an entry is `PORTED_MOBS`'s), `GOALS`, `BRAINS`, `BEHAVIORS`, `SENSORS`, the digests of whatever else its C++ is a port of (`HELD`), and `emit(j)`: tables of its own, in `namespace proto::gen::mobs::wolf` |
| `src/server/mobs/own/wolf.hpp` | what its classes keep behind their mind: structs that may be zeroed, and `MOBS_OWN(Wolf, WolfOwn)` for each; one that is more than plain data (the stacks a piglin carries, a warden's anger) is destroyed with its mind (`end_own`). `own<WolfOwn>(mind, mobs::kClassWolf)` is where it is. Nothing includes it but `own_states.hpp` |
| `src/server/mobs/mob_wolf.cpp` (and more: `src/server/mobs/*.cpp` is built whatever it is called) | `struct Wolf; template <> struct ClassCode<Wolf> { static ... };` - a friend of `Game`, as `Goals` is -, `constinit const ClassHooks kHooksWolf = {...};`, `constinit const GoalOps kGoalOps<id>`, `constinit const BehaviorOps kBehaviorOps<id>` and the functions by name of `behaviors.hpp` (`kSensorFn<id>`, `kPreFn<word>` ...). What was entered and is nowhere does not link |
| `tests/integration/scenarios/wolf.py`, `tools/vanilla/mob_steps/wolf.py`, `tests/unit/mobs/wolf_test.cpp` | its scenarios, its steps of the probe, its unit tests |

- **`"hooks": True`** in a class's entry says that `server/mobs/class_hooks.hpp` asks it: a function pointer for each place
  where vanilla calls a method that a class overrides. A type's hook is that of the nearest class of its chain that has one. A hook that is missing is
  added: a line in its group, one where vanilla calls the method.
- **The hooks**, by the group each has in the header, which says of every one when it is asked, what it answers and what is `super.`:

| Group | Hooks |
|---|---|
| its tick, in its order | `before`, `acts`, `immobile`, `self`, `step`, `brain_ticks`, `move_control`, `look_control`, `jump_control`, `controls`, `turn_body`, `body` (what the rest of its tick goes by, set ahead of "super."), `jumped` (`jumpFromGround`, behind `LivingEntity`'s), `after`; ours: `under_way`, `goes_on` ("Who dozes") |
| how it swims, how it goes (`physics.md`) | `swims`, `wants_to_swim`; `goes` |
| what is heard of it | `ambient`, `hurt_sound`, `volume`, `ambient_interval`, `sound_source` (`getSoundSource`, where it goes by more than the type: whatever plays an entity's sound asks `Game::sound_source(row)`) |
| what it hears (`game-events.md`, "A mob that listens") | `ear`, `can_hear`, `heard`, `told` |
| whom it is after | `can_attack`, `seen_as_enemy`, `ally`, `sees`, `set_target`, `neutral`, `anger_ends` |
| its blow | `attack`, `attack_sound`, `attack_box`, `blocked_by_item`, `ranged`, `non_melee`, `charging`, `disables_blocking` |
| a hit on it, and its end | `invulnerable`, `vulnerable`, `ignores_explosion`, `hurt`, `actually_hurt`, `hurt_by`, `knockback`, `spear_proof`, `fell`, `struck`, `die`, `drops_first`, `drops`, `experience`, `removed` |
| where it is, and who is about it | `teleports`, `walk_value`, `solid`, `brightness`, `breathes_water`, `freezes` (of a class that says it by its state: a type that always does has its bit in `gen::damage::kEntity`), `stays`, `persists`, `despawn`, `sleeps`, `seen`, `touched`, `pushable`, `push`, `pushes`, `pushed` |
| how it is made, how large it is | `made`, `finalize`, `equip`, `size`, `size_to_be`, `scale` |
| its young | `set_baby`, `aged`, `may_love`, `may_mate`, `bred`, `can_breed`, `offspring`, `born`, `egg_used` |
| its tag, its egg, its bucket | `loading` (what it reads **ahead of** "super."), `loaded`, `write`, `components` (`applyImplicitComponents`: what the stack it is made of says of its class), `to_bucket`, `from_bucket` |
| tame (`taming.md`) | `tamed`, `wants_to_attack`, `flies_to_owner` |
| a hand on it, what it eats | `interact`, `eats`, `use_item`, `consumes`, `named` |
| what it takes up and wears | `replaces`, `wants`, `picks_up`, `pickup_reach`, `can_hold`, `preferred_weapon`, `pick_up`, `inventory`, `slots` (the stacks of its own that `/item` reaches), `other_equipment`, `dispenser_slot`, `can_use_slot`, `saddle_sound`, `equipped` (what a class makes of what it holds or wears: run where the equipment is found to have changed, `Game::equipment_changed`) |
| who rides and leads it (`riding.md`, `leashes.md`) | `ridden`, `boarded`, `got_off`, `can_jump`, `jump`, `open_screen`, `can_be_leashed`, `leads`, `pulled` |
| what an operator is told | `debug`: the one value a class registers beside Mob's, and the subscription it is of (one of `Game::kOwnDebug`) |

- **A `pick_up` says `Game::item_picked_up(row, lies)`** at the place in its class's `pickUpItem` where vanilla calls `onItemPickup(entity)`:
  Mob's own behind `equipItemIfPossible`, a fox's behind what it splits off and spits out. It is an advancement's of whoever threw the item,
  and nothing else.
- **What a hook has to know of the game**: `mob_interact_shared` is "super.mobInteract(..)", for a class whose hand goes on behind it.
  `turn_body` of a class whose `aiStep` turns its body (a squid) only notes where the tick began and says that it did it, and `after`
  calls `ai::body_rotation`: vanilla's order is `aiStep`, then `tickHeadTurn`. A class whose `size` may be wider than its type says so
  whenever it grows (`Game::grew_wider`), and `scale` has the seats of who rides it go with its size. What a constructor says and a tag without the key does not (`setPersistenceRequired`) is taken back in
  `Game::loaded_without_tag`; a tag that says anything replaces the whole `Cold`.
- **A mob whose goals change with its life** (a happy ghast, a sulfur cube) gives them up and has them anew by `Game::remove_goals` and
  `Game::register_goals`, one row by `Game::remove_goal`; a goal that is kept in no field is entered with the method that adds it
  (`"setVariant()"`: a rabbit's). For the part that is a Brain's: `mob-brains.md`.
- **The classes that were there before** (`PORTED_MOBS` in `gen_mobs.py`) are asked for by a bit where a hook is asked for
  first. They stay as they are; what is said of them below holds for a class with hooks too - only where it is written differs.
- **`"reads": {method: [its lines]}`**, in an entry: a method no table here answers (`getWalkTargetValue` with an `if`), because
  a hook does - held to the lines the hook was written from. **`"registers": [lines]`**: a `registerGoals` that is more than
  `addGoal` after `addGoal` (a goal in a local, a flag taken off one), whose `goals` somebody read out of it. **`"sizes": {field:
  text}`**: its `*_DIMENSIONS`, where its `size` hook answers.
- **`"saves": [keys]`**: what of its tag its `loaded` reads; `"times"`: those of them that are game times (moved to the other
  clock with who crosses). `write` puts them back.
- **A goal of its own** is an entry of its `GOALS` as those of `gen_mobs.GOALS` are; what its constructor is given goes into the row
  by `"fields": {"speed": "speed", "distance": "f0", "interval": "n", "prey": "types"}` (its parameter: a field of `GoalRow` - `speed`,
  `speed2`, `f0` .. `f2`, `n`, `types`, `items`), or as another kind's does by `"as": "AvoidEntityGoal"`.
- **`SELECTORS = {"Wolf.PREY_SELECTOR": "kSelectWolfPrey"}`**: whom a goal of it takes and nobody else (`"selector"` of the goal's
  parameters), as `bool kSelectFnWolfPrey(const Game::MobTick& t, u32 who)` in its own file. A `HurtByTargetGoal` may have one, too:
  whose hit it lets be. One that asks for nothing but types is `"only": ["sheep", ...]`; `"memory": 300` is `setUnseenMemoryTicks`.
- **More that an entry may say** is documented at the head of the classes in `gen_mobs.py`; of what came with the families: `stroll_interval`,
  the `flags` of a goal, the `kinds` of a target, `nav_says`, `food_lines` (an `isFood` that asks something first), `"offspring": "nothing"`
  (`getBreedOffspring` returns null), `own_sounds` (a sound set with sounds of its own), and of a goal's kind `told`, the name an operator is
  told it by where one jar class is two kinds here.
- **What it shows** (`SynchedEntityData`) needs no field and no line in the tracker: `ents_.set_shown(row, ed::wolf::kInterested,
  1)`, `shown`, `set_shown_flag`, `set_shown_uuid` (`gen::shown`: every value of a mob class that no older field is for, by its
  accessor, with its default). A value that is not what it was is told to whoever sees the mob, and to whoever comes to.
- **A size of its own** (`size`) is asked of a mob that has an `entity::Cold`; what it shows makes one, and a class that is of
  another size as it is made makes one in `made`. It is asked anew behind `before` and behind its thought, and its body is of that
  size for the rest of the tick.
- **An effect a class gives itself in its thought** (an illusioner's, an axolotl's) goes through `Game::add_own_effect(row, effect)`.
- **A hook is handed a row, and a row moves**: with whatever makes or removes an entity (an arrow, a drop, a kill) every row and
  every reference into the `Store`, the `Mover`s and `entity::Cold` may be another's. Ask again by slot or by handle.
- Every sound and every particle has its name (`gen::sound::kEntityWolf...`), whether anything uses it or not.

How a class's own code is built (`mob_animals.cpp` is the model):

- **A hand on a mob** is `Game::on_interact` -> `interact_on` (`Player.interactOn`) -> what `Mob.interact` asks first
  (a name tag, the egg of its kind) -> `mob_interact`: one function, the classes of the mob from the nearest up, each
  `return super.mobInteract(...)` the next paragraph - then the item's own `interactLivingEntity`. Its answer is a
  `Used` (`InteractionResult`): `kSuccess` swings the arm for the others, `kSuccessServer` for the player too,
  `kConsume` and `kPass` for nobody. An advancement hears of the first three (`player_interacted_with_entity`, said by
  `on_interact` alone), with the stack as it was before the click - and with none where vanilla's answer is
  `withoutItem()`: whoever returns that sets `Game::without_item_`. What a hand gives or takes is the inventory's ways (`consume`, `filled_result`,
  `hurt_and_break`): a creative player keeps what it held. The egg of its kind (`egg_on_mob`,
  `SpawnEggItem.spawnOffspringFromSpawnEgg`) makes a young one of an `AgeableMob` by its offspring
  (`getBreedOffspring`; nothing of one that is never young) and of any other by its class's `setBaby` (Zombie and what extends
  it, Zoglin; of a class entered by family the hook `set_baby`: a piglin's), and nothing of `finalizeSpawn` is run for it. What the egg's components give
  it (`applyComponentsFromItemStack`) comes after: a class whose `applyImplicitComponent` takes one (a wolf's variant, a
  cat's and its collar) has the hook `components`, or is a case of `Game::take_stack_components` if it was there before; an egg on the
  ground asks that function too - and so does a mob's bucket (`MobBucketItem.spawn`: `server/items/mob_buckets.cpp`). It gives the stack's name and custom data as well, and knows nothing of the
  egg's own tag, which is loaded over it (below).
- **What a class counts over minutes is a tick, not a count**: `inLove`, an age above nought, `eggTime` are kept as the
  pass over the entities in which they are over (`Game::next_pass()`), and asked for as the difference - an animal that
  stands costs nothing for being in love or about to lay. What happens when such a count is over is a heap (`growing_`,
  `laying_`), looked at as a pass begins: who has waited since it was entered - where its chunk did not tick the pass it
  is due in goes along (`passed_by`: "The tick") - is entered again. Whether this tick's count is in is part of a result
  that is compared: a parent's age after it was bred is 5999 for the one whose `aiStep` is still to come in the pass,
  6000 for one that has had it (`Game::breed`).
- **What a class counts over a second, and shows, is counted** (`own_step`: forty ticks of particles) - under the
  mind's `kOwnStep`, which keeps the mob awake for as long.
- **What a class is made as** where it spawns with nothing said (`finalizeSpawn`: a sheep's colour and a cow's variant
  by the biome, a sound variant drawn) is `finalize_animal`, before `Mob`'s part of `finalize_spawn` - of `/summon`
  without a tag and of a spawn egg, not of what a tag describes, and not of what is bred - and `finalize_monster` behind
  it. What every mob draws there - how far it follows, which hand it uses - is `finalize_spawn`'s own. `finalize_spawn`
  is told why (`SpawnReason`: natural, a new chunk, a spawner, or another) where a class asks (a husk's camel husk is
  tried for one that spawns naturally). How old one that is made young is, `Game::baby_start_age(type)` says
  (`AgeableMob.getBabyStartAge`: a sniffer is two days from grown, any other one). **A stack with components that a
  class is made with** is made anew each time, never a `static`: a patch is a number of its thread's own store
  (`item::Patches`), and each dimension has a thread (a leader's ominous banner: `mob_vindicator.cpp`).
- **An animal that is never young** (`AgeableMob.canBeABaby`: a frog) may have an age below nought all the same - the
  young one of a herd is drawn of it too - and is only not to be bred for it. "Is it a baby" is `Game::is_small`, or
  `can_be_baby` beside the age, never `age < 0` alone.
- **What a class does as it is named** (`Vindicator.setCustomName`: Johnny) is `Game::mob_named`, called where a name
  tag names. One that a tag names reads its own key behind the name, and that wins.
- **When it is heard next** is put off by a class's interval through `Game::reset_ambient_sound` alone: what hurts it does so
  (`Mob.playHurtSound`), what trades with it, and a creaking. The particles of an age that is locked are `Game::show_age_lock`, for whoever has
  the count - a tadpole is no `AgeableMob`.
- **Its sounds** are its type's (`ambient`), or - where its class takes them from a sound variant - a row of
  `gen::mobs::kSoundSets` by the variant it has and by whether it is young (`Game::sound_set`: the ambient
  sound, what it says when hurt and dying, when eating); a young one's voice is half as high again.
- **A table the game names** for what a mob gives while it lives - shears, an egg - is entered in
  `gen_mining.MOB_TABLES` and run by `Game::mob_loot`, which tells it what it asks of the mob (`loot_who`).
- **One mob that becomes another** is `Game::convert_mob(row, type, keep, keep_pick_up)` (`Mob.convertTo`,
  `ConversionType.SINGLE` with `ConversionParams.single(mob, keepEquipment, preserveCanPickUpLoot)`: what it holds and
  wears, and whether it picks things up - a hoglin that becomes a zoglin keeps the one and not the other). **One that
  becomes another by itself** (`ConversionTracker`: a husk under water) has its tracker behind its mind
  (`ConversionOwn`, by the class whose field it is) and its flag on the entity (`cold::kConverting`: the client shakes
  it); `Game::conversion_tick` runs where its class's `tick` runs it - `mob_after` for `Zombie.tick` ("super.tick(); ...
  tick()"), `mob_before` for one that ticks it first - at rest too, and its tag is `write_conversion` and
  `conversion_loaded`'s. **A zombie has two** (`ZombieOwn`: it drowns, it freezes), each a row by its type (`drowns_into`,
  `freezes_into`: what it becomes, and by which level event), and a type without one neither counts, reads nor writes it
  (`convertsInWater`, `convertsWhenFreezing`): a drowned freezes to a zombie, a zombie to a frostbite, a husk to a zombie either way,
  and a frostbite drowns to one. Who freezes is in powder snow and wears nothing of `#freeze_immune_wearables` (`takes_frost`). A tracker that ticks before its class's tick (`Skeleton.tick`) asks what the last tick left - a
  skeleton loaded from a chunk is in no powder snow then, and stops converting on its first tick, here as in vanilla.
- **What is neutral by a hook** (`ClassHooks::neutral`, of a class entered by family) has nothing else to do for it: its tag's two
  keys are read and written, who dies is forgiven, and where others are shown until when it is angry (`setPersistentAngerEndTime` ->
  `entityData.set`) that is its hook `anger_ends`. The next paragraph is of the four that were there before.
- **What is neutral** (`NeutralMob`: an interface, so no class of a chain) keeps a `NeutralOwn` - until when it is
  angry, at whom - **first in the own state of the class that implements it**, and `Game::neutral_of` says where: a new
  neutral class is a line there (four: the enderman, the zombified piglin, the polar bear, the iron golem), and one in
  `forgive_dead_player`'s list - and where its class is no monster, its tag's two keys in `read_entity_tag`,
  `apply_entity_tag` and its own writer (a polar bear's: `write_polar_bear_tag`; an iron golem's,
  `write_iron_golem_tag`, with its `PlayerCreated`). Its anger is one function each: `update_persistent_anger` (where
  the class's `aiStep` or `customServerAiStep` calls it, and with the `stayAngryIfTargetPresent` it passes), `angry` (is
  it, now), `angry_at`, `stop_being_angry`, `forgive_dead_player` (a player's death: `player_dies`). It asks the rules `universal_anger` (`refresh_universal_anger`: who is angry at nobody is
  angry at every player) and `forgive_dead_players`. Its tag is `anger_end_time` and `angry_at`:
  `write_anger_tag` and `anger_loaded`, and `read_anger` in `save/entity_tags.cpp`. Where it begins is by how the mob
  came: 0 (the field's own) where no tag was loaded, -1 where one without the key was - `/summon`, which loads `{id}`
  with no tag given (`loaded_without_tag`), and one whose chunk had nothing to keep of it (`read_entity`). An egg's has
  the 0 a fresh one saves: it is saved and loaded where it stands (`Game::load_over`). A target goal that is only after
  whom it is angry at (`this::isAngryAt`) is the selector `kSelectAngryAt` of its row.
- **What a class keeps as a game time** (until when it is angry, since when a camel lies) is by its dimension's clock,
  and every dimension has its own: a key of a tag that is one is entered in `Game::rebase(EntityTag&, i64)`, which moves
  it when the mob crosses (`dimensions.md`). A camel's pose and its clock - below nought while it lies - go together:
  they are set by `camel_sit_down`, `camel_stand_up` and `camel_stand_up_instantly`, and by nothing else.
- **Calling the others of its kind** (`HurtByTargetGoal.alertOthers`, and a class's own walk of the same box:
  `ZombifiedPiglin.alertOthers`) is `Game::alert_others`: the types it calls, the follow range across and ten blocks
  up and down from its block, each one there with no target set on whom it is after - and `grown_only`, a polar
  bear's `alertOther` (`!other.isBaby()`).
- **A goal of a class's own that is a vanilla goal with a method or two changed** (a polar bear's three) is a kind
  of its own in `GOALS` whose digest holds the inner class and the classes it extends, and in `kGoalOps` the shared
  functions with the one that differs - or the shared one asking `row.kind` where the difference is a line in its
  middle (`melee_tick`, `target_can_continue`, `nearest_target_can_use`).
- **A class whose `setTarget` or `hurtServer` is its own** has its part behind the one way: `Game::set_target` calls it
  after `Mob`'s (an enderman's: by whether it was *given* a target, not by whether that became one), and `Game::hurt`
  hands the hit to the class, which calls `hurt_living` (`LivingEntity.hurtServer`) where it says `super`
  (`enderman_hurt`, `shulker_hurt`, `zombie_hurt` - which may call another: `spawning.md` -, `silverfish_hurt` - whose
  goal is told it was hurt: what a class tells its goal is behind the mind with the class's state,
  `SilverfishOwn::look_for_friends`). What it changes that a thought reads from `MobTick::self` - its speed - is read
  again before the controls (`enderman_step`).
- **A mob that is elsewhere at once** (`Entity.teleportTo`: `snapTo`) is `Game::snap_mob` - not `/tp`'s teleport,
  which stops it. In a thought, `tick_living` moves on from where it is now, and what the thought reads of its
  place is set again (`moved` in `mob_enderman.cpp`).
- **Whoever turns a mob's head from outside** - a command, a tag, a crossing - does it through `Game::set_head_yaw`
  (`setYHeadRot`): a goat's goes no further from its body than it turns it itself. The controls write past it, as
  vanilla's do. Nothing keeps which way a head was turned: a mob that is read from its chunk looks the way it is turned
  (`Entity.load`), and what was turned behind `Tracker::spawn` is noted again (`created_turned`), for the packet that
  shows it carries the angles that were noted.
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
  its class's own tail behind it (`shulker_step`: can it stay, how far it is open by now), which one at rest has too.
  Whatever would put it elsewhere goes through its `setPos` (`shulker_set_pos`: the middle of a block - a summon,
  `/tp`, a piston, a load) or asks it to go (`shulker_teleport`: a lid). Who walks into its open lid is pushed by its
  own tick alone (`Shulker.push` is nothing), so whoever touches one at rest wakes it (`push_entities`) - but no other
  shulker does, or two that touch would never rest. While it lives it is a wall besides (`canBeCollidedWith`:
  `Game::walls_in`, `physics.md`, "Who is a wall"), so nobody gets into it by walking. Its box is not its type's
  (`Game::box_of`, `size_of`: by the face it sits on and how far it is open), and its look control is its own
  (`ai::look_control_on_face`: the head turns about the line out of that face; the frames are JOML's arithmetic in
  floats, and where it looks from each of the six faces is compared with vanilla).
- **What a class does before and behind its tick** (`Creeper.tick`, `Monster.aiStep`, `Spider.tick`, `Mob.aiStep`'s
  sun) is `Game::mob_before` and `mob_after`, under one test of the type's classes - and of a mob at rest too.
  What a class counts tick by tick there (a creeper's `swell`) is behind its mind (`CreeperOwn`).
- **What is a class's and what is its body's.** What a mob does for being a horse is entered as `AbstractHorse` and
  asked by its class bit (`horse_step`, `horse_immobile`, `can_parent`: `mob_horse.cpp`); what is of its body and its tag by
  its type (`entity::is_horse`). What is of a camel's body - the size of its pose, that it holds still, its tag - is asked by
  type too (`entity::is_camel`), because a camel husk is one.
- **A horse and its kin** (`mob_horse.cpp`): one file for the classes below `AbstractHorse`, whose methods ask the type where a
  class says otherwise (`voice_of`, `meal_of`, `rears`, `randomize_horse`). What its class counts is `HorseOwn`, and is counted
  of one that rests too (`mob_after`): how long it grazes, stands on its hind legs, has its mouth open - and how far up it is
  (`stand_anim`), which nobody is told and its rider's seat goes by. What it is born with is pure (`mobs/horses.hpp`). Two
  animals of other types may be a pair (`Game::may_mate`: a horse and a donkey) and what comes of them is a third's
  (`horse_offspring_type`): the goals of breeding and of following ask `may_mate` and `same_class`, not the type.
  Whatever has one rear asks `stand_if_possible` - ridden or not: a jump and a blow have it rear for everybody who sees it.
  What one carries is its `Hold` (`renew_hold`: another one whenever its chest comes or goes), what a llama does beside that is
  `mob_llama.cpp`: it spits once at who hit it (`LlamaOwn::did_spit` ends the goal that is after them), and walks behind the one before
  it where the first is led (`Game::leashed`; `Goals::caravan_can_use` asks nothing while there is no lead in the game).
- **A trap** (`SkeletonTrapGoal`) is a row that comes and goes (`late`, as a zombie's door): `Game::set_trap` is `SkeletonHorse.setTrap`,
  and the row takes itself away in the middle of its own tick. A storm asks `skeleton_trap_at(pos, on_rod)`: the draw, and the horse.
- **A `registerGoals` that branches** (`AbstractHorse`'s, by `canPerformRearing`) is read whole where its class is entered with
  `branches`: the line, the method it asks, what that has to answer - and every ported class below it is held to that answer.
- **A class that moves in a way of its own** is ported with its mind: a spider is out of `gen_physics.OWN_MOVEMENT`
  (`WALL_CLIMBERS`), `phys::Body::climbs` is its `onClimbable` - the game sets it behind every tick from what the tick
  ran into (`spider_climbs`) - and what `LivingEntity.travel` does of it is `src/phys`'s.
- **A method that is ported in part** is entered `left out: <what is missing>`, and the type is "in part". `roadmap.py` stops for one that
  `site_areas.MOBS_MAY_LACK` does not name: every mob is done, and what is left is what nobody could notice.
- **A mob that carries stacks of its own** (`getSlot` from 300 on) gives them by the hook `slots`; `Game::Slots` (`server/items/slots.cpp`)
  does the rest, and `getSlot` is entered `ported`.
- **What a mob takes of what lies by it** (`Mob.aiStep`, of one that `CanPickUpLoot`) is `Game::pick_up_loot` ->
  `equip_if_possible`, and what a dispenser puts on whom `Game::dispense_equipment`: both ask `can_use_slot` who can
  wear what where, and `equip_in_world` puts it on. A class with a word of its own on a saddle (a pig's, and by
  `AbstractHorse` a camel's: worn by one that lives and is grown, taken from a dispenser by one that picks nothing up)
  is entered in `wears_saddle` and in `saddle_sound` (`Saddleable`: heard of a saddle that says nothing of a sound of its own - what
  another names is heard of anybody); a horse's and its kin's go by whether it is tame (`can_use_slot`,
  `dispense_equipment`). Which of two
  stacks it would rather have is pure (`mobs/pickup.hpp`), and what a class says of it a table:
  `kSkeletonPreferredWeapons`, `kSpears` (what a skeleton leaves), `kWitherSkeletonDislikedWeapons`; whom a stack fits is `item::fits`. What it
  takes it drops whole when it dies, and it stays (`keep_equipped`). It makes and removes entities: a row is read again
  by slot behind it.
- **What a mob is made holding and wearing** is one path, `server/mobs/equipment.cpp`: `Game::populate_equipment`
  (`populateDefaultEquipmentSlots` - Mob's armour, then what the class adds or puts in its place: a zombie's weapon, a
  skeleton's bow, a wither skeleton's sword, a zombified piglin's gold), `Game::enchant_spawn_equipment`
  (`populateDefaultEquipmentEnchantments`, of the provider `mob_spawn_equipment` - **every provider is asked by `Game::enchant_by`**, which has the packs' where there are any -, read from the jar by
  `gen_mining.emit_enchantments`) and `Game::halloween_head`, each a branch by the class the mind is of (or its hook `equip`), called from
  `finalize_monster` in the order its class's `finalizeSpawn` has them. A class that overrides one of them gets its
  branch there, and the draw order is the class's to the draw. What it drops is each slot's
  `entity::Cold::drop_chance` (`DropChances`: the tag's `drop_chances`), read by `loot::drop_death_loot`, the
  experience of it and a conversion. The date is the clock's, looked at as the game starts and once a minute
  (`Game::look_at_the_date`: `localtime_r` takes glibc's lock), never as a mob is made.
- **A spawn egg's tag** is loaded over the mob `finalizeSpawn` made (`Game::load_over`: every key it saves, the tag
  merged over them by `CompoundTag.merge`, loaded into the same entity): a slot it names is its stack over the drawn
  one, one it does not name keeps what was drawn, and so for every key. So **a class's `finalizeSpawn` draws and asks
  nothing about a tag**, and **what reads its keys (`read_entity_tag`, `apply_entity_tag`, a `*_loaded`) must also take
  away**: it may find a baby that is to be none, a door breaker that is to be none, a goal that is not to be there. A
  name its registry lacks leaves what the mob has where vanilla reads it with `ifPresent` (`EntityTag::no_variant`), and
  is the default where it reads it with `orElse`. Only an egg meets both: a `/summon` with a tag and a spawner's entry
  with more than its id are not finished by `finalizeSpawn`.

## The Brain

A mob whose class makes a `Brain` has a mind like any other, with no goal rows and a brain behind it. The engine
(`src/ai/brain.hpp`), its tables (`gen_brains.py`), memories, sensors and behaviours, how such a mob is entered and what a
test of one has to know are `mob-brains.md`.

## What is shown, and kept

- **To viewers**: where it is and how turned (the tracker, as for anything), the head (`yHeadRot`), the flags.
- **To an operator who asks** (`debug_subscription_request`, `ServerDebugSubscribers.hasRequiredPermissions`): what
  vanilla tells (`Game::tell_minds`, behind the entities' ticks, in a game that stands too) - `goal_selectors` (every
  goal of the goal selector: priority, whether it runs, the class's simple name - so a row carries that name),
  `entity_paths` (`pathfinding.md`); `brains` of a mob that has one ("The Brain"). A value is told when it is not the
  one last told (`TrackingDebugSynchronizer.ValueSource`), to whoever sees the entity and has asked; an entity is
  registered anew - and told again - when a player comes to see it, and no more once one stops seeing it (vanilla's
  `registerEntity` / `dropEntity`, read off the count of who sees it: one who leaves as another comes in the same tick
  is not seen). One test a loop when nobody asks.
- **On disk and in a tag**: nothing of a goal or a path (vanilla saves none; a mob that comes back starts over). What
  vanilla does save is `Mob`'s and the class's - `PersistenceRequired`, `LeftHanded`, `CanPickUpLoot`, the home, love
  and anger, a brain's memories - and it is a key of the entity's tag: read in `read_entity_tag` (into `entity::Cold`,
  or into `EntityTag` for what is behind the mind: `in_love`, `egg_time`), put on the entity in `apply_entity_tag`,
  written by `write_cold_tag` (the chunk's bytes: only what is not what the type is made as) and by `saved_tags.cpp`
  (what `/data get` shows: every key vanilla writes). Whatever lives is asked for all it has to say
  (`Game::write_entity`), and one that says nothing has a length of nought there. What a writer leaves out of the chunk's bytes must be
  what its reader makes of a tag without that key - which is not always what a mob is made as: `anger_end_time`. A new
  class enters its keys in `OWN_KEYS` of run.py, each with a value that is neither of the two:
  `what_is_a_mobs_own_is_kept` fails for a type that shows a key which is not there. What its constructor or its
  `finalizeSpawn` draws is entered in `DRAWN` (in `DRAWN_OF_SOME` what a draw gives some of them alone):
  `every_spawn_egg_makes_its_mob` holds every other key of an egg's mob to that of a `/summon`ed one.
- **A number of a tag may be any int**: what is added to it or taken off goes through `java_add` / `java_sub`
  (`base/types.hpp`), as Java's goes round past the last one; a plain `+` stops a build with sanitizers. A counter of
  a class's own that a tag gives has its line in the scenario `an_entitys_counters_are_any_int`.
- **A plugin's goal** is registered as the server's own: a kind is its functions and the size of its state, a row
  is added to a type; the selector does not know who entered a row (`docs/plugins.md`).

## Tests and probes

- **`tools/vanilla/mob_probe.py`**, by `compare.py mob_probe -k <part>`: bot A is an operator and subscribes, B acts,
  the game stands still but for the ticks a step asks for. A step says what each of the two servers did; none may
  differ, and `--noise` says that the server agrees with itself. What each part asks is at the head of the file, and in
  the names of its steps:

| Part | What |
|---|---|
| `paths`, `walk` | the first path of a mob over a fixture; following one, tick by tick to the bit (`pathfinding.md`) |
| `goals`, `idle` | which goals run when; how often each of a herd of forty strolls, looks and is heard in six hundred ticks (counts of what is drawn, the same when within a third) |
| `breed`, `farm`, `eggs` | love and its young; the farm animals and a hand; what an egg hatches, on the ground and on a mob, and what its tag fixes: in broods on hard, compared as all or none |
| `fight` | the monsters with goals: how each is made and its goals, its walk to who hurt it tick by tick, its blow or its arrow, whom it lets be, the sun, what its class does of its own; whom a hurt zombie calls, and a zombie on a turtle's eggs. `-k fight -k piglin`, `polar`, `heads` (what a charged creeper's blast leaves) and `worn` (what a monster is made wearing) are those steps alone |
| `end`, `golem`, `doors`, `vindicator`, `pickup` | an enderman, a shulker and its bullet; a snow golem and an iron golem; a zombie at a door; a vindicator, and Johnny; what a mob picks up, a dispenser puts on (a saddle on a camel, a young one, a camel husk; a golem's and a wither's head on somebody) and a blast or a player leaves of an armor stand |
| `steps` | what is heard of a mob as it goes (`physics.md`) |
| `sizes` | what asks how large a mob is now, of a young one, a camel that lies, an open shulker: a blast, a piston, a selector's volume, farmland, a geyser, a spawner (its young turtle, its camel that lies), water a chick floats in |
| `placing` | who is in whose way: a stone that B puts where each kind of body is, slabs, a door, a bed, sand, a dispenser's shulker box, a spawner's cow and its shulker; what B is told past the top and the bottom of the world; an eye that goes in under somebody; a shulker and a boat as walls: a pig on a lid that opens, a stick, a cow thrown at one, sand, a shulker box under one, how a player holds itself under one; an armor stand without gravity on a lid, before an arm, in a fire, thrown |
| `leash` | who is on a lead (`leashes.md`): pulled tick by tick to the bit, snapped, tied to a fence, cut, handed on; which of fifty kinds a lead holds; what a tag of a lead says |
| `jockeys` | a mob on a mob: how the one steers the other tick by tick, what the other does of its own, how far a rider reaches, whom water puts off; who comes on whom, a chicken that somebody came on, a villager that is bitten on a pig; what a click puts on a mob and shears take off |
| `villager` | a villager that a zombie, a husk, a player kills, by the difficulty: what gets up; a golden apple on one that is weak and on one that is not, and the end of its cure |
| `lightning` | a bolt on one of each class that has an answer of its own to it, and on some that have none: who is there after its first two ticks, and how whole |
| `ticks` | a hit before a mob's first tick, 100 and 101 ticks ago; a mob turned to a place, turned by angles, sent somewhere as it runs; an open shulker sent elsewhere; whom peace takes |
| `brain`, `camel`, `sniffer`, `goat`, `frog` | `mob-brains.md` |
| a family's own (`tools/vanilla/mob_steps/<family>.py`: the head of each says what it asks, and what of it is drawn) | `allay`, `axolotl`, `bat`, `bee`, `breeze`, `camel_husk` (its mind; `camel` has its body), `cats` with `cats_at_home`, `cats_asleep` and `ocelots`, `copper_golem`, `cubes`, `dolphin`, `drowned` (and the zombie villager), `evoker`, `fangs`, `illusioner`, `fish`, `fox`, `ghast`, `happyghast`, `giant`, `guardians`, `nautilus`, `panda`, `parrot`, `phantom`, `piglins`, `piglin_brute` (`-k fight -k piglin` stays the zombified one), `rabbit`, `raids`, `a_raid`, `spear`, `squids`, `sulfur_cube` (all of it, or one of its seven: `sulfur_blocks`, `sulfur_kicks` ...), `tadpole`, `trader`, `turtle`, `vex`, `village`, `villager_own` (what it is and sells), `villager_brain` (its day: a quarter of an hour, or one of its six: `villager_beds`, `villager_works` ...), `walls` (what stands on a shulker, a boat, a happy ghast, and falls as that goes), `warden`, `witch`, `ravager`, `pillager`, `wither`, `wolf`, `tame`; `stew` and `charge`: a brown mooshroom, a blaze that burns |

- **What a probe must not take for a difference.** This server hands an entity the id of one that is gone, half a
  minute after that one went and no sooner (`Store::kRestMs`), a vanilla server never: what is new is what was shown
  since a mark (`Watcher.added`), not an id unseen, and an entity is told by its type beside its id. What an arrow is
  shown as is read in the tick it is added. What is put out of the world (`tp ... -300`) dies there when ticks run
  (forty points of health take a hundred of them), and what it drops is shown: items are counted near the plot, and
  mobs above the floor. A state a step needs is summoned with it, or
  written by `/data merge`. What a bot uses on a
  mob it uses in creative and from within eight blocks: `give` is a creative packet, and from nine blocks off nothing
  is fed on either server, which is no difference and no comparison.
- **...of a fight.** A monster is after a player at once, and by no draw, when it is summoned as one that player
  has hurt (`last_hurt_by_mob`, with `ticks_since_last_hurt_by_mob` not nought): `HurtByTargetGoal` draws nothing,
  `NearestAttackableTargetGoal` looks one time in five. Summon it `OnGround:1b`, in a game that is twenty ticks
  old: a `MeleeAttackGoal` whose first look finds no path - a mob in the air is asked for none - looks again
  twenty ticks of the game later, and strolls off meanwhile. **Two that touch are noise**: each pushes the other
  in its own tick, by where the other is to the last bit, so a walk is compared to the tick of
  the first hit (a mob's reach is longer than its box) and no further; hits again and again are compared with
  the player where nothing gets to it (on a fence post, the zombie beside it with no speed). What a player mends
  by itself it mends in its own ticks: the ticks of the hits are compared, not its health between them. A head's
  pitch before an attack has its LOOK flag is a draw (`LookAtPlayerGoal`); so is when an attack asks for its path
  again (`4 + nextInt(7)` ticks, then one tick in twenty) - a spider at a wall is held to how fast it rises, not
  to the tick it got there.
- **What is exact and what is drawn.** A path is exact. A walk is exact from the tick it begins. Which goal runs is
  exact where nothing is drawn before it (`TemptGoal`; that `FloatGoal` and `PanicGoal` start, not when the one jumps or
  where the other runs to) and `chance=True` where a draw gates it; which tick a mob thinks on is the parity of an id,
  so a step is compared where it ends. What a draw decides is asked as whether it happened within a bound, or counted.
  Summon with a tag: without one `finalizeSpawn` draws a follow range and a hand.
- **Recorded walks**: the probe's `walk` part (`compare.py mob_probe -k walk --keep <dir>`, then `mob_probe.py
  emit-walks`) -> `tests/unit/data/walks.bin` -> `Steering.ReplaysTheWalksAVanillaServerRecorded`
  (`tests/unit/walk_test.cpp`): the navigation, the controls and `living_move` replayed with no game - the test plays
  `TemptGoal`'s part (it asks the navigation every other tick and stops 2.5 blocks off), and the recording carries the
  mob's id, whose parity says which ticks those are (the probe summons until it is even). 32 walks, 2506 ticks, every
  double by its bits: this is what holds `Steer`, the controls and following a path to vanilla - and, with a chicken's
  four (flat, a block to jump, off a drop of three, down stairs), what its class does to its fall
  (`phys::Kind::fall_kept`). Of a camel's six, which its Brain leads, the test plays `FollowTemptation` and
  `MoveToTargetSink`, and lets it look at who leads it when the recording did: whether it sees them over a wall is asked
  at the turns of a sensor whose phase is drawn (`mob-brains.md`, "In the probe"). The speed a mob is led at is its
  `TemptGoal` row's, or its `FollowTemptation`'s. No water: a mob that floats draws for every jump.
- **Unit** (`tests/unit/mind_test.cpp`): the selector over scripted goals (priorities, flags, a goal that may not be
  interrupted, a disabled flag, a stopped goal's flag held until the next look, a row that is left out), the head and
  the body's arithmetic, `random_pos` against its draws, a navigation that keeps the path it has; `ai::slow::` beside
  every shortcut. `brain_test.cpp`: the engine over a scripted brain. What each mob is shown as is a `Tracker.*` of
  `entity_test.cpp`, what it gives a `Loot.*`. **A test that puts an entity into the table keeps its handle, not its
  row**: a player takes the first row behind the players, and who had it goes elsewhere.
- **Scenarios** (run.py): they freeze the game and count ticks (`step_game`), and are named by what a player would see
  (`run.py -k zombie`): what a client is shown and hears, what a command says of the mob, and what is there after a
  restart (`animals_are_kept`, `monsters_are_kept`, `brains_are_kept`: a new mob has a line there). A mob that strolls
  is given no speed or put back every tick (`docs/testing.md`); what is a horse, a camel too, is stood on stone: on
  grass it grazes, and wants nothing meanwhile. `--slow` has the herd of a thousand, which keeps the tick (1.1 ms a
  tick, all of the server's, a quiet laptop).
- **Speed**: `bench 'ai: idle'` (the engine's share of a mind with nothing to do: 27 M minds a second, 37 ns each, a
  busy i5-9300H - of a budget of 50 ns a tick with the game's share, which only a server with a herd far from every
  player measures: not measured), `'ai: walk'` (a cow led along a line: 1.3 M ticks a second, most of it the body's
  move), `'ai: paths'`. **A question that every mob is asked in every tick has a price of its own**: with a dozen of
  them, each a table or two away, the thousand cows went from 1.18 ms to 1.33 (2026-12-23). So whether its class has a
  hook is one load (`hooks_of`), whether it is of a class one bit (`classes & kClassGoat`: a mask of several is a mask
  of three words), what few types answer otherwise one look by its type (`kSizedApart`), and who stands in the cells
  about it is asked where it is before anything else (`push_entities`): 1.09. Counted by `perf stat -e instructions:u`
  on the tick's thread over a `/tick sprint`: a number that no other program on the machine moves. Against vanilla,
  `tools/vanilla/mob_perf.py` - the same herds on both under `/tick sprint` - is not built.

## Build order

Each step ends compared with vanilla and through `tools/check.py full`.

1. **Eyes** (what an operator is told, and a probe that records it), 2. **the pathfinder**, 3. **steering**, 4. **the
   mind in the game**, 5. **the farm animals**: done. (No path here makes a stack of a mob, so `get` of its components is asked by nobody.)
6. **Goals, by family**: every navigation and control has its first mob, and what has been new in kind is below. What is left is
   each a class entered, a row or two and what its class overrides.
7. **Brains.** `mob-brains.md` says who is in and who is left.

What the next mob does has often been done by one of those that are in:

| A mob that | See |
|---|---|
| falls in love, has young, answers a hand | `mob_animals.cpp`, `goals_animals.cpp`; one that eats nothing is a polar bear (`food: "nothing"`), one that lays an egg instead a sniffer, one that is pregnant a frog |
| has a herd of its own kind | a polar bear (all cubs after the first), a camel (one in five), a wolf (none): `SpawnGroup::baby_chance`; a school of fish: `spawning.md` |
| is tamed, follows, defends | a wolf, a cat, a nautilus: `taming.md` |
| sells | a wandering trader: `trading.md` |
| is neutral | an enderman, a zombified piglin that calls its kind by a walk of its own, a polar bear and an iron golem, which are no monsters: "A class's own code"; by the hook `neutral` a bee and a wolf |
| becomes another by itself | the zombies and a skeleton (`ConversionTracker`), a hoglin (a count of its class's own) |
| has a goal that comes and goes | a skeleton's bow, a zombie's door: "Goals are rows" |
| shoots | a skeleton (`RangedBowAttackGoal`), a snow golem (`RangedAttackGoal`): both end in `Game::perform_ranged_attack`, which calls the class's own - a mob entered with one of the two has a class in `gen_mobs.RANGED_ATTACKERS` that ported it or the hook `ranged` (a witch, a wither, a drowned, a frostbite, an illusioner), or the generator stops. With a crossbow a pillager. With a projectile of its own: a shulker, a blaze (`projectiles.md`) |
| moves in a way of its own | a spider that climbs (`WALL_CLIMBERS`), a chicken that flutters (`FALL_KEPT`), a blaze whose fall is cut at the head of its tick (`FALL_KEPT_FIRST`), a shulker that never moves (`NEVER_MOVES`), a frog that swims (`pathfinding.md`) - `gen_physics.py`; what flies, what swims, what stalks or sprints: `physics.md` |
| pushes itself where it wants to be, and finds no way | a ghast (`ghasts::push_on`), a phantom, a vex: each its own `move_control` |
| casts spells | an evoker, an illusioner: `spells.hpp`, `raids.md` |
| hears | an allay, a warden: `game-events.md`, "A mob that listens" |
| has a boss bar | a wither: `end.md` |
| carries stacks that nothing shows | an allay, a piglin, a pillager: `item/container.hpp`, the hooks `pick_up`, `inventory`, `drops` |
| has a chest open | a copper golem: `Game::chest_opened(chest, row)`, `Game::chest_users`; whether it can be opened is `Game::chest_blocked` for everybody. Half of a double chest that is broken while it stands there takes nothing from its hand (vanilla's swallows it): that stays so (the user, 2026-12-23) |
| comes with another, or is steered by one | a spider's skeleton, a husk's camel, a young zombie's chicken: `riding.md`, `jockeys.cpp` |
| has a pose that holds it, or makes it another size | a camel, a sniffer, a goat: "Mind and body" |
| sets, breaks or carries blocks | a silverfish, an enderman, a zombie at a door and on a turtle's eggs |
| is elsewhere at once, or ends itself | an enderman, a shulker; an endermite whose life is over, a silverfish in a stone |
| is ridden (what of it is a mind's: who is steered strolls nowhere, nobody looks at who sits on it) | a pig, a camel, a strider: `riding.md`, "What a mount of your own needs" |
| walks on lava, lives in the nether and is an Animal | a strider: `mob_strider.cpp`, `gen_physics.LAVA_WALKERS`, the navigation `strider` |
| is after whatever is an `Enemy`, or whatever lives | a snow golem and an iron golem (a row's `of`, and its `not`: no creeper), a vindicator (`kOptLiving`) |
| does something behind `Mob.aiStep` and is no monster | a snow golem, an iron golem, a camel: `mob_after` is run of them too |
| asks a village | an iron golem, a zombie by night, a fox: `villages.md`. What a villager about it thinks of a player is asked of what that one keeps (`Villagers::reputation`) |
| asks an environment attribute (`time.md`: two ways, `places_` first) | a snow golem (`SNOW_GOLEM_MELTS`: a dimension's flag and a list of biomes), a hoglin (`PIGLINS_ZOMBIFY`: a dimension's flag) |

## Entering a mob

What a mob type needs before it thinks, in the order that keeps every step compared (the farm animals were entered
so; `gen_mobs.py` stops at whatever is missing):

1. **Read every class of its chain below `Mob`** (`mcgen.py pseudo <class>`; its chain: `mcgen.py data entities
   '^minecraft:<type>$' --field class`). Not from memory, and not from another version.
2. **Its movement.** What a class does to its body is `gen_physics.py`'s, by class: a row of `FLIES`, `WATER_TRAVEL` and their like, a
   factor of `phys::Kind` (a chicken's `fall_kept`), or a new one. Port it with the mind, and record walks of it (`mob_probe.py walks()`, then `compare.py mob_probe -k walk --keep <dir>` and `mob_probe.py
   emit-walks`: `walk_test.cpp` replays them).
3. **Its goals** (of a mob with a Brain: `mob-brains.md`). This and what follows goes into the files of its family ("A class's hooks"), under
   the names given there; what is said here of the shared tables holds for those. A kind that is new: its class's methods as functions
   (`goals_<family>.cpp`, `Goals` in `goals.hpp`, a row of `kGoalOps`, the `static_assert` under it), entered in
   `gen_mobs.GOALS` with its flags, what it declares and the digest `generate` names. A draw in the form and the place
   vanilla has it; a delay through `ai::adjusted_tick_delay`; after anything that may make or remove an entity, the row
   again by slot (`t.row`: `mob_attack` and `ranged_attack` set it, and it is `kNone` when the mob is gone). What a
   row's constructor is given goes into `GoalRow` through `gen_mobs.row_of` - a class it names (`types`), a selector
   (`SELECTORS`: a word of the port for a lambda or a field), its numbers.
4. **Its classes**, each in `gen_mobs.PORTED_MOBS`: the rows of `registerGoals` as the bytecode has them, every
   declared method with its word, and the facts it says of itself. A method that is not done is `left out: why`.
   Its constructor is read too: maluses, the navigation's options, a control in the place of one of the four.
5. **Its own code**, `server/mobs/mob_<name>.cpp` ("A class's own code"): what it counts, what a hand does to it, what
   it is made as, what it saves (three places: `read_entity_tag`, `write_cold_tag`, `saved_tags.cpp`; and `OWN_KEYS` and
   `DRAWN` of run.py: "What is shown, and kept"), its synchronized values (`gen.ENTITY_DATA_CLASSES`, the tracker,
   `mcproto.py`'s reader).
   A key of this server's own - a merchant's `DueTrades` - is entered in `"saves"` as vanilla's are.
6. **The scenarios that used it as something that stands**: a type that begins to think strolls, panics, floats
   and is heard (`grep -rn "summon <type>" tests/integration`: give them `NO_SPEED`, or another type). What flies or swims by a
   velocity of its own creeps with no speed too: a turtle a block in 360 ticks.
7. **Compared**: steps in the probe part of its family, or in a part of its own (a monster's: with what "...of a fight"
   above says of making one exact) - what nothing draws exactly, what a draw gates as "did it happen" or as a count
   (`ABOUT`) - until `compare.py mob_probe -k <part>` says 0 steps differ, and `--noise` says the server agrees with
   itself; then scenarios in run.py for what a client sees, a line in a restart scenario for what is kept, unit tests
   for a new table or packet value. One that a biome lists comes by itself from now on, if its rules are entered
   (`spawning.md`).
8. **Said**: its row of `docs/status.md`, `roadmap.py` (which stops for a mob of the jar that is not whole),
   and this file where building it showed the design to be otherwise.
