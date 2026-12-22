# Game events and vibrations

What is done is told to whoever listens about: `Level.gameEvent`, and behind it the sculk sensor, the calibrated one, the
sculk shrieker (they hear it as a *vibration*, which takes a tick a block) and the sculk catalyst (which hears deaths, at once).

## Where things are

| Where | What |
|---|---|
| `tools/mcgen/gen_events.py` -> `game_events.hpp` | an event's row - how far it is told, its frequency, its tags -, what muffles, stops and answers a vibration; and `POSTS`: every method of the jar that posts one, with where this server does |
| `src/server/game_events.hpp` | `Listeners` (who listens, by chunk), `EventSource`, `Vibration`, `Vibrations`, `Ear`, a player's `Warnings` |
| `src/server/game_events.cpp` | `post_game_event` (`GameEventDispatcher.post`), what an operator who asked is told |
| `src/server/vibrations.cpp` | `VibrationSystem`: who is not heard, wool, which of a tick's events is taken, the way there, what is saved |
| `src/server/blocks/sculk_sensors.cpp`, `sculk_shriekers.cpp` | what each block makes of what it heard |
| `src/server/blocks/sculk.cpp` | the catalyst, a listener of the same map |
| `src/server/entities/steps.cpp`, `phys::Body` (`step_from`, `happened`, `fell_on`) | what a body's own move tells: `phys` says that it happened, `tell_step` / `tell_move` post it |

## Posting one

**`Game::game_event(event, where, who, state)`** - or `game_event_of(event, row)`, where vanilla has `this.gameEvent(event)` -
one line, at the place and in the turn the vanilla method has it. `who` is the context's entity and `state` its block, each
left out where vanilla says null (a lever's puller is null, a door's is not: read it). The block matters: wool and carpet are
told of and never heard. It costs one test while nobody in the dimension listens, and a look at a few words of a map while
nobody listens near.

**Porting a class that calls `gameEvent(`**: post it, and enter in `POSTS` where. The generator stops at a method of the jar
that is not entered, one that is gone, and one that posts another event than it did. What has no owner here stays entered as
`left out: why` - whoever ports the boat finds its events by that word, and changes the entry and the table below.

- An entity that a hit may remove is taken down before (`shot_source`, `event_source`): a shrieker asks whose the shot was.
- `Level.destroyBlock` is `break_block`, which posts for itself; pass `by` where vanilla passes an entity.
- What moves is told of by `phys::Body` and by nothing else; a new way to move an entity ends with `tell_move` and
  `play_step`, or it is silent.

## Listening

`listeners_` has every sensor, shrieker and catalyst of the dimension's loaded chunks: `new_gadget` adds one, `free_block_entity`
takes it out. Distances are from block to block, the listener's radius is what counts, and those that hear an event at once come
section by section, in a section as they came. A listener that moves with an entity (an allay, a warden: `DynamicGameEventListener`)
is not here; it would be a `One` whose place is written as it moves.

An `Ear` is ticked only while something is on its way to it (`awake_ears_`, in the order the block entities were made): a
thousand sensors that hear nothing cost a tick nothing.

- What is heard in one tick is chosen in the next: the nearest, and of two as near the higher frequency - never by who was first.
- It arrives only where the three by three chunks about its listener tick.
- `stepOn` asks nobody whether he sneaks, and replaces what is on its way (`force_vibration`).
- A resonance of frequency 0 stops a vanilla server; here it is none.

## The shrieker, and the warden

Whoever may be warned is warned with everybody within sixteen blocks, by the count of the one who was warned most
(`WardenSpawnTracker`: `Player::warnings`, in the player's file since version 15, ticked with the player - in a frozen game
too). `Game::summon_warden` is the one place that makes a warden. It has no mind (`mob-ai.md`): it stands where it came up, in
no EMERGING pose, and as long as it does nobody about is warned again.

## Held to vanilla by

