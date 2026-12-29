# Game events and vibrations

What is done is told to whoever listens about: `Level.gameEvent`, and behind it the sculk sensor, the calibrated one, the
sculk shrieker, a mob that listens (they hear it as a *vibration*, which takes a tick a block) and the sculk catalyst (which hears
deaths, at once).

## Where things are

| Where | What |
|---|---|
| `tools/mcgen/gen_events.py` -> `game_events.hpp` | an event's row - how far it is told, its frequency, its tags -, what muffles, stops and answers a vibration; and `POSTS`: every method of the jar that posts one, with where this server does |
| `src/server/game_events.hpp` | `Listeners` (who listens, by chunk), `EventSource`, `Vibration`, `Vibrations`, `Ear`, `MobEar` and what a mob is told (`Told`, `Heard`), a player's `Warnings` |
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
nobody listens near. **That one test, `Listeners::any`, is also where a world is deaf** (the option `world.vibrations`: `Listeners::deafen`): the
listeners are listed as ever and nobody is told anything. So whatever tells a listener past `game_event` asks `Listeners::deaf` as well: a step on a sensor, and all that
a shrieker does (`try_shriek`, `shrieker_responds`), which a step sets off without a noise.

**Porting a class that calls `gameEvent(`**: post it, and enter in `POSTS` where. The generator stops at a method of the jar
that is not entered, one that is gone, and one that posts another event than it did. What has no owner here stays entered as
`left out: why` - whoever ports the boat finds its events by that word, and changes the entry and the table below.

- An entity that a hit may remove is taken down before (`shot_source`, `event_source`): a shrieker asks whose the shot was.
- `Level.destroyBlock` is `break_block`, which posts for itself; pass `by` where vanilla passes an entity.
- What moves is told of by `phys::Body` and by nothing else; a new way to move an entity ends with `tell_move` and
  `play_step`, or it is silent.

## Listening

`listeners_` has every sensor, shrieker and catalyst of the dimension's loaded chunks, each kind for itself: `new_gadget` adds one,
`free_block_entity` takes it out. Distances are from block to block, and the listener's radius is what counts.

