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
| A boat; a cart; pig, strider, camel; horses | `server/entities/boats.*`, `server/entities/minecarts.*`, `server/mobs/mounts.*`, `server/mobs/mob_horse.cpp` + `horses.hpp` |
| What a boat and a cart show (`VehicleEntity` and below) | `entity::Hull`, `ents_.hulls`, written by `Store::set_*` only |
| What a mount shows | `Cold`: `boost_time`, `mount` (`mount::kDash`, `kSuffocating`, `kChest`), `horse`, `horse_variant`, `llama_strength`; `Store::set_boost_time`, `set_mount_bit`, `set_horse_flag`, `set_horse_variant`, `set_llama_strength`. The tracker knows all of these already |

By slot, never by row, for anything that is kept: rows move. `entity::BySlot<T>` (`entity/by_slot.hpp`) is the pool for a record that
few entities have: `make`, `find`, `drop`; no reference to one is held across a `make`.

## On and off: one way each

- `start_riding(row, vehicle, force, event)` is `Entity.startRiding` of its class. `force` (a tag, `/ride`, an arrival) asks neither
  `can_ride` nor `can_add_passenger`. Nothing else calls `ents_.board`.
- `stop_riding(row)` is `Entity.stopRiding`: the relation ends first, then who lives is put where the vehicle says
  (`dismount_location`). `eject_passengers(row)`: the last first. `unride(row)`: what `setRemoved` does, called by `remove_entity`
  for whatever is removed; `leaves` where riders go with it (a chunk, a dimension).
- `remove_entity(slot, leaves)`: whoever takes something out with its chunk or for another dimension says so. Else a boat or a cart spills
  what it holds; either way screens that show it close (`hold_gone`), and `boat_gone`, `horse_gone` ... have only their own records to drop.
- `removed_` is the slot of what is going, for as long as that takes: who gets off it is put beside where it was, not where it lets off.
- Behind either of them ask for rows again (`by_slot`): what follows from a dismount may make or remove an entity.
- A player that gets on is put in front, unless a player sits there already. The first passenger steers.
- `Entity.boardingCooldown` is a short list (`boarding_`), not a field of everybody.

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
7. In a game that stands (`/tick freeze`) what a player sits on ticks all the same, with everybody on it (`tick_steered_frozen`).

Not as vanilla has it: who gets off because it is under water does so behind its tick, not in the middle of it (`leave_underwater`).

A tick function of a vehicle therefore does **not** touch its riders, but where vanilla's own tick does (a boat that has been under
water for sixty ticks: `eject_passengers`). It moves itself; the core moves who sits on it.

## Who steers

`controlling_passenger(row)`: by `kRows[type].driver` - nobody (a cart), the player in front of a boat, the player in front of what is
saddled (or holds the item on a stick), else a mob that rides in front of a mob. `driver_of(row)`: that, if it is a player.

- **A player steers**: its client moves the vehicle (`Entity.isClientAuthoritative`) and says where it is (`move_vehicle`). Here the
  vehicle has no velocity and does not travel; a mob has no thought (`isEffectiveAi`), and `mount_ridden` / `horse_ridden` run in
  place of it (`LivingEntity.tickRidden`: how it is turned, its boost). Everything else of its tick goes on: blocks, fire, health,
  who it pushes.
- How a ridden mob is turned is `turn_ridden(row, yaw, pitch)` ("`yRotO = yBodyRot = yHeadRot = getYRot()`"); what its rider presses is
  `players_[driver].input`.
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
    Its body does not follow its head (`carries_mob`).
  - *When.* The vehicle has its tick first: what a rider wants is walked in the next one.
  - *Who hits.* A rider reaches as far as its vehicle is wide (`getAttackBoundingBox`); who is hit on a mount is hit over the seat
    (`LivingEntity.getHitbox`): both `within_melee_range`. A shot goes through everybody of its owner's vehicle until it has left them all.
  - A vehicle that has no mind here is not steered: its rider asks itself, and goes nowhere.

## Who comes on whom