- `compare.py block_probe -k sculk`: `sculk_sensors` (phases tick by tick, wool, range, two in a tick, water, what stands on
  one, amethyst, the calibrated one's inputs), `sculk_events` (what each of some forty things done beside a sensor tells),
  `sculk_shriekers` (four warnings and the warden), and `sculk` (the catalyst).
  Its steps with `heard=True` take each tick with a loop of a standing game behind it: what a block entity changed is shown a
  loop later. Whom a *player's own* tick makes heard (a step in the water, a bite) is counted in loops, not in ticks: keep the
  bots out of it, or let it be over within a step's action. A stack of more than an item allows is refused to a bot, and a step
  that has nothing in its hand compares nothing: look with `-v` that the event is there on both sides.
  **Posted here and seen by no step**: `STEP` and `SWIM` (whose sounds `mob_probe -k steps` compares: the same place in the code),
  `BLOCK_DETACH`, `ELYTRA_GLIDE`, and `ENTITY_ACTION` and `TELEPORT` (what does those two draws when, or where to).
- **How to see events**: the debug subscription `game_events`. An operator who asks for it (`mc.debug_subscription_request("kGameEvents")`)
  is told of every event that somebody was near enough to hear, by either server: put a sensor down, do the thing, and diff
  (a step with `heard=True`). New events are compared that way before they are called done.
- `tests/integration/run.py -k sculk`, `-k calibrated`, `-k listens`, `-k sneaks`; `unit_tests` `Listeners.*`, `GameEvents.*`, `Steps.*`.

## Where this differs from vanilla

- `/warden_spawn_tracker` is not here (`/data get entity @s warden_spawn_tracker` is), nor the advancement of who sneaks by a
  sensor, nor the debug subscription `game_event_listeners`.
- A chunk that is unloaded stops its jukebox without the event.
- What an item was thrown by is known of a player's throw alone (`Thrower`).

## What is posted where

By event; the methods are `gen_events.POSTS`'s.

| Event | Posted in `src/server/` | Left out |
|---|---|---|
| `block_activate` | redstone/detectors.cpp; redstone/switches.cpp; redstone/dispensers.cpp; blocks/geysers.cpp; blocks/shelves.cpp; redstone/hoppers.cpp; redstone/pistons.cpp | - |
| `block_attach` | redstone/detectors.cpp | no leash is here (LeashFenceKnotEntity.interact, LeadItem.bindPlayerMobs) |
| `block_change` | items/transformers.cpp; redstone/dispensers.cpp; blocks/candles.cpp; blocks/jukeboxes.cpp; blocks/spawners.cpp; blocks/bells.cpp; blocks/dripleaf.cpp; blocks/campfires.cpp; blocks/cauldrons.cpp; blocks/growers.cpp; blocks/bookshelves.cpp; blocks/clicked.cpp; blocks/statues.cpp; redstone/switches.cpp; blocks/decorated_pots.cpp; blocks/crops.cpp; blocks/pots.cpp; blocks/lecterns.cpp; blocks/speleothems.cpp; blocks/signs.cpp; blocks/eggs.cpp; blocks/hives.cpp | it has no mind here (Fox$FoxEatBerriesGoal.pickSweetBerries, Rabbit$RaidGardenGoal.tick, BeehiveBlockEntity.addOccupant); nothing hangs on a block here (ItemFrame.hurtServer, ItemFrame.dropItem, ItemFrame.interact); its item does nothing here (ShearsItem.useOn) |
| `block_close` | blocks/openables.cpp | - |
| `block_deactivate` | redstone/detectors.cpp; redstone/switches.cpp; blocks/shelves.cpp; blocks/geysers.cpp; redstone/pistons.cpp | - |
| `block_destroy` | mobs/mob_enderman.cpp; blocks/block_updates.cpp; blocks/mining.cpp; blocks/falling.cpp; blocks/block_entities.cpp; blocks/ice.cpp; blocks/attached.cpp; blocks/eggs.cpp; redstone/pistons.cpp | - |
| `block_detach` | redstone/detectors.cpp | - |
| `block_open` | blocks/openables.cpp | - |
| `block_place` | blocks/golems.cpp; redstone/dispensers.cpp; mobs/behaviors_water.cpp; mobs/mob_snow_golem.cpp; mobs/mob_enderman.cpp; blocks/block_actions.cpp, blocks/shulker_boxes.cpp; blocks/candles.cpp; blocks/eggs.cpp | it has no mind here (HarvestFarmland.tick, Turtle$TurtleLayEggGoal.tick, CreakingHeartBlockEntity) |
| `bounce` | entities/steps.cpp | - |
| `container_close` | mobs/mob_shulker.cpp; blocks/block_entities.cpp; blocks/shulker_boxes.cpp | no boat, no minecart (AbstractChestBoat.stopOpen, MinecartChest.stopOpen) |
| `container_open` | mobs/mob_shulker.cpp; blocks/block_entities.cpp; blocks/shulker_boxes.cpp | no boat, no minecart (AbstractChestBoat.interact, AbstractChestBoat.openCustomInventoryScreen, MinecartChest.interact) |
| `drink` | items/eating.cpp | it has no mind here (Witch.aiStep) |
| `eat` | mobs/mob_animals.cpp; mobs/mob_camel.cpp; items/eating.cpp; blocks/block_entities.cpp | it has no mind here (AbstractHorse.handleEating, Panda.handleEating) |
| `elytra_glide` | entities/damage.cpp | - |
| `entity_action` | mobs/mob_armadillo.cpp; mobs/mob_camel.cpp; mobs/mob_sniffer.cpp | no leash is here (Entity.interact); nothing rides (Camel.handleStartJump, AbstractNautilus.handleStartJump); it has no mind here (Turtle.aiStep, Wolf.tick, Ravager.roar, Creaking.hurtServer, Creaking.aiStep, Creaking.activate, Creaking.deactivate) |
| `entity_damage` | entities/damage.cpp; mobs/mob_shulker.cpp | no boat, no minecart (VehicleEntity.hurtServer) |
| `entity_die` | entities/damage.cpp | it has no mind here (EnderDragon.kill, EnderDragon.tickDeath); nothing hangs on a block here (BlockAttachedEntity.kill) |
| `entity_dismount` | - | nothing rides (Entity.removeVehicle) |
| `entity_interact` | mobs/interact.cpp; mobs/mob_armadillo.cpp; blocks/shelves.cpp | no leash is here (Entity.interact); it has no mind here (SulfurCube.mobInteract) |
| `entity_mount` | - | nothing rides (Entity.startRiding) |
| `entity_place` | redstone/dispensers.cpp; mobs/mob_armadillo.cpp; mobs/mob_animals.cpp; items/spawn_eggs.cpp; blocks/spawners.cpp | a dispenser does nothing with a spawn egg (SpawnEggItemBehavior.execute); no trial spawner works here (OminousItemSpawner.spawnItem, TrialSpawner.spawnMob); it has no mind here (Evoker$EvokerAttackSpellGoal.createSpellEntity, Evoker$EvokerSummonSpellGoal.performSpellCasting, CreakingHeartBlockEntity.spawnProtector); its item does nothing here (ArmorStandItem.useOn, CushionItem.useOn, EndCrystalItem.useOn, MobBucketItem.checkExtraContent); no boat, no minecart (BoatItem.use, MinecartItem.useOn); nothing hangs on a block here (HangingEntityItem.useOn) |
| `equip` | mobs/pickup.cpp, items/inventory_actions.cpp, blocks/block_actions.cpp | - |
| `explode` | entities/explosion.cpp | no firework flies (FireworkRocketEntity.explode) |
| `flap` | entities/steps.cpp: a chicken's | what flaps by the count of its ticks (an allay, a bat, a bee, a phantom, a vex), a parrot, a dragon: none has a mind here |
| `fluid_pickup` | blocks/cauldrons.cpp; redstone/dispensers.cpp; items/buckets.cpp; blocks/hives.cpp | a dispenser does nothing with a glass bottle (DispenseItemBehavior$9.takeLiquid); its item does nothing here (BottleItem.use) |
| `fluid_place` | blocks/cauldrons.cpp; items/buckets.cpp | a dispenser does nothing with a bottle of water (DispenseItemBehavior$13.execute); its item does nothing here (PotionItem.useOn); a dispenser does nothing with a full bucket (SolidBucketItem.emptyContents) |
| `hit_ground` | entities/steps.cpp | - |
| `instrument_play` | - | its item does nothing here (InstrumentItem.play) |
| `item_interact_finish` | items/eating.cpp; blocks/shelves.cpp | - |
| `item_interact_start` | items/eating.cpp | - |
| `jukebox_play` | blocks/jukeboxes.cpp | - |
| `jukebox_stop_play` | blocks/jukeboxes.cpp (but not of one whose chunk is unloaded) | - |
| `lightning_strike` | - | no lightning is here (LightningBolt.tick) |
| `note_block_play` | redstone/detectors.cpp | - |
| `prime_fuse` | mobs/mob_monsters.cpp; entities/explosion.cpp | it has no mind here (SulfurCube.primeTime) |
| `projectile_land` | entities/projectiles.cpp | - |
| `projectile_shoot` | entities/projectiles.cpp | its item does nothing here (EnderEyeItem.use) |
| `resonate_1 .. 15` | blocks/sculk_sensors.cpp | - |
| `sculk_sensor_tendrils_clicking` | blocks/sculk_sensors.cpp | - |
| `shear` | mobs/mob_animals.cpp; blocks/hives.cpp; blocks/block_entities.cpp; blocks/mining.cpp | a dispenser does nothing with shears (ShearsDispenseItemBehavior.tryShearBeehive, ShearsDispenseItemBehavior.tryShearEntity); no leash is here (Entity.dropAllLeashConnections); shears take nothing off what a mob wears here (Mob.shearItem); it has no mind here (CopperGolem.mobInteract, SulfurCube.mobInteract) |
| `shriek` | blocks/sculk_shriekers.cpp | - |
| `splash` | entities/steps.cpp | no boat, no minecart (AbstractBoat.onAboveBubbleColumn) |
| `step` | entities/steps.cpp | - |
| `swim` | entities/steps.cpp | - |
| `teleport` | mobs/mob_enderman.cpp; mobs/mob_shulker.cpp; items/eating.cpp | - |
| `unequip` | mobs/pickup.cpp, items/inventory_actions.cpp, blocks/block_actions.cpp | - |
| `any (an enchantment's)` | - | no enchantment changes blocks here (ReplaceBlock, ReplaceDisk, SetBlockProperties) |