**How far one listens now is kept beside its place** (`Listeners::set_reach`), so that whoever is busy is never looked at: nothing
while a vibration is on its way to it or its block takes none, no further than what it has already chosen in this tick, else its
radius. `Game::ear_listens` works that out, and is called wherever one of the three changes: `set_block` for the block's state,
`vibrations.cpp` for the rest. **Whoever gives a sensor or a shrieker another reason not to hear puts it there.** An event that no
kind about can hear (a sensor's click where no shrieker is, any shriek) is over before anybody is looked at.

An `Ear` is ticked only while something is on its way to it (`awake_ears_`, in the order the block entities were made): a
thousand sensors that hear nothing cost a tick nothing.

**What a field of them may cost is bounded**, for a field is as large as somebody builds it (`game.hpp`, by `may_ask` and
`tick_ears`): `kMostAsked` - what a tick asks of listeners, all events together; `kMostArrivals` - how many hear in one tick what
has come to them, `kMostAwake` - how many have a tick at all, the others a tick later; `kMostEarCopies` - how many copies of clicks,
shrieks and particles go out. All of a cube of ten thousand that hear one block break are within them, to the tick. What a client's
own packets post is counted with what they make heard (`may_be_loud`).

- What is heard in one tick is chosen in the next: the nearest, and of two as near the higher frequency - never by who was first.
- It arrives only where the three by three chunks about its listener tick.
- `stepOn` asks nobody whether they sneak (`force_vibration`), and what it brings is a candidate as any is: what is on its way stays.
- A resonance of frequency 0 stops a vanilla server; here it is none.

## A mob that listens

An allay and a warden (`DynamicGameEventListener`, whose place is an `EntityPositionSource`): each a kind of `Listeners` of its own,
listed by the column of chunks its mob is in, for as long as it is in the push grid (`enter_push_grid`, `move_in_push_grid`,
`leave_push_grid`: nothing else moves it). Where its ears are is asked of the mob when something happens near. A class that listens has

| | |
|---|---|
| a kind of `Listeners`, a row of `kMobListeners` | whose, how far about, how high over its feet; its tag of events (`getListenableEvents`) is a flag of `gen_events.FLAGS`, asked in `post_game_event` |
| a `MobEar` in what it keeps (`server/mobs/own/<family>.hpp`) | what is on its way to it (`VibrationSystem.Data`), made empty with its mind |
| the hooks `ear`, `can_hear`, `heard` | where that is; `canReceiveVibration`, which is handed a `Told`; `onReceiveVibration`, which is handed a `Heard` |
| the hook `told` | what it has beside that and is told at once: `Allay.JukeboxListener` |
| a call of `Game::tick_mob_ear(slot, row, m)` | `VibrationSystem.Ticker.tick`, where its `tick()` has it: ahead of `super.` in a warden's (`before`), behind it in an allay's (`after`) - both are run of a mob at rest, too. False: the mob is gone |
| `Game::read_listener(tag)`, `Game::write_listener(ear.heard, w)` | `listener` of its tag, in its `loaded` and `write`, with `"saves": ["listener"]` in its entry; the game time in it goes along with who crosses (`rebase_unread`) |

Who did it may be gone by the time it is there: then `Heard::who` is `kNone`, as where nobody did it. **What somebody broke that hung - a
frame, a painting, a cushion, a knot -, or an armor stand, dies in its own name** (26.4: `ENTITY_DIE` is of what died), and who broke it is
`EventSource::broken_by`, which `Game::kill_entity(row, by)` takes down: the shrieker's player and `Heard::who`
(`getLastDamagingEntity`). So a catalyst takes nothing of the breaker's, and blooms for a stand alone; and a warden hears no stand go,
for it lives and is nobody it would hunt, but a frame, and is angry at who took it down. One to which nothing is on its way
costs its tick two tests; what is asked of all of them together is `may_ask`'s, and what is shown of vibrations `ears_may_tell`'s.

## The shrieker, and the warden

Whoever may be warned is warned with everybody within sixteen blocks, by the count of the one who was warned most
(`WardenSpawnTracker`: `Player::warnings`, in the player's file since version 15, ticked with the player - in a frozen game
too).

**The fourth warning calls one up**: `Game::summon_warden`, vanilla's twenty tries (`SpawnUtil.trySpawnMob`), each at a floor
somewhere about. Vanilla makes a warden at each it finds and finishes it (`Warden.finalizeSpawn`, `TRIGGERED`), which is heard eighty
blocks about, and asks only then whether there is room for it. So

- a floor without room is that voice, a try at a time, and nobody is made for it here;
- what is asked is asked of one that lies in the ground already, a block high (`kObstructWarden`: the liquid and who is in the way; the
  blocks of one that stands);
- where there is room it is made with `SpawnReason::kTriggered`: it comes up, and its client has it do so from the first (the data of its
  `add_entity`);
- where there is room nowhere: `WARDEN_LISTENING_ANGRY`. The dark comes either way (`Game::apply_darkness_around`, a warden's own too).

What it is and does: `server/mobs/mob_warden.cpp`, its rows `tools/mcgen/mobs/warden.py`. **Whom it is angry at** is
`server/mobs/warden_anger.hpp` (`AngerManagement`), pure: suspects that are here, the angriest first and a player before anybody as
angry, and those it knows by their UUID alone - from its tag, or gone from here -, whom it looks for every other second. One that it was
after and that is gone it may be after still until then: it roars at them, where it saw them last (`seen`). **Whoever has
a warden notice something** calls `increase_anger` (which asks `can_target`) and `disturb`, as its hooks do.

## Held to vanilla by

- `compare.py block_probe -k sculk`: `sculk_sensors` (phases tick by tick, wool, range, two in a tick, water, what stands on
  one, amethyst, the calibrated one's inputs), `sculk_events` (what each of some forty things done beside a sensor tells),
  `sculk_shriekers` (four warnings - the fourth where a warden finds no floor, and again where every floor has no room, for vanilla's
  finds none either), and `sculk` (the catalyst). `compare.py mob_probe -k warden`: one that is called up, and all that it does then.
  Its steps with `heard=True` take each tick with a loop of a standing game behind it: what a block entity changed is shown a
  loop later. Whom a *player's own* tick makes heard (a step in the water, a bite) is counted in loops, not in ticks: keep the
  bots out of it, or let it be over within a step's action. A stack of more than an item allows is refused to a bot, and a step
  that has nothing in its hand compares nothing: look with `-v` that the event is there on both sides.
  **Posted here and seen by no step**: `STEP` and `SWIM` (whose sounds `mob_probe -k steps` compares: the same place in the code),
  `BLOCK_DETACH`, `ELYTRA_GLIDE`, and `ENTITY_ACTION` and `TELEPORT` (what does those two draws when, or where to). Nor what a creaking
  and its heart post, whose turns are drawn too, nor an eye of ender (it flies only where there is a stronghold): those are held by
  scenarios alone, `-k creaking_and_its_heart` and `-k eye_of_ender_shows`.
  Where a step summons something, `summon` puts it in the middle of a block; a coordinate written `f"{x}.5"` is a block off below nought.
- **How to see events**: the debug subscription `game_events`. An operator who asks for it (`mc.debug_subscription_request("kGameEvents")`)
  is told of every event that somebody was near enough to hear, by either server: put a sensor down, do the thing, and diff
  (a step with `heard=True`). New events are compared that way before they are called done.
- `tests/integration/run.py -k sculk`, `-k calibrated`, `-k listens`, `-k sneaks`, `-k told_of`, `-k told_to`, `-k warden`; `unit_tests`
  `Listeners.*`, `GameEvents.*`, `Steps.*`, `Warden*`.

## Where this differs from vanilla

- Beyond what a tick may cost (above) fewer hear, or later.
- A warden's tag may name whom it was angry at for as long as that lasts where vanilla's would not: somebody that is gone without having died
  is taken for one that may come back. Of a tag it takes 256 suspects. At who has left while what they did was on its way to it, or
  while it sniffed for them, it is not angrier.
- `kMostAsked` is one purse for a dimension, not one for a place: when a field of sensors has emptied it, whatever happens in the rest of
  that tick is heard by nobody in the whole dimension - a player far off sees a sensor that stays still for a step, a shrieker that does
  not answer it, a catalyst that does not bloom for a death. The next tick has a full one; what was missed is not made up for.
- `/warden_spawn_tracker` is not here (`/data get entity @s warden_spawn_tracker` is), nor the debug subscription
  `game_event_listeners`.
- A chunk that is unloaded stops its jukebox without the event.
- What an item was thrown by is known of a player's throw alone (`Thrower`).

## What is posted where

By event; the methods are `gen_events.POSTS`'s.

| Event | Posted in `src/server/` | Left out |
|---|---|---|
| `block_activate` | redstone/detectors.cpp; redstone/switches.cpp; redstone/dispensers.cpp; blocks/geysers.cpp; blocks/shelves.cpp; redstone/hoppers.cpp; redstone/pistons.cpp | - |
| `block_attach` | redstone/detectors.cpp; entities/leashes.cpp | - |
| `block_change` | items/transformers.cpp; redstone/dispense_items.cpp; blocks/candles.cpp; blocks/ice.cpp; blocks/jukeboxes.cpp; blocks/spawners.cpp; blocks/bells.cpp; blocks/dripleaf.cpp; blocks/campfires.cpp; entities/potions.cpp; blocks/cauldrons.cpp; blocks/growers.cpp; blocks/bookshelves.cpp; blocks/clicked.cpp; blocks/statues.cpp; redstone/switches.cpp; blocks/decorated_pots.cpp; blocks/crops.cpp; blocks/pots.cpp; blocks/lecterns.cpp; blocks/speleothems.cpp; blocks/signs.cpp; blocks/eggs.cpp; blocks/hives.cpp; entities/hanging.cpp; mobs/mob_fox.cpp; mobs/mob_rabbit.cpp | - |
| `block_close` | blocks/openables.cpp | - |
| `block_deactivate` | redstone/detectors.cpp; redstone/switches.cpp; blocks/shelves.cpp; blocks/geysers.cpp; redstone/pistons.cpp | - |
| `block_destroy` | mobs/mob_enderman.cpp; blocks/block_updates.cpp; blocks/mining.cpp; blocks/falling.cpp; blocks/block_entities.cpp; blocks/ice.cpp; blocks/attached.cpp; blocks/eggs.cpp; redstone/pistons.cpp | - |
| `block_detach` | redstone/detectors.cpp | - |
| `block_open` | blocks/openables.cpp | - |
| `block_place` | blocks/golems.cpp; blocks/creaking_hearts.cpp; redstone/dispense_items.cpp; mobs/behaviors_water.cpp; mobs/mob_snow_golem.cpp; mobs/mob_enderman.cpp; mobs/mob_turtle.cpp; mobs/villager_work.cpp; blocks/block_actions.cpp; blocks/candles.cpp; blocks/eggs.cpp; entities/boots.cpp | - |
| `bounce` | entities/steps.cpp | - |
| `container_close` | mobs/mob_shulker.cpp; blocks/block_entities.cpp; blocks/shulker_boxes.cpp; entities/vehicles.cpp | - |
| `container_open` | mobs/mob_shulker.cpp; blocks/block_entities.cpp; blocks/shulker_boxes.cpp; entities/boats.cpp; entities/minecarts.cpp; riding.cpp | - |
| `drink` | items/eating.cpp; mobs/mob_witch.cpp | - |
| `eat` | mobs/mob_animals.cpp; mobs/mob_camel.cpp; mobs/mob_horse.cpp (a llama's meal tells nobody: Llama.handleEating); items/eating.cpp; blocks/block_entities.cpp; mobs/mob_panda.cpp | - |
| `elytra_glide` | entities/damage.cpp | - |
| `entity_action` | mobs/mob_armadillo.cpp; mobs/mob_camel.cpp; mobs/mob_creaking.cpp; mobs/mob_nautilus.cpp; mobs/mob_ravager.cpp; mobs/mob_sniffer.cpp; mobs/mob_turtle.cpp; mobs/mob_wolf.cpp; mobs/mounts.cpp; entities/leashes.cpp | - |
| `entity_damage` | entities/damage.cpp; mobs/mob_shulker.cpp; entities/vehicles.cpp | - |
| `entity_die` | entities/damage.cpp; end/dragon.cpp; end/crystals.cpp; entities/item_spawners.cpp | - |
| `entity_dismount` | riding.cpp | - |
| `entity_interact` | mobs/interact.cpp; mobs/mob_sulfur_cube.cpp; mobs/mob_armadillo.cpp; blocks/shelves.cpp; entities/leashes.cpp | - |
| `entity_mount` | riding.cpp | - |
| `entity_place` | redstone/dispense_items.cpp; items/mob_buckets.cpp; mobs/mob_armadillo.cpp; mobs/mob_animals.cpp; items/spawn_eggs.cpp; blocks/spawners.cpp; blocks/trial_spawners.cpp; blocks/creaking_hearts.cpp; entities/item_spawners.cpp; end/crystals.cpp; entities/hanging.cpp; entities/cushions.cpp; entities/armor_stands.cpp; entities/boats.cpp; entities/minecarts.cpp; mobs/mob_evoker.cpp | - |
| `equip` | mobs/pickup.cpp, items/inventory_actions.cpp, blocks/block_actions.cpp | - |
| `explode` | entities/explosion.cpp; entities/fireworks.cpp | - |
| `flap` | entities/steps.cpp: a chicken's, a parrot's, an allay's whenever it is off the ground, and by the count of their ticks a bat's, a bee's and a phantom's; end/dragon.cpp | (a vex's never is: it has no physics while it moves) |
| `fluid_pickup` | blocks/cauldrons.cpp; redstone/dispense_items.cpp; items/buckets.cpp; items/bottles.cpp; blocks/hives.cpp | - |
| `fluid_place` | blocks/cauldrons.cpp; items/buckets.cpp; items/bottles.cpp | - |
| `hit_ground` | entities/steps.cpp | - |
| `instrument_play` | items/held_up.cpp | - |
| `item_interact_finish` | items/eating.cpp; blocks/shelves.cpp; entities/fishing.cpp | - |
| `item_interact_start` | items/eating.cpp; entities/fishing.cpp | - |
| `jukebox_play` | blocks/jukeboxes.cpp | - |
| `jukebox_stop_play` | blocks/jukeboxes.cpp (but not of one whose chunk is unloaded) | - |
| `lightning_strike` | lightning.cpp | - |
| `note_block_play` | redstone/detectors.cpp | - |
| `prime_fuse` | mobs/mob_monsters.cpp; mobs/mob_sulfur_cube.cpp; entities/explosion.cpp | - |
| `projectile_land` | entities/projectiles.cpp | - |
| `projectile_shoot` | entities/projectiles.cpp; entities/ender_eyes.cpp | - |
| `resonate_1 .. 15` | blocks/sculk_sensors.cpp | - |
| `sculk_sensor_tendrils_clicking` | blocks/sculk_sensors.cpp | - |
| `shear` | mobs/mob_animals.cpp; mobs/mob_copper_golem.cpp; mobs/mob_sulfur_cube.cpp; mobs/shearing.cpp; mobs/put_on_others.cpp; blocks/hives.cpp; blocks/block_entities.cpp; blocks/mining.cpp; entities/leashes.cpp | - |
| `shriek` | blocks/sculk_shriekers.cpp | - |
| `splash` | entities/steps.cpp; entities/boats.cpp | - |
| `step` | entities/steps.cpp | - |
| `swim` | entities/steps.cpp | - |
| `teleport` | mobs/mob_enderman.cpp; mobs/mob_shulker.cpp; items/eating.cpp | - |
| `unequip` | mobs/pickup.cpp, items/inventory_actions.cpp, blocks/block_actions.cpp | - |
| `any (an enchantment's)` | - | no enchantment changes blocks here (ReplaceBlock, ReplaceDisk, SetBlockProperties) |