A mob's `finalizeSpawn` may make another and sit on it, or have it sit there: `server/mobs/jockeys.cpp`, called from `finalize_monster` (one with
a mind), `finalize_zombie_body` (a drowned, a zombie villager) and `finalize_spawn` at the place its class has among the draws. All of it goes by
slot: whoever calls one of these asks for the row again.

| Who | Draws | Made |
|---|---|---|
| A young zombie of any kind (`come_on_chicken`; not where `SpawnGroup::can_spawn_jockey` says no) | 0.05: a chicken within five blocks sideways and three up or down that nobody rides (`chicken_near`: the first by section, `jockeys::before`), if there is one; else 0.05 | a chicken, `JOCKEY` |
| A spider, not a cave spider (`carry_skeleton`) | `nextInt(100) == 0` | a skeleton, for the reason the spider came |
| A husk that comes by itself, where a camel husk has room (`come_on_camel_husk`; each of a group) | 0.1 | a spear in its hand; a camel husk (`force`), a parched behind it |
| A drowned that comes by itself (`come_on_nautilus`; none does yet) or with a structure (`worldgen/mobs.cpp`) | with a trident 0.5, grown, not where drowned are many | a zombie nautilus |
| A zombie horse that comes by itself (`carry_zombie`) | - | a zombie, whatever it held a spear in its hand |
| A strider | `mob_strider.cpp` | a zombified piglin with a saddle and a stick, or a young strider |

- **A chicken that somebody came on** (`ChickenOwn::jockey`, `IsChickenJockey`; `set_chicken_jockey`) lays nothing, is gone where nobody is near, is worth
  ten points, and stays one when its rider is gone.
- **One that becomes another** (`convert_mob`) hands over its seat and who sits in front on it: `hand_over_seats`.
- **What a structure comes with** is made with `Passengers` (`make_generated_entity`). A chunk in the making saves a young zombie's chicken in the
  middle of its `finalizeSpawn`, and the zombie with it as it is then: with no weapon, no shell, none of its attributes (`worldgen/mobs.cpp`; drawn all the same). A loot table may ask what somebody dies on (`loot::Who::vehicle`): a zombie
  on its horse and a husk on its camel leave something more.
- Every caller of `startRiding` in the jar and where it is here: `ServerPlayer`, `Piglin`, `Shulker` (of themselves: `start_riding`); `RideCommand`,
  `EntityType.loadEntityRecursive`, `AbstractBoat`, the carts, the hands on a horse, a pig, a camel, a strider (their own files); `Zombie`, `Spider`, `Husk`,
  `Drowned`, `ZombieHorse`, `ConversionType` (above). `SkeletonTrapGoal` is a skeleton horse's
  (`mob_horse.cpp`). In nobody: `Mount` (a piglin that hunts), `Raid` (none), `HappyGhast` and
  `AbstractNautilus` (no mind), `Cushion` (nobody sits down on one yet), a leash.

## What a client says

