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
- Where one gets off is `dismount_location`, by `kRows[type].exit`: the places in vanilla's order, each asked for a floor (`floor_height`)
  and for room (`can_dismount_to`) in each pose, and what fits first is the pose it is left in; nothing fits: on top (a horse: where the
  horse is). What a block is to somebody looking for a floor is `world::collision_reach`, which knows moving blocks and lids too.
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
- **A mob steers a mob**: the vehicle's goals that move, jump or look are off (`Mob.updateControlFlags`), and the rider's navigation
  and controls are its vehicle's.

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
**What it wears**: a saddle, an armor, a carpet by hand is `equip_on_target`, off again by shears `shear_equipment`, from a dispenser
`dispense_equipment` - all of them asked for every mob (`interact_on`): a `*_interact` lets such a click pass. Who may wear what is
`can_use_slot` (`server/mobs/pickup.cpp`), `saddled(row)` asks. **What it holds**: `make_hold(slot, 27)` in `boat_made` / `cart_made`; `open_hold`, `unpack_hold` before anybody looks, `hold_changed` behind any change,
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
- To another dimension a vehicle and its riders go together, and arrive together, a loop later (`dimensions.md`).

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

Compared by `block_probe -k carts` (what a cart does to rails, hoppers and comparators), `cart_probe` (the seven, who gets in, what breaks
one, a dispenser) and `physics_probe` (the run).

## Not here

Leashes; the camel's and the happy ghast's harness (nothing equips one yet); `NewMinecartBehavior` (an experiment that is off).
