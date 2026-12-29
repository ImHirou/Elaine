# Riding

Who sits on whom, what a vehicle is asked, and what belongs to whom. Read it before anything that mounts, steers, moves or removes
something that may be ridden. Vanilla's side is `Entity.startRiding` ... `positionRider`, `LivingEntity.dismountVehicle`,
`ServerLevel.tickPassenger`, `ServerEntity.sendChanges`, `ServerGamePacketListenerImpl.handleMoveVehicle`.

## Who owns what

| What | Where |
|---|---|
| The relation: `vehicle`, `passengers` in vanilla's order | `entity::Riding`, `ents_.riding` (`src/entity/riding.hpp`), by slot: a record for who rides or is ridden, nothing for anybody else |
| The one test everybody else pays | `flag::kMounted` of a row (`ents_.mounted(row)`): it sits on something, or something sits on it. The pass over the entities asks `ents_.riding.none()` ahead of it - of each, for a boat may take somebody in within the pass |
| Places, room, who steers, where one gets off, what a tag says of riding | `gen::riding::kRows[type]` (`gen_riding.py`), from the jar's `EntityAttachments` and the classes that override something. A class that says anything new stops the generator |
| The arithmetic: a point turned and scaled, a camel's back, the way out | `src/phys/riding.*`, pure |
| On, off, sit, steer, tick, packets | `src/server/riding.cpp` |
| Boats and carts: hit, broken, what one holds behind a screen | `src/server/entities/vehicles.*` |
| A boat; a cart; pig, strider, camel; horses; a nautilus | `server/entities/boats.*`, `server/entities/minecarts.*`, `server/mobs/mounts.*`, `server/mobs/mob_horse.cpp` + `horses.hpp`, `server/mobs/mob_nautilus.cpp` |
| What a boat and a cart show (`VehicleEntity` and below) | `entity::Hull`, `ents_.hulls`, written by `Store::set_*` only |
| What a mount shows | `Cold`: `boost_time`, `mount` (`mount::kDash`, `kSuffocating`, `kChest`), `horse`, `horse_variant`, `llama_strength`; `Store::set_boost_time`, `set_mount_bit`, `set_horse_flag`, `set_horse_variant`, `set_llama_strength`. The tracker knows all of these already |

By slot, never by row, for anything that is kept: rows move. `entity::BySlot<T>` (`entity/by_slot.hpp`) is the pool for a record that
few entities have: `make`, `find`, `drop`; no reference to one is held across a `make`.

## On and off: one way each

- `start_riding(row, vehicle, force, event)` is `Entity.startRiding` of its class. `force` (a tag, `/ride`, an arrival) asks neither
  `can_ride` nor `can_add_passenger`. Nothing else calls `ents_.board`.
- `stop_riding(row)` is `Entity.stopRiding`: the relation ends first (`remove_vehicle`), then who lives is put where the vehicle says
  (`dismount_location`). `remove_vehicle` alone is for a player that is sent elsewhere: it is where it is until it is there. `eject_passengers(row)`: the last first. `unride(row)`: what `setRemoved` does, called by `remove_entity`
  for whatever is removed; `leaves` where riders go with it (a chunk, a dimension).
- `remove_entity(slot, leaves)`: whoever takes something out with its chunk or for another dimension says so. Else a boat or a cart spills
  what it holds; either way screens that show it close (`hold_gone`), and `boat_gone`, `horse_gone` ... have only their own records to drop.
- `removed_` is the slot of what is going, for as long as that takes: who gets off it is put beside where it was, not where it lets off.
- Where one gets off is `dismount_location`, by `kRows[type].exit`: the places in vanilla's order, each asked for a floor (`floor_height`)
  and for room (`can_dismount_to`) in each pose, and what fits first is the pose it is left in; nothing fits: on top (a horse: where the
  horse is). What a block is to somebody looking for a floor is `world::collision_reach`, which knows moving blocks and lids too.