- `player_input`: `Player::input` has all of its keys (`sb::PlayerInput::k*`), `shift` the one everybody asked for before.
- `move_vehicle`: `on_move_vehicle` holds it to what it may be and moves the vehicle for everybody (a boat's fall: `boat_moved`), or
  sends it back (`cb::MoveVehicle`). It is listened to only of what that player steered as its last tick ended (`Player::steers`). The
  way it went is left in the vehicle's `Body` (`moves`, `last[0]`; two packets in a tick are one way), for the blocks on it, which the
  vehicle's tick asks; `Kind::steered` is what makes `phys::move` leave the ground and the fall to `steered_moved`. `paddle_boat`: `boat_paddles`. `player_command`: `on_riding_command` - a jump begins or ends
  (`horse_jump`, `mount_jump`), the inventory of what one sits on (`open_hold`, `open_horse_inventory`).
- A rider's own movement packets turn it and nothing else.

## What others are told

`set_passengers` when the list changes, before anything else of that entity's tick, and in the pairing bundle: of what it carries, then of
what it sits on. A passenger has no movement of its own: it is told how it is turned, its data, its head; its first update on its own feet
is `entity_position_sync`. A vehicle is shown as far as the farthest of all who sit on it (`Tracker::passengers_changed`). The rider's own
client is sent `set_passengers` by `start_riding` and `stop_riding`.

## Whom it touches

Who sits on the same thing (`same_vehicle(a, b)`) is not pushed, not hit by what the other shoots, no wall to it. What carries somebody is
not pushed (`!isVehicle()`). A rider is, and pushes, but has none of it: its next tick begins with no velocity. It crams nobody. A boat and
a cart push and are pushed whoever sits in them: `push_by(who, by)` is `who.push(by)` of its class (`boat_pushed`,
`cart_pushed`), `pushable(row)` `isPushable` of its class. Boats and carts are in the push grid, with what lives: a search of it that wants
the living asks `living(row)`. `pushables_in(box, but, slots)` is `getEntities(but, box, pushableBy(but))`. A boat and a cart are stopped by
whoever can be pushed (`canVehicleCollide`), which `walls_in` knows of them by who moves: give `phys_world` the slot of the one that does.

## What a vehicle has to answer

| Question | A table | A hook |
|---|---|---|
| Where who sits on it sits | `seat`, the points | `horse_stand_anim`; `boat_turns_rider` behind it |
| How many, and when none | `room`, `eyes` | `boat_eyes_in_water` |
| Who steers | `driver` | - |
| Where one gets off | `exit` | `cart_direction` |
| Its tick | - | `tick_boat`, `tick_minecart`; `mount_ridden`, `mount_step`, `horse_ridden` |
| The right button | - | `boat_interact`, `cart_interact`, `mount_interact`, `horse_interact` (`kPass`: the rest is asked) |
| It is made, it is removed | - | `boat_made` / `boat_gone`, `cart_made` / `cart_gone`, `horse_made` / `horse_gone`, `mount_gone`: called for you by `summon`, by a chunk that comes, by `remove_entity` |
| Its item, a dispenser with it | - | `use_boat`, `dispense_boat`; `use_minecart_on`, `dispense_minecart`; `use_food_on_stick`; `dispense_chest` |
| Its tag | - | `read_*_tag` (into `EntityTag::boat`, `cart`, `horse`, or its `cold`), `take_*_tag` once it is there, `write_*_tag` (`all`: every key, as `/data get` has them; else what is not as it is made) |

**A boat, a cart, made by an item**: `summon(type, x, y, z, yaw)` is `EntityType.create` and `addFreshEntity`; `take_stack_components` puts the
stack's name on it. **Hit**: `hurt` comes to `hurt_vehicle`, which is written; a class's own say is `cart_breaks_of` and `cart_destroyed`.
**What it wears**: a saddle, a harness, a nautilus' armor by hand is `equip_on_target`, off again by shears `shear_equipment`
(`server/mobs/put_on_others.cpp`), from a dispenser `dispense_equipment` - all of them asked for every mob (`interact_on`): a `*_interact`
lets such a click pass. Which items is the table's (`gen_combat.py`: `kPutOnOthers`, `kShornOff` and the sound of it - a horse's armor and a
llama's carpet are put on in a screen, and shorn off as the rest); who may wear what is `can_use_slot` (`server/mobs/pickup.cpp`),
`saddled(row)` asks. Shears take one piece a click, in the order of the slots, of who carries nobody, by who does not crouch, and none that is
cursed to stay but for a creative player; what is taken falls from the middle of the seats (`phys::mean_point`).
**What it holds**: `make_hold(slot, 27)` in `boat_made` / `cart_made`; `open_hold`, `unpack_hold` before anybody looks, `hold_changed` behind any change,
the tag by `read_hold_tag` / `take_hold_tag` / `write_hold_tag`.

## Death, chunks, dimensions

- Whatever is removed lets everybody off first. A rider that dies gets off where it was; one whose vehicle died is put beside where that was.
- An entity is saved with what it sits on: `Passengers`, inside the vehicle's record, in the chunk of the vehicle; a vehicle that carries
  exactly one player goes with that player (`RootVehicle` in its file).
- To another dimension a vehicle and its riders go together, and arrive together, a loop later (`dimensions.md`).

## Not here

Leashes, and what shears cut of them; who rides a happy ghast by its harness; a wolf's armor under its owner's shears,
a nautilus that is tame; `NewMinecartBehavior` (an experiment that is off).