- **A class that does something as somebody gets on or off** (`addPassenger`, `removePassenger`) has `ClassHooks::boarded` and `got_off`,
  called behind the relation's change and ahead of what the game is told of it; not where the rider goes with its chunk. A player who
  quits gets off first (`remove_player`: `PlayerList.remove`'s `stopRiding`), and only then what was theirs alone leaves with them.
- Behind either of them ask for rows again (`by_slot`): what follows from a dismount may make or remove an entity.
- A player that gets on is put in front, unless a player sits there already. The first passenger steers.
- `Entity.boardingCooldown` is a short list (`boarding_`), not a field of everybody.
- **Out of a tag** (`Passengers`: `/summon`, a spawner) everybody is made by `summon_with_riders`, all of them or none; a list and not a
  call in a call, a thousand at the most. But not whoever is named for what carries nobody (`kCarriesNobody`: a marker, a bolt, a lead's
  knot), nor the second with one UUID: vanilla adds them to no level. A spawn egg's tag and a hive's bee say nothing of riders in vanilla either.
- Who gets on a horse of any kind is turned as its head was when its last tick began (`horse_boarded`): not at all, on one that has had none -
  it was made just now, or came out of its chunk with its rider.
- **A loop over several** that takes one of them away - to another dimension, out of the world - may have taken who sat on it as well: it
  asks for each by its slot as its turn comes, and passes over who is gone (`/tp`: `each_across`; vanilla counts them all the same).

## The tick

`ServerLevel.tick`: a vehicle, then its passengers, depth first, each behind the one it sits on - inside our pass over the movers:

1. A rider's own place in `tick_order_` does what comes before a tick (despawning) and is passed by.
2. A vehicle's place runs its tick (`tick_living`, `tick_boat`, `tick_minecart` ...), then `tick_passengers(slot)`.
3. `ride_tick` is `Entity.rideTick`: velocity nought, its whole tick, then `position_rider` if it still sits there; no fall distance.
   A player's: shift held (`wantsToStopRiding`) gets it off.
4. Who is mounted, or is a vehicle, never rests: `sleep` refuses it, `start_riding` wakes both.
5. `Entity.tickCount` is counted by the pass (`Mover::born`), and a rider has its tick apart from its place there: the place takes one off,
   `tick_out_of_turn` puts it on. A rider whose tick does not come (its chunk or its vehicle's does not tick) waits in all it counts
   (`rider_waits`). Whatever ticks an entity from anywhere but the pass goes through `tick_out_of_turn`.
6. What nothing moves here (`kMoverNone`) has no place in the pass: who sits on it is ticked behind all the others (`still_mounts_`).
7. In a game that stands (`/tick freeze`) what a player sits on ticks all the same, with everybody on it (`tick_steered_frozen`) - and a
   portal that it is in counts and takes it (`handle_portals`, which asks `ticks_frozen`).

Not as vanilla has it: who gets off because it is under water does so behind its tick, not in the middle of it (`leave_underwater`).

A tick function of a vehicle therefore does **not** touch its riders, but where vanilla's own tick does (a boat that has been under
water for sixty ticks: `eject_passengers`). It moves itself; the core moves who sits on it.

## Who steers

`controlling_passenger(row)`: by `kRows[type].driver` - nobody (a cart), the player in front of a boat, the player in front of what is
saddled (or holds the item on a stick) or wears its harness and is not kept where it is (a happy ghast), else a mob that rides in front of a
mob. `driver_of(row)`: that, if it is a player.

- **A player steers**: its client moves the vehicle (`Entity.isClientAuthoritative`) and says where it is (`move_vehicle`). Here the
  vehicle has no velocity and does not travel; a mob has no thought (`isEffectiveAi`), and `mount_ridden` / `horse_ridden` run in
  place of it (`LivingEntity.tickRidden`: how it is turned, its boost). Everything else of its tick goes on: blocks, fire, health,
  who it pushes.
- How a ridden mob is turned is `turn_ridden(row, yaw, pitch)` ("`yRotO = yBodyRot = yHeadRot = getYRot()`"), of a class that has a
  `tickRidden` of its own by its hook (`ClassHooks::ridden`: a happy ghast turns by eight hundredths of the way a tick); what its rider presses is
  `players_[driver].input`.
- What throws it is that client's to add, too: of an explosion it is told by the vehicle's id (`add_entity_motion`, since 26.4), and the
  vehicle is thrown by nothing here. And **who sits on something is thrown by no explosion** (`Entity.isPushedByExplosions`).
- What the client reads to move it has to be told: attributes (`movement_speed`, `jump_strength`, `step_height`), the boost time, the
  saddle (its equipment), the horse's flags.
- **A mob steers a mob** (`Mob.getControllingPassenger`: whoever sits in front and is no slime, on a mob whose tag does not say NoAI):
  - *Whom it is asked of.* A goal, a behaviour that goes somewhere asks `getNavigation()` and `getMoveControl()`, which are its
    vehicle's - and where that steers another, that one's, all the way down (`Game::walks_for`; what an operator is told of its path, too):
    `MobTick::way()` is the mind to send there, `goer()` who it is that walks (`mob-ai.md`, "Mind and body"). Its own
    navigation, controls and head are ticked all the same - its own path, if it had one as it got on, moves what it sits on
    (`ai::nav_tick`'s `moves`) -, and its head is held to its body while its *vehicle* is on its way. The way is found with the vehicle's
    maluses, a place to go drawn with the rider's own (`getPathfindingMalus`) - but on a strider, which hands on its own.
  - *What the vehicle still does.* Its goals that move, jump or look are off (`Game::update_control_flags`, on every fifth of its ticks:
    so for up to five they are not off yet, nor on again), its targets are not: a spider with a skeleton on it is after whoever it would be,
    and does nothing about it. A stroll and a leap ask besides (`Goals::steered`), a spider's attack whether anybody sits there at all.
    Its body does not follow its head (`carries_mob`). A Brain is not among what is off: a camel husk that a husk steers thinks of a stroll all
    the same, and goes where the husk's next look sends it; what its classes ask is that it lies down of itself for nobody who steers it
    (`random_sitting_can_start`) and panics under no mob (`isMobControlled`: `camel_panic_can_start`, a zombie horse's `run_crazy_can_use`).
  - *When.* The vehicle has its tick first: what a rider wants is walked in the next one.
  - *Who hits.* A rider reaches as far as its vehicle is wide (`getAttackBoundingBox`); who is hit on a mount is hit over the seat
    (`LivingEntity.getHitbox`): both `within_melee_range`. A shot goes through everybody of its owner's vehicle until it has left them all.
  - A vehicle that has no mind here is not steered: its rider asks itself, and goes nowhere.

## Who comes on whom

A mob's `finalizeSpawn` may make another and sit on it, or have it sit there: `server/mobs/jockeys.cpp`, called from `finalize_monster`,
`finalize_spawn` and a class's own `finalize` (a drowned's: `mob_drowned.cpp`) at the place its class has among the draws. All of it goes by
slot: whoever calls one of these asks for the row again.

| Who | Draws | Made |
|---|---|---|
| A young zombie of any kind (`come_on_chicken`; not where `SpawnGroup::can_spawn_jockey` says no) | 0.05: a chicken within five blocks sideways and three up or down that nobody rides (`chicken_near`: the first by section, `jockeys::before`), if there is one; else 0.05 | a chicken, `JOCKEY` |
| A spider, not a cave spider (`carry_skeleton`) | `nextInt(100) == 0` | a skeleton, for the reason the spider came |
| A husk that comes by itself, where a camel husk has room (`come_on_camel_husk`; each of a group) | 0.1 | a spear in its hand; a camel husk (`force`), a parched behind it |
| A drowned that comes by itself (`come_on_nautilus`) or with a structure (`worldgen/mobs.cpp`) | with a trident 0.5, grown, not where drowned are many | a zombie nautilus |
| A zombie horse that comes by itself (`carry_zombie`) | - | a zombie, whatever it held a spear in its hand |
| A strider | `mob_strider.cpp` | a zombified piglin with a saddle and a stick, or a young strider |

- **Who came with a spear runs at whom it is after by its mount's `chargeSpeedModifier`** (`Goals::charge_speed`: four times a camel husk's pace, 1.4
  times a zombie horse's), two blocks further off and back; how fast it comes on, which is what its spear hurts by, is what is under them all goes
  (`known_speed`).
- **A chicken that somebody came on** (`ChickenOwn::jockey`, `IsChickenJockey`; `set_chicken_jockey`) lays nothing, is gone where nobody is near, is worth
  ten points, and stays one when its rider is gone.
- **One that becomes another** (`convert_mob`) hands over its seat and who sits in front on it: `hand_over_seats`.
- **What a structure comes with** is made with `Passengers` (`make_generated_entity`). A chunk in the making saves a young zombie's chicken in the
  middle of its `finalizeSpawn`, and the zombie with it as it is then: with no weapon, no shell, none of its attributes (`worldgen/mobs.cpp`; drawn all the same). A loot table may ask what somebody dies on (`loot::Who::vehicle`): a zombie
  on its horse and a husk on its camel leave something more.
- Every caller of `startRiding` in the jar and where it is here: `ServerPlayer`, `Piglin`, `Shulker` (of themselves: `start_riding`); `RideCommand`,
  `EntityType.loadEntityRecursive`, `AbstractBoat`, the carts, the hands on a horse, a pig, a camel, a strider, a nautilus, a cushion (their own files); `Zombie`, `Spider`, `Husk`,
  `Drowned`, `ZombieHorse`, `ConversionType` (above); `Raid`, of who comes on a ravager (`raids.cpp`: `spawn_wave`). `SkeletonTrapGoal` is a skeleton horse's
  (`mob_horse.cpp`), `Mount` a young piglin's on a young hoglin (`behaviors_piglins.cpp`; it gets off by `DismountOrSkipMounting`, and
  where its brain is about no ride any more), `HappyGhast` a happy ghast's (`mob_happy_ghast.cpp`). In nobody: a leash.

## What a client says

- `player_input`: `Player::input` has all of its keys (`sb::PlayerInput::k*`), `shift` the one everybody asked for before.
- `move_vehicle`: `on_move_vehicle` holds it to what it may be and moves the vehicle for everybody (a boat's fall: `boat_moved`), or
  sends it back (`cb::MoveVehicle`): too far in a tick, wrongly, into something, by the rules a player on foot is held to
  (`physics.md`, "What a client says of its place"; `phys::steered_goes`), and no mode, no gust and no rule excuses anybody. One that hangs in
  the air is counted (`Player::Aloft::vehicle_floats`, `tick_aloft`): by *its* weight - a boat for a hundred and sixty ticks -, but not a
  grown happy ghast (`isFlyingVehicle`), and whoever steers it is put out for it. Who sits there and does not steer is told where it is, once a
  second or whenever that is a block off. It is listened to only of what that player steered as its last tick ended (`Player::steers`). The
  way it went is left in the vehicle's `Body` (`moves`, `last[0]`; two packets in a tick are one way), for the blocks on it, which the
  vehicle's tick asks; `Kind::steered` is what makes `phys::move` leave the ground and the fall to `steered_moved`. `paddle_boat`: `boat_paddles`. `player_command`: `on_riding_command` - a jump begins or ends
  (`horse_jump`, `mount_jump`), the inventory of what one sits on (`open_hold`, `open_horse_inventory`) -, each of a class entered by family by
  its hooks (`can_jump` and `jump`, `open_screen`).
- A rider's own movement packets turn it and nothing else.

## What others are told

`set_passengers` when the list changes, before anything else of that entity's tick, and in the pairing bundle: of what it carries, then of
what it sits on. A passenger has no movement of its own: it is told how it is turned, its data, its head; its first update on its own feet
is `entity_position_sync`. A vehicle is shown as far as the farthest of all who sit on it (`Tracker::passengers_changed`). The rider's own
client is sent `set_passengers` by `start_riding` and `stop_riding`, and is told of its mount what a mount's own client would be: its
effects (`tell_effects`, `effect_to_riders`) and all of its attributes, of which whoever merely sees it is told few (`Tracker::set_cameras`,
`tell_own_attributes`; vanilla tells everybody). Like anybody it is told nothing of what it is not shown yet: who joins on a horse, or comes
from another dimension on it, sits there before the chunk under it has been sent, and has all of that with the horse itself. And what is
made and ridden in one tick is shown to who gets on it there and then (`Tracker::show_now`), as vanilla shows it to everybody.

## Whom it touches

Who sits on the same thing (`same_vehicle(a, b)`) is not pushed, not hit by what the other shoots, no wall to it. What carries somebody is
not pushed (`!isVehicle()`). A rider is, and pushes, but has none of it: its next tick begins with no velocity. It crams nobody. A boat and
a cart push and are pushed whoever sits in them: `push_by(who, by)` is `who.push(by)` of its class (`boat_pushed`,
`cart_pushed`; `push_apart` of none's own), `pushable(row)` `isPushable` of its class. Boats and carts are in the push grid, with what lives: a search of it that wants
the living asks `living(row)`. `pushables_in(box, but, slots)` is `getEntities(but, box, Entity::isPushable)`, without who is a spectator; `pushables_by(slot, box, slots)` is
`getEntities(it, box, pushableBy(it))`, which asks the teams of both too. A boat and a cart are stopped by
whoever can be pushed (`canVehicleCollide`), which `walls_in` knows of them by who moves: give `phys_world` the slot of the one that does.
An armor stand pushes a cart, once a tick, from the cart's side (`stands_push`): a stand that nothing moves has no tick here.

**How somebody moves** - what a shot is given of who shoots it, how hard a spear comes on, what a berry bush and a relative `/tp` ask - is
`known_movement(row)` and `known_speed(row)`, never `Player::known` or a row's velocity by itself: a player that does not steer moves as
what it sits on does, and what a player steers as that player's client says. How fast a cart goes is how far it came in its last tick
(`Cart::went`: `computeSpeed`), for its rail may leave it five times that as velocity; to a spear so is anybody else's, a boat's and a
dragon's too (`note_known_speed`, by whoever ticks it: `speed_asked`), and to all else it is the velocity (`architecture.md`, "What differs"). A held spear that comes on fast enough gets whoever it
touches off (`stab_attack`'s `dismounts`), and touches nobody who sits with its holder. Who rides lands no critical hit and does not lunge.

## What a vehicle has to answer

| Question | A table | A hook |
|---|---|---|
| Where who sits on it sits | `seat`, the points - which go with its size, where a pose or a state gives it another one (`Game::seat_of`: a pufferfish, a lid) | `horse_stand_anim`; `boat_turns_rider` behind it |
| How many, and when none | `room`, `eyes` | `boat_eyes_in_water`, `mount_eyes_in_lava` |
| Who steers | `driver` | - |
| Where one gets off | `exit` | `cart_direction` |
| Its tick | - | `tick_boat`, `tick_minecart`; `mount_ridden`, `mount_step`, `horse_ridden`; `ClassHooks::ridden`, `after` |
| The right button | - | `boat_interact`, `cart_interact`, `mount_interact`, `horse_interact` (`kPass`: the rest is asked); `ClassHooks::interact` |
| It is made, it is removed | - | `boat_made` / `boat_gone`, `cart_made` / `cart_gone`, `horse_made` / `horse_gone`, `mount_gone`: called for you by `summon`, by a chunk that comes, by `remove_entity` |
| Its item, a dispenser with it | - | `use_boat`, `dispense_boat`; `use_minecart_on`, `dispense_minecart`; `use_food_on_stick`; `dispense_chest` |
| Its tag | - | `read_*_tag` (into `EntityTag::boat`, `cart`, `horse`, or its `cold`), `take_*_tag` once it is there, `write_*_tag` (`all`: every key, as `/data get` has them; else what is not as it is made) |

**A boat, a cart, made by an item**: `summon(type, x, y, z, yaw)` is `EntityType.create` and `addFreshEntity`; `take_stack_components` puts the
stack's name on it. **Hit**: `hurt` comes to `hurt_vehicle`, which is written; a class's own say is `cart_breaks_of` and `cart_destroyed`.
**What it wears**: a saddle, a harness, a nautilus' armor by hand is `equip_on_target`, off again by shears `shear_equipment`
(`server/mobs/put_on_others.cpp`), from a dispenser `dispense_equipment` - all of them asked for every mob (`interact_on`): a `*_interact`
lets such a click pass. Which items is the table's (`gen_combat.py`: `kPutOnOthers`, `kShornOff` and the sound of it - a horse's armor and a
llama's carpet are put on in a screen, and shorn off as the rest); who may wear what is `can_use_slot` (`server/mobs/pickup.cpp`),
`saddled(row)` asks - and a class entered by family says it by its hooks: `can_use_slot`, `dispenser_slot`, `saddle_sound`. Shears take one piece a click, of what is worn in its own slot, in the order of the slots, of who carries nobody, by who does not crouch, and none that is
cursed to stay but for a creative player; what is taken falls from the middle of the seats (`phys::mean_point`).
**What it holds**: `make_hold(slot, 27)` in `boat_made` / `cart_made`; `open_hold`, `unpack_hold` before anybody looks, `hold_changed` behind any change,
the tag by `read_hold_tag` / `take_hold_tag` / `write_hold_tag`.

## Death, chunks, dimensions

- Whatever is removed lets everybody off first. A rider that dies gets off where it was; one whose vehicle died is put beside where that was.
- An entity is saved with what it sits on, in the chunk of what rides nothing: `write_group` is that one's record and behind it everybody
  on it and on those, a list and not a nest (`server/save/persist.cpp`), `read_group` makes them again, `take_group` takes them out of
  the world. `collect_entities` leaves out who rides. Whatever keeps or sends an entity uses these three, never `write_entity` alone.
- What exactly one player rides (`only_player_on(root)`) is that player's: it is in the player's file (`PlayerData::vehicle`) and in no
  chunk's bytes, leaves with the player and is made again behind the join (`bring_vehicle`).
- **In one of the two at every moment.** Vanilla writes chunks and players in one go, here each has its own time. So a chunk keeps what
  is ridden until the player's file has it, with everybody who is on it (`file_has_vehicle`) - which it does within seconds
  (`keep_vehicles`) -, and that file is not written without it before a chunk is written with it (`vehicle_let_go`). It may be in both,
  after a server that ended between: whoever is read second is passed over, for a UUID is here once.
- **What is moved at once** (`Game::teleport`: `/tp`, a gateway, a pearl) gets off what it sits on, and takes with it who sits on it,
  each as far from it as it was (`teleport_riders`); whoever steers it is told where to as its own client would be (`tell_riders`). A
  place that is no `TeleportTransition` - where one sits, where one gets off, what a block that grew pushes up - passes `rides_on`.
- To another dimension a vehicle and its riders go together, and arrive together, a loop later (`dimensions.md`, "What crosses"):
  `cross_entity` notes who sits on whom (`seats_in`), `riders_cross` has everybody get off, as vanilla does, and only then is the record
  written: each goes from where it was put, as far from where the vehicle goes as that is from the vehicle, and is made there (`read_group`
  with a place), to sit on it with its next tick - and so goes whoever looks through it (`Arrival::beside`). Who rides uses no portal: the vehicle does.
- Who lies down to sleep, becomes a spectator, eats a chorus fruit, or is a shulker that goes elsewhere gets off first.

## Tests and probes

- `tests/unit/riding_test.cpp`: the lists, the seats and the ways off against numbers worked out by hand from the jar's expressions, what
  the tracker tells, the packets. `tests/unit/wire_test.cpp` has the widest of each.
- `tests/integration/run.py`, "who sits on whom": what holds of any mount, with pigs, sheep and hens. A mob with `NoAI` has no weight, hangs
  where it is put, and is as good a mount as any; in a game that stands (`wet_start`) only what a player sits on ticks. `_gets_off` is the
  sneak key and the place that puts one at; `crossed(..., rides=True)` takes the place it gets off to in the level that is left; `_sees` is
  `settle` for who looks on. Who crosses by a portal is on its way until the other side is made: `who_has_the_mount_with_them_leaves_on_the_way`
  has players leave in between.
- `tools/vanilla/ride_probe.py`: a hen on every kind that stays, every kind on a pig, to the bit; where one gets off, some 140 times; stacks, a
  player, falls, the nether, `move_vehicle`. `command_probe.py -k ride`: what `/ride` answers. A vehicle's own ways are in a probe of its own.

## A cart

`AbstractMinecart` and the seven below it (`server/entities/minecarts.*`; how one runs: `src/phys/minecart.*`; what a rail is:
`world/rail.hpp`). What it keeps beside its row is a `Cart` by its slot (`carts_`), what it holds a `Hold`, what it shows a `Hull`.

**Its tick** (`tick_minecart`), in vanilla's order: the hit it forgets; `phys::cart_run` - along its rail (`moveAlongTrack`) or off it
(`comeOffTrack`); what it came down on; an activator rail (`activate_cart`); `phys::cart_settle` - what the blocks it is in do, which way
it is turned; whom it meets (`cart_takes_in`); the fluids; then what its class does. There is no `Entity.baseTick` in it: a cart that
burns is not hurt for burning, only by each block of fire, lava and cactus it is in, and with no cooldown (`cart_took`).

- **The run is vanilla's own expressions**, held to a recording to the bit (`minecart_test.cpp`; `physics_probe.py`, the lot `^cart_`). What
  is not pure is asked before and handed in (`CartRun`): who sits in it and what that presses, how full it is, a furnace's push.
- **It rests** when a tick left every bit of it as it was but a velocity too small to take it anywhere, with nobody in it and nothing of
  its class to count (a fuse, a fire, a hopper that is open, a spawner). What it had left of that velocity it keeps, where vanilla's
  goes on getting less: `Motion` alone says so. A cart that moved and has come near wakes it (`cart_takes_in`: it is the resting one's
  to push, too), and so do a hit, whoever pushes it and a block that changes about it.
- **What follows a run may remove it** - a rail that lights it, a command that kills it, a fall: ask by its handle (`here()`).
- **A rail that asks** (`server/redstone/rails.cpp`): a detector rail looks at the carts in its box (`cart_on_rail`, by `CartKind`), when one
  runs over it and twenty ticks later; a comparator reads a cart's command block, or else how full what stands there is.
- **A hopper and a cart**: whatever asks for a container at a place asks `any_container_at`, which is the block's or, where there is none,
  one of the entities' in that cell (`entity_container_at`: a cart or a boat that holds something), by a draw. A hopper's block and a
  hopper's cart suck by one function (`hopper_suck`, a `Sucker`).
- **A command block and a spawner are the block's own state** (`CommandBlockState`, `SpawnerState`), and one function runs either
  (`perform_command`, `spawner_tick`). The source of a cart's command is `Source::cart`: `@s` is that cart (`entity_of`).
- **TNT**: `lights_tnt` says which hits light one instead of breaking it, `tnt_cart_shot` and `tnt_cart_fell` are asked ahead of a hit and a
  fall. Its blast spares rails and what is under them (`BlastRule::kSparesRails`), and it is out of the world's way while it goes off.

- **What the client of who sits in one is told** is what everybody is who sees the cart: its movement and its place every third tick
  (`EntityType`: an interval of 3, its deltas tracked), and its client puts them where the cart is. Of themself they are told once, as they
  get on and as they get off (`player_position`), and nothing while it runs (`ServerEntity.sendChanges`; packet for packet: `cart_probe -k rides`).

Compared by `block_probe -k carts` (what a cart does to rails, hoppers and comparators), `cart_probe` (the seven, who gets in, what breaks
one, a dispenser) and `physics_probe` (the run).

## A pig, a strider, a camel (`server/mobs/mounts.cpp`)

- **`mount_interact`** answers for a pig and a strider only what is of getting on (saddled, nobody on it, not its food in the hand, not
  sneaking: `SUCCESS`, whatever comes of `start_riding`), and all of it for a camel and a camel husk (`camel_interact`, `mob_camel.cpp`): there a
  saddle in the hand comes before getting on, so it asks `equip_on_target` itself.
- **`mount_ridden`** is all of `tickRidden` for the four of them. A camel's is `AbstractHorse`'s too (`horse_ridden` is not called of one): it is
  turned as its rider - but while it lies or gets up (`camel_holds_still`), when it stays as it is (`getRiddenRotation`). It does not get up by
  its rider's pressing forward: `Camel.tickRidden` asks `controller.zza`, which nobody sets of a `ServerPlayer`; the client has its own do so.
- **What is on a stick** (`use_food_on_stick`): `controlled_vehicle` of its type, `ItemBasedSteering.boost`, the wear. `steering_` holds a row while
  it runs and is ticked by `mount_ridden` alone (a pig whose rider lets go of the stick waits with it, as vanilla's does); `Cold::boost_time` is
  only what the client was told. How much faster that is is the client's reckoning (`boostFactor`). It is kept with the pig or the
  strider (`item_based_steering`: `ItemBasedSteering.save`), and goes on where it was.
- **A dash** (`dashes_`): `set_dashing` is the one writer of `mount::kDash`, for a change of it - on or off - begins the cooldown where there is
  none (`onSyncedDataUpdated`). `mount_step` ends it and counts it down, called by `tick_living` behind the rest of a camel's tick, ridden or not.
  The server never refuses one for its cooldown: `canJump` is a saddle and that it stands; the client counts for itself.
- **What a mount of your own needs of its mind**: the goals of a mob that a player steers do not run (`tick_living`); with a mob in front, or a
  player who does not steer, they do - and `RandomStrollGoal` asks `hasControllingPassenger` (`Goals::steered`), `LookAtPlayerGoal` and
  `SetEntityLookTarget` leave out who sits on it, a camel's look control and `RandomSitting` who steers it.
- **Water** bears a horse and a camel that carry somebody (`phys::Kind::floats_ridden`), if nobody steers it: else it is its client's to float.
- **A happy ghast** (`server/mobs/mob_happy_ghast.cpp`): a hand puts its harness on (`put_on_others.cpp`), a hand without anything it takes gets
  on a harnessed one, four sit on it, and the first of them flies it - its client does, and `on_move_vehicle` takes its word as of any other
  mount. **It stays where it is** (`still_timeout`, shown as `STAYS_STILL`) for as long as a player stands on it - who sits on another happy
  ghast does not count -, for ten ticks behind that, and for ten when somebody gets off: then nobody steers it, whoever sits on it, every
  update says where it is and not how far it went (`flag::kPrecise`), and it is a wall (`physics.md`, "Who is a wall"). As that begins
  `set_still` says at once where it is, ahead of the tick's own update. `getRiddenInput`, `getRiddenSpeed` and `isFlyingVehicle` are not here: the first two
  are the client's reckoning, and nobody is thrown out for floating on something.
- Compared by `mount_probe.py` (`-k pig|stick|strider|camel|dash|husk`). What carries a player has a tick with every loop, in a frozen game too:
  what comes of a step is asked once it has come to rest, and what is counted is counted when nobody sits on it.

## A nautilus (`server/mobs/mob_nautilus.cpp`)

All of it is behind its class's hooks (`mob-ai.md`), and of both, the living and the zombie: a mount that comes by family is written like it.

- **Tame, a hand that holds no food of it gets on**, saddle or none - and who gets on is steering it only with one (`kDriverSaddle`): else its
  brain swims about with them. One that did not get on after all takes its home from it (`doPlayerRide`).
- **It is turned half the way** to where its rider looks, every tick (`ridden`); a horse the whole.
- **Its dash** (`NautilusOwn`): `set_dashing` is the one writer of DASH, for a change of it, on or off, begins the forty ticks of its cooldown
  where none runs (`onSyncedDataUpdated`). It is seen for six ticks, wherever it goes; when the forty are over it is heard. The server refuses
  none for its cooldown, and what a dash does to where it goes is its client's: `on_move_vehicle` takes that for what it is.
- **The player in front breathes** (`BREATH_OF_THE_NAUTILUS`, sixty ticks, ambient): given where they have none and in each fortieth tick of the
  game, by its tick and not by getting on - so a rider of one that is not saddled has it too, and a mob none.
- **Its home** (`leashes.md`, "A home") is where it is as nobody rides or leads it: thirty-two blocks, sixteen of one with a saddle on, which
  move with it once it is eight more than that away. What is ridden keeps the one it had.
- **Its screen** is a horse's without a chest (`open_mount_screen`): `NautilusInventoryMenu` has the same two places.
- Compared by `mob_probe.py -k nautilus` (`tools/vanilla/mob_steps/nautiluses.py`).

## Not here

`NewMinecartBehavior` (an experiment that is off).

## A boat

`AbstractBoat` and what is below it (`server/entities/boats.*`; how it goes: `src/phys/boat.*`). A raft is a boat that seats its riders
higher, a chest boat one whose second seat is a `Hold`; the twenty-two types and their items are one name each.

**Its tick** (`tick_boat`), in vanilla's order: what it is in (`phys::boat_status`: in water, under it, under water that runs, on land, in the
air), sixty ticks under water and everybody is out, the hit it forgets, the base tick, how it floats and moves, the blocks it is in -
**twice**, as vanilla asks them: a cactus counts double, and so does the push of a column of bubbles -, the bubbles, its paddles, who is
about it. A boat that a player rows does all of that but float and move, and has no velocity.

- **What it is in** is asked of three rows of cells: those its top is in (a thousandth of a block higher), those its floor is in, those
  under its floor, a block out to each side. On land its friction is the mean over the blocks whose shape is under it
  (`world::block_meets`) - a lily pad is none, so on pads alone it is in the air. On ice that is 0.98, and it slides for as long as that says.
- **Out of the air into water** it is put on top of the water at once, if there is room for it (`boat_float`), and has no speed up or down
  then; how far up that is looked for is how fast it went down when its last move was over (`BoatWay::last_yd`: `lastYd`, which
  `checkFallDamage` writes behind what the blocks did - `phys::boat_effects` -, so whoever moves a boat by other means calls `boat_moved`).
- **No fall hurts it or anybody in it**, and it lands on nothing: `Kind::boat`, asked where a fall ends (`check_fall_damage`). Of the two times
  that its blocks are asked the first alone counts how far it fell. What a bounce loses of it
  is `Kind::air_drag` (a boat's 1, a cart's 0.95).
- **Hurts have no cooldown** (`VehicleEntity.hurtServer`): each block of fire, each cell of lava, each cactus is a hit (`boat_burnt`;
  `Body::cacti` counts those).
- **Bubbles** (`kBubblesBoat`): inside a column it is pushed as anybody is; over one `phys` says only that it is there
  (`Body::over_bubbles`), and `boat_bubbles` counts the sixty ticks. The event it then sends is what a client that rows it goes by.
- **What its blocks say** beside the hits is taken in `boat_burnt`: what it stands on is told (`stepped_on`), and powder snow freezes it for
  good - only what lives thaws by itself. It is in up to nine cells that are told of who is in them (lily pads): `Body::told_at` has four,
  `Scratch::told_past` the rest, which `tick_boat` reads at once.
- **At rest** (`kAsleepBoat`): a tick that left every bit of it as it was, with nobody in it or about it - and not in a portal
  (`portal_counts`, which mobs and items ask too: its wait begins anew with every tick in there), nor on what is told each tick that it is
  stood on (`Body::stepped`: ore, a sculk sensor). The pass then asks one thing of
  it, who is within its reach (`boat_stirs`) - a cow that walks up touches nothing, so nothing else would wake it. One that slid takes
  minutes to rest: its speed sideways is a tenth less each tick, down to the smallest double there is.
- **It is a wall** (`physics.md`, "Who is a wall") that moves: `wake_at_wall` behind every tick that took it anywhere (`Boat::at`).

**Who sits in it**: `boat_turns_rider` behind `Entity.positionRider` - a mob looks where the boat does, one of two animals across it by its id,
a player at most 105 degrees aside, a breeze as it likes. Nobody gets in while its eyes are under water (`boat_eyes_in_water`: as its last
base tick found, `Kind::eyes`). A rider is in no water that stands lower than the rim (`dry_below`, `phys::World::fluid_from`: whoever makes a
`phys::World` for somebody hands `phys_world` its slot, or that is lost) - which is what `isInWater` asks; the water's own `EXTINGUISH`
(`WaterFluid.entityInside`) asks for its box, so what burns goes out in a boat on water. What gets in by itself is seen at the end of the boat's tick
(`boat_meets`), and never where a player sits in front.

**Who rows it** is sent of it what everybody is who sees it (`sendToTrackingPlayers`: moves, `entity_position_sync`, data), and its client passes
over where it is said to be, for it steers it itself. What it does take is `move_vehicle` (a place that was refused), `teleport_entity` (a
command's) and `set_entity_motion` - of that one as it gets in, for a boat that is rowed has no velocity here, and one for each hit
(`markHurt`), as in vanilla. Anything else that sent one of these three would jerk the boat under its rower
(`-k nothing_moves_a_boat`).

**Its item** is `use_boat` (a look that a fluid of any height stops, refused with the eyes in anything that can be picked, and where the
boat would touch a block, a wall or whoever can be pushed: `boat_fits`) and `dispense_boat`; both go through `make_boat`, which puts the
stack's name and data on it.

**What is told of it** (`game-events.md`): `ENTITY_PLACE` by `use_boat`, `ENTITY_DAMAGE` by `hurt_vehicle`, `SPLASH` for each cell of a column under
it, one time in a hundred, `STEP` and `SWIM` of its own way (`Kind::steps`: told, never heard). A hold's `CONTAINER_OPEN` is posted by whoever calls
`open_hold` - a spectator calls it too (`interact_on`), and is told of nowhere -, its `CONTAINER_CLOSE` by `hold_closed`. The same callers have
the piglins about mind it, a chest's (`piglins::anger_nearby`; whoever breaks one that holds something by hand, a hopper's too: `destroy_vehicle`).

**On a lead** (`leashes.md`) it is pulled as whatever is led is, at the end of its base tick, and rests as little; one that a player rows is
only turned by it. It drops the lead when it is broken (`remove_entity`), and can hold others by theirs.

Not here: `controlBoat`, the rocking and the splashes, which are its client's. What has no tick here (a mannequin: `kMoverNone`) neither pushes a boat
nor is pushed by one, as with everybody else.

How one drifts is held to the bit by `physics_probe.py`'s lot `boat_` (`tests/unit/data/physics_boats.bin`, `Boat.ReplaysWhatAVanillaServerRecorded`,
and once more with what is at rest left out); what is seen of one by `boat_probe.py` (`put`, `seats`, `chest`, `mobs`, `bubbles`, `hurt`,
`dispense`); the scenarios are `-k boat`.
