# Physics

`src/phys` is a port, and it is right when it gives vanilla's bits - not when it looks right. Keep
vanilla's expressions as they are written (`v + 0.0`, two multiplications where one would do, float where vanilla
has float); a shortcut must give the same answer as the long way and is tested against it (`world::slow::`, the
lockstep test of what is at rest). New behaviour - a block that acts on entities, a fluid, another kind of mover -
gets scenarios in `physics_probe.py`, a new recording (`record`, then `emit` into `tests/unit/data/`), and passes
`Physics.ReplaysWhatAVanillaServerRecorded` before it is called done. **A lot is recorded by itself**: the plots stand fourteen
blocks one over another in the order of the list, a giant is twelve tall, and what is recorded together with another lot has
other neighbours - hurt, shoved and wetted by them. Whatever changes what an entity at rest would
read wakes it (`Game::wake`, `wake_near`, `wake_touching`): a tick that is skipped must be one that changes nothing.
A changed block does so by itself; what no block tells of has to be thought of: a count that runs out in a block entity (an
end gateway's cooldown), a game rule that a body asks (`max_entity_cramming`), and a draw that every tick makes, which is no
rest at all (one of too many in one place). Each of the three was forgotten once, and somebody stood there for good.
A fixture of fluid in `physics_probe.py` is the fluid as it stands when it has run out (the game ticks while it is
recorded; `record` stops if a block of such a plot changes), and who is recorded in it is what stands still on a
vanilla server with its speed set to nothing: a mob with a `FloatGoal` only where water is shallow, and a kind
that cannot be recorded at all is not moved (`OWN_MOVEMENT` in gen_physics.py), never moved by guess. A class that
is taken out of that set is taken out with what it does to its body, as a factor of `phys::Kind` its `gen::physics::kEntity`
row gives (a chicken: `fall_kept`, the line of `Chicken.aiStep` behind `LivingEntity`'s - `gen_physics.FALL_KEPT`), and with
a recording that holds it: of a mob that thinks, its walks (`docs/conventions/mob-ai.md`: a chicken's four, off a drop and
down stairs, replayed by `tests/unit/walk_test.cpp`). A spider (`gen_physics.WALL_CLIMBERS`: `Kind::wall_climber`) climbs
what it ran into: `Body::climbs` is its `onClimbable` - a flag the game sets behind every tick from that tick's horizontal
collision (`Spider.tick`) - and `travel` does with it what `LivingEntity` does on a ladder (`handleOnClimbable`: no fall, no
faster than 0.15 sideways or down; 0.2 up where it runs into something, in water too), a cobweb does not hold it, and
nothing pushes it while it climbs. It is held by the probe (`mob_probe.py`, part `fight`: how fast it rises on both servers)
and by `Physics.ASpiderGoesUpWhatItRanInto`; a ladder and a vine (`onClimbable` by the block) are ported of what flies alone. A strider (`gen_physics.LAVA_WALKERS`: `Kind::lava_walker`) has lava for a floor: a
source of it with no lava over it is half a block to who is above that (`world::Who::lava`, asked as powder snow asks who it is), on lava it
travels as on the ground (`shouldTravelInFluid`), in lava no fall counts - by what its last tick found, so the tick it comes down in may
hurt it, as vanilla's does -, and behind the rest of its tick lava bears it (`phys::float_on_lava`: `floatStrider`, which the game calls in
`mob_after`). It is held by `mount_probe.py -k lava`, tick by tick, and by `tests/unit/mount_test.cpp`. What else
the state of a class says of its body the game tells it in the same way: a camel that lies, or is on its way down or up,
holds still on the ground whatever pushes it (`Body::holds_still`), a horse and a camel that carry somebody are borne by water
(`Kind::floats_ridden`: `floatInLiquidWhileRidden`, of `#can_float_while_ridden` - `gen::riding::kFloatsRidden`), who is in the middle of a long jump is slowed by nothing
(`Body::discard_friction`), a sniffer that jumps all but standing is pushed ahead (`Steer::pushes_off`), and so is a rabbit, up as well (`pushes_up`) and by a
jump that is as high as it wants to go (`jump_tenths`: `Rabbit.getJumpPower`), a sulfur cube with a block
in it climbs nothing, goes up and down in the air as it goes sideways, and is borne by a fluid if its block floats
(`SulfurCubeCode::body`: `Kind::max_up_step`, `all_ways` with `air_drag`, `buoyant` and `bobs`; how it bounces and slides is its
attributes'). A body of another
size than its type's gets it by `phys::resize`, and with its eyes what goes by them: how deep a fluid has to be to float it
(`Entity.getFluidJumpThreshold`: a chick floats in water a hen stands in; to a breeze it is shallow up to its eyes,
`Kind::shallow_to_eyes`). What a mob's thought asks of it is `MobTick::jump_threshold`, the same function. How a type
moves in a fluid is a row of `gen::physics::kEntity`, read off its classes; the generator stops at a class that
declares a fluid method it has no word for. A mob with a mind is moved by what the mind wants: its tick is cut around the thought
(`phys::living_begin`, then `living_move` with a `phys::Steer` - the input, the speed, the jump - and the mob's `yRot`;
`living_tick` is the two with nothing wanted, and what the recordings above replay), and what a walk is - the input
turned and scaled (`moveRelative`, `getFrictionInfluencedSpeed`), the jump and its ten ticks, a step - is held by
the walks a vanilla server's cows took (`tests/unit/walk_test.cpp`, `docs/conventions/mob-ai.md`). A `Mob` whose tag
says `NoAI` is not moved (`living_stay`): it neither falls nor is thrown. Neither is an armor stand whose tag says
`NoGravity`, which has no physics at all (`Body::no_physics`, `Game::take_gravity`): a piston and a shulker box's lid push it
through whatever is in its way, a shulker's lid passes it by, and no block does anything to it. `phys` says what a tick
did to an entity's fire and what lava and fire took of it (`Body::burned`, `lava_hurts`, `fire_hurts`: a block of fire it
was in, `physics_probe.py`'s lot `block_fire_` and the `hurt_fire_block_` ones); whose health that is, is the game's
business (`Game::took_fire`: an item's).

## A fall, and the fluids a body is in

What a body knows of the fluids is its last look at them (`update_fluids`: `Entity.updateFluidInteraction`) - one a tick, in its base tick; an item looks again
at the end of its own, a cart and TNT at the end alone, a falling block never. Nothing looks inside a move: who comes into water knows it a tick later, and
splashes then.

- **How deep, and its eyes**: `Body::water_height`, `lava_height`, `eyes_in_water`, `eyes_in_lava` - each of the fluid itself, whatever tags it has. So ask
  isInWater, isInLava, isUnderWater (`in_water`, `is_in_lava`, `under_water`), in its first tick too. What vanilla asks by a tag - `getFluidHeight(FluidTags.X)`,
  `isFluidDeepEnoughToSwim`, `isEyeInFluid(FluidTags.WATER)` for its breath, swimming (`#swimmable`) - asks `fluid_height_of`, `eyes_in_fluid` with the
  tag's bit in `fluid::kFlags`, which a pack may set.
- **The currents** of all it is in are one push (`applyCurrentsTo`), and it is that sum of which no less than 0.0045 comes on who would lie nearly still.
- **It jumps** in a fluid that is deeper than its threshold if it stands, in any at all if it does not. **A wall lifts it out** (`jump_out_of_fluid`) only if it
  wants out: it jumps, swims, or is steered by a mob (`Kind::driven`).
- **What flies** is slowed by the thicker of the two it is in (`travel_flying`: `getDrag`).

**How far it fell** is counted in one place, `count_fall` (`Entity.updateFallDistanceAndCheckFallDamage`): at the end of `apply_effects`, over the way that the
blocks were asked for - so behind what they did, and behind the bounce. Water leaves nothing of it, if it is in some or came through some on that way
(`Body::touched_water`), lava half. That is no end of the fall: `resetFallDistance` is (`end_fall`, which tells a player's keeper: `Body::fall_over`), and is asked
for on the ground, by a block of `#fall_damage_resetting` that the middle of its feet went through (`breaks_falls`), by bubbles, honey, a cobweb. Of a player, and
of what a player steers, no tick counts it but each packet (`player_moved`, `steered_moved`), and a player's looks back over its way first for what breaks a fall
(`broken_on_the_way`), its portals among that. A cart counts twice: no way in its effects, and its way behind them - so it comes down twice, from as high as it
fell before and from as high as that tick took it (`Body::landed_before`). What a lid moved is counted by its own tick (`Body::went_before`); what a piston did, by
that push itself (`apply_effects_over`), and nothing of that way is left for its tick (`Entity.removeLatestMovementRecording`: `Game::move_entity`). Of what a client moves
nothing is counted where a chunk about it is not there (`count_client_fall`: `touchingUnloadedChunk`). An item that is not moved in a tick counts its last way again. What flies counts too: an arrow that
came down 2.5 blocks lands on powder snow.

## What flies

An allay, a bat, a bee, a ghast, a happy ghast, a parrot, a phantom, a vex and a wither move in ways of their own, and those are
ported: `gen_physics.FLIES` has a row a class, held method by method to the bytecode, and `gen::physics::kFlight` is that by type.
**Such a type is not moved until its class is in `gen_mobs.PORTED_MOBS`, and is from then on**: who writes a mind enters it there and
nothing in `gen_physics`. What a row says is a number of `phys::Kind`, or a rule of the game's:

| Who | What of its body is its own | Where |
|---|---|---|
| allay, ghast, happy ghast, phantom | `travelFlying` in the place of all of `travel`: no gravity, no levitation, no ladder; 0.91 of the velocity left a tick, 0.8 in water, 0.5 in lava. An allay goes at what its mind walks at, a ghast at 0.02, a phantom at 0.2, a happy ghast at `FLYING_SPEED` x 5 / 3 | `Kind::air_travel`, `air_speed` |
| bee, parrot | `omnidirectionalAirMover`: the air slows them up and down as it does sideways (0.91, not 0.98). They fall as anybody does, unless the control took their gravity | `Kind::all_ways` |
| all but the vex and the wither | `checkFallDamage` is empty: what they go down counts, and no ground ends it | `Kind::lands` (`gen_steps.NEVER_LAND`) |
| bee | `jumpInLiquid` adds 0.01 | `Kind::liquid_jump` |
| parrot | a chicken's fall and wings; its wings are heard; it pushes no player | `fall_kept`, `pushes` |
| bat | 0.6 of its velocity up and down is left behind every tick; hanging, it is under the block over it and still. Nobody pushes it, and it pushes nobody | `Kind::tick_keeps`, `Body::hangs` |
| vex | no physics for the length of its tick, so it goes through everything and pushes nothing; but blocks do to it what they do | `Kind::passes_walls` |
| wither | no web, bush or powder snow holds it; its `aiStep` moves it before `LivingEntity`'s does | `Kind::never_held`, `phys::wither_heads` |

**What a mob's own code sets**, and nothing else does:

- **`NoGravity`** goes through `Game::set_no_gravity(row, on)`: a vex's, at the end of each tick. (`FlyingMoveControl`'s is the engine's.)
- **a bat's rest** is `movers_[slot].body.hangs`, set before its tick and cleared as it lets go; the physics does the rest of `Bat.tick`,
  and one that hangs may come to rest.
- **where a wither is after** is an argument of `phys::wither_heads`: `Game::acts_first` (`server/mobs/mob_wither.cpp`) hands it whom its
  middle head was shown to be after as its last tick ended (`WitherOwn::goes_for`): this tick's is found behind it. The call stands between `living_base` and `living_settle`, where a lead's pull does.
- **a velocity that a move control writes** - a ghast's drift, a vex's charge, a phantom's circles - is that mob's: it writes
  `ents_.vx..vz` in its thought, before `living_move`, as `blaze_step` does. The three have no `FlyingMoveControl`. Whether a
  ghast's way there is free is `phys::way_is_free` (`GhastMoveControl.canReach`: every block its box comes through, a happy
  ghast's more carefully). That reads some six hundred blocks for a way as one is drawn, two thousand for the furthest it goes: once a
  push - every two to six ticks -, and never by one that wants to go nowhere.

`Game::before_flight` tells the body, ahead of every tick, what physics cannot know: whether it holds on to a ladder or a vine
(`Body::climbs`, of who has `LivingEntity`'s `onClimbable`: `Flight::grips`; the physics asks it again where its move ended -
`World::climbs_at` -, as vanilla does before it lifts it by 0.2 and before anybody pushes it), and whether its wings are told of in this tick
(`Body::flap_due`: `isFlapping` by `tickCount`; an allay's is told of whenever it is off the ground).

Held by `tests/unit/fly_test.cpp`. **None of it is recorded**: a class's first walks (`mob-ai.md`, "Tests and probes") are what holds its
row to a vanilla server.

## Who is a wall

`Entity.canBeCollidedWith`: a shulker while it lives, a boat - and a happy ghast that holds still for who stands on it, or that
carries somebody and meets another happy ghast. Whoever moves is stopped by such a box, stands on it, steps up onto it, and an item
inside one looks for a way out, as of a block; what flies hits it as before. Which type is one is `SOLID` in gen.py (held to the
classes that declare the method); **one that is a wall now and not then** calls `Game::be_wall(row, on)` wherever that changes, and
says to whom with its class's `ClassHooks::solid` - and `Game::wake_at_wall(row)` where it was among them already and is one to more from
now on, for an item that rests in it. None may be wider than `Game::kWallReach` says. They are in a grid of their own beside the one they are in for everything else (`Game::wall_grid_`), and
`Game::phys_world` hands a tick the question (`phys::World::walls_in`) only where there is anybody in it: in a world without one
a move pays a test. Rules that go with it:

- **what `Level.noCollision` is asked for goes through `Game::no_collision`** (the blocks, and who is a wall; the slot of who
  asks, so that it is not in its own way): room for a mob that spawns, for a lid that opens, a jump, a teleport, a pose, and
  for whoever appears at the world's spawn (`Game::room_to_appear`, to which a liquid is a block) - never
  `world::no_collision`, which is `noBlockCollision` and right only where vanilla calls that (a camel's pose, a place to get
  out of bed) or asks a world that has no entities (a new chunk's herd: `Game::spawn_no_collision`). A path search asks the
  blocks alone, as vanilla's does.
- **nothing is at rest that a wall has to do with** (`World::walled`: a query of this tick found one): it goes on being ticked, and
  so falls when the shulker shuts, teleports or dies, and nobody has to wake it. What *comes* wakes: whoever puts such an entity
  anywhere calls `Game::wake_at_wall` (what is made, `snap_mob` and `teleport` do, and a boat behind a tick that moved it), for an item
  it now stands in. (Scenario `walls_that_go_let_fall_what_stood_on_them`: each kind that can rest, on each wall that can go.)
- **a boat and a cart need no wall to stand on somebody**: they are stopped by whoever can be pushed (`AbstractBoat.canVehicleCollide`,
  riding.md). On a happy ghast that holds still no more they stay where they are, glide off as it flies out from under them, sink as it
  sinks, and fall when it dies - while a pig, an armor stand and an item fall through it at once. One that is still up there is
  no sleeper that somebody forgot to wake (`walls_at_times_let_go_of_all_but_a_boat_and_a_cart`).
- the block under who stands on one is the air that the shulker sits in: the friction of a plain block, a fall that hurts as on
  one and thuds on none, no step to be heard, and no supporting block (`Body::on_ground_no_blocks`).
- one that hangs from a ceiling opens down out of the section of the chunk it is in, and whoever is wholly in the section below
  does not find it (`EntitySectionStorage` looks up to the section the asking box ends in). Whatever asks who is in a box asks
  `out_of_search` of each: `walls_in`, `entities_in`, `anybody_in`, `collect_entities`. (The rest of that rule, `out_of_sections`,
  tells only of who is wider than two blocks to a side or higher than four over the section it stands in: a dragon, and - of whoever's
  class says how large it is - a phantom of size 23 and more, a slime of eight. What a command's selector, a shot, a boat or a player's
  touch looks for in a box asks it too: nobody finds the edge of a slime of size a hundred.)

What it does is compared by `mob_probe.py -k placing`, and what becomes of who stands on one, tick by tick, by `-k walls`.

## Who touches whom

`Game::push_entities` is `LivingEntity.pushEntities` over `push_grid_`: the living and the players by cells of four blocks (what
nothing here moves is in `still_grid_`). **A search looks as far beyond its box as the widest type that is in the grid now
reaches** (`Game::side_of`: half its width; a shulker, open at a wall, a block and a half): who enters widens that, and
`left_grid` takes it back when the last of the widest type leaves, or one shulker would have every search look further for as
long as the server runs. One that may be wider than its type (`ClassHooks::size`) says so whenever its size is another
(`Game::grew_wider(row)`), or no search by a box finds the rest of it: what no type says of itself - a phantom's size, a slime of a
command's, a hundred times as wide - is kept by who it is, and is taken back as that one goes or shrinks. A slime that comes by itself
is in `side_of`.

**Boats and carts** are in `push_grid_` with the living, and what they do to each other and to who touches them is their classes'
(`docs/conventions/riding.md`, "Whom it touches"). A boat at rest is neither passed by nor ticked: the pass asks who is about it, a search
of the grid (`kAsleepBoat`, `Game::boat_stirs`).

**Whoever looks for who lives in a box** - a blast, a sweep, a smash, an anvil that comes down, a bed - asks both grids
(`gather_near`; `living_in` for the ones that touch it): a mannequin is hurt like anybody. It is not thrown:
`push`, `knockback` and `add_delta_movement` give no velocity to what nothing here moves (`stays_put`), which would keep it for good.

One at rest does not push, so whoever comes to touch it wakes it: a player before the entities tick (`wake_at_players`),
what was put there (`wake_touching`: a summon, a teleport, a piston), and what walks there by pushing it (`Game::push`). A
shulker is not pushed by anybody, and who is in its open lid is pushed by its own tick alone: `push_entities` wakes one at
rest that it touches - but not for another shulker, or two that touch would never rest. And nobody rests who is one of too
many (`max_entity_cramming`): each of them draws in every tick whether that hurts it, though all stand in one place and push
nobody - and everybody is woken when that rule is changed (`put_game_rule`). Where a chunk stops ticking whoever rests in it
is woken too (`tend_chunks`), and is passed by with the others there; and nobody there is pushed (`LivingEntity.isPushable`:
`push_entities` asks behind the boxes, once a chunk) but a horse and its kin, whose own `isPushable` asks nothing of the
kind (`EntityPhysics::pushed_anyhow`).

## What is heard of it

Every so far an entity goes, a step is heard, and in water a stroke (`Entity.applyMovementEmissionAndPlaySound`, the end of
`Entity.move`). It is cut in three, because every moving entity pays for the first part in every tick:

- **the sum** is `phys::move`'s, in what the move has in its registers and `Body` in its second line of cache: six tenths of
  the way, without its height but on what is climbed, added to `move_dist` and compared with `next_step`. One that lies
  still adds nothing, one that sleeps is not asked, and a type that is never heard (`Kind::steps`) pays one branch;
- **a step that is due** looks at two blocks (`step_due`): the one it stands on, which only has to be there, and the one a
  fifth of a block below its feet, which is the one heard - so on a carpet it is what the carpet lies on, and in the air
  the step waits for the ground. It says `Body::heard` and which block, and plays nothing: `src/phys` stays pure, and the
  recordings do not change by it;
- **the sound** is `Game::play_step`'s (`server/entities/steps.cpp`), by the type's row in `gen::steps::kRows`: the block's own
  step at 0.15 of its volume, a sound of the type's own, or one that asks the block, its age, or lava. Whoever moves
  a body takes it: `tick_health`, where the tick did anything to its health, else `tick_living` itself, and `move_entity` for
  what a piston pushed (sideways that is a stroke or a climb alone: such a move ends off the ground).

**Where it falls in a tick** is vanilla's: what the base tick does to it (fire, the void, a wall, its breath, poison), then the
step its move ended with, then the blocks it is in, then the fall that its way ended, and behind that the hiss of a fire they put
out (`Game::hiss`: everybody near hears it, and whoever burned; that of a freeze which a block ended is left out). The game
event of a landing (`HIT_GROUND`) is posted ahead of the step's, which is not vanilla's order. A hiss is heard once in twenty ticks of its own, and not of
who is silent (`Mover::hisses_from`).

**Who hears it** is asked of the players near its chunk (`Game::play_sound_near`), not of all there are: most steps are out of
everybody's hearing. The list is `Game::players_near`'s - whoever is in the 5 x 5 chunks around it, which is everybody within
32 blocks of anything in the chunk -, made once a tick for a chunk that asks: `despawn_check` has asked, of a mob that thinks;
the first step in a chunk where nobody thinks pays for one walk over the players, the others there for none. It
is made of the players' rows and chunks, and of whether anybody is there at all who is in the level and no spectator; it is
void as soon as one of those changes (`forget_near`), so it holds at any time of a loop, in the middle of the entities' tick
and while packets are read. A volume above two carries further than it goes (`SoundEvent.getRange`: sixteen blocks for each)
and is asked of everybody - a warden's step, by its volume and not by its name.

**A player's steps are the others'** (`Player.playSound`: `level().playSound(this, ...)`, everybody near but that player). A
client makes its own steps, strokes, splash and thuds and none of anybody else's, so nothing is heard twice and what the server
does not send is missing. Its body is moved twice a tick, both ways count towards its next step, and either may take it:

- **its packet's move** (`phys::player_moved`: `move(MoverType.PLAYER, ...)`), along the client's word as far as the server's own
  blocks let it. A way with no height in it keeps the ground and the block it came from, and that block is the one that is heard; one
  that goes up or down is off the ground - but for one that came down on it -, and a step that falls due in the air waits. A way longer than vanilla lets a packet be (`phys::kFarthestSquared`) counts for
  nothing;
- **its own travel** (`phys::player_tick`, "A player's velocity" below), after which it is put back where its client had it. It
  takes the step of one that goes up a stair and of one that jumps or falls - a tick before its client is down -, and on a ladder
  it is a way of its own, so that the others hear more than twice the steps the climber does.

What is heard is `Game::play_player_step`'s: the block's own step at 0.15 of its volume; of a carpet or a layer of snow that one,
and the block under it muffled (0.05 of its volume, 0.8 of its pitch); of petals, leaves or a lily pad they alone
(`gen::steps::kInsideStep`, `kCombinationStep`); in water a stroke as loud as the server's velocity of it, and on the bottom the
block muffled besides. Who sneaks on the ground, flies or watches takes no step. The splash is `Game::splash`, for whatever
splashes; amethyst rings in `Game::chime`. `moveDist`, `nextStep`, the chime and whether it is in water cross a dimension with the
player, and a new life begins without them. Compared by `entity_probe.py -k steps`.

**One player is heard eight times in a tick of the server at the most** (`Game::may_be_heard`: steps, strokes and splashes) -
which is not vanilla's, where every packet that takes a step is a sound to everybody near. A client says where it is once in a
tick of its own (`Player::placed_this_tick`: a second place before `client_tick_end` puts it out, as on a vanilla server), but how
many ticks of its own it brings in one of the server's is up to it. Eight steps are over two seconds of sprinting: an unmodified
client brings those in one loop only behind a stall. The way counts in full.

A player's step asks who is near in the middle of the packets, long before the entities do. So whatever changes who is a player of
the level, which chunk it is in or whether it only watches calls `forget_near` - or `despawn_check` holds a "there is somebody"
for true that a later packet, or a portal, made untrue, and removes every mob there is.

**A new class needs nothing here**: `tools/mcgen/gen_steps.py` holds every entity class of the jar that declares `playStepSound`,
`getStepSound`, `getMovementEmission`, `nextStep`, `onFlap` or a swim sound to its bytecode, those of types that do not think
included, and stops at one it has no word for - and at one that overrides what is ported of `Entity` itself (`waterSwimSound`,
`processFlappingMovement`). What does not live is entered by name as left out. In `gen_mobs.PORTED_MOBS` the methods' word is
`"engine"`. What a type says is compared by `mob_probe.py -k steps`; a scenario finds it in a client's `step_sounds`.

The game events of the same place (`STEP`, `SWIM`, `SPLASH`, `HIT_GROUND`, `BOUNCE`, `FLAP`: `Body::step_from`, `Body::happened`) are
posted by `Game::tell_step` and `tell_move` whether or not anybody hears the sound (`game-events.md`). Who flaps, and when, is
`gen::physics::kFlight` ("What flies", above).

Left out, and why:

- what does not live: most of it is `NONE`. A boat and a minecart are `EVENTS` (no sound: a boat's paddles are `boat_strokes`): their steps
  are told of (`Kind::steps`), and a cart on a rail stands on nothing for them (`Kind::on_rails`). A firework that goes along the ground is
  heard (`gen_steps.LIFELESS_HEARD`); what else has `Entity`'s `ALL` (a snowball, a painting) is moved so only by a push;
- of a player: riding, and the slide on honey (`HoneyBlock`: one tick in five, and as one comes down on it), which vanilla
  sends the others of a player too.

## What stalks and what sprints

A cat and an ocelot do, by how fast their move control is told to go (`mob_felines.cpp`). A class that is ever one of the two has the
hook `goes` (`class_hooks.hpp`), which sets in the `Kind` it is moved by - asked as its tick begins and again behind its thought -:

- `crouches` (`isCrouching`, its pose): its steps are heard in the air too, while it does not go up or down;
- `sprints` (`isSprinting`, the shared flag; `Game::set_sprinting`, which is what makes it faster, and only where it changes): it
  jumps further, water slows it less and does not have it sink, and with its head under water it swims (`Entity.updateSwimming`:
  `Body::swimming`, asked by the base tick, and so by what the thought before said);
- `steps_lightly` (`isSteppingCarefully` where that is more than the sneak key): magma does not burn it, slime does not slow it.
  Redstone ore, a turtle's eggs and whoever hears vibrations ask `Game::steps_carefully` for the same.

`carefully` is a player's: of one that sneaks much more is so than of one that steps lightly. A fox that stalks says so by a flag of its
own and steps no more lightly for it: `Body::crouches`, which its steps ask beside `Kind::crouches`.

## What swims

A class that moves in a way of its own (`OWN_MOVEMENT`) is left where it is put until **every class of it is in
`gen_mobs.PORTED_MOBS`**: from then on `gen_physics` gives its type `kMoverLiving`, and nothing is to be taken out of that set by hand. What
its classes say of how it goes in water is a row by then, each held to the lines of the jar it was read from:

| What | Where | Who |
|---|---|---|
| `travelInWater`: pushed on by a number of its own or its speed, nine tenths left, no gravity | `WATER_TRAVEL` -> `Kind::water_travel`, `water_push` | axolotl, frog, nautiluses, dolphin (their speed); fish (0.01), guardians and turtle (0.1) |
| ...and it sinks by 0.005 a tick unless something keeps it up | `Kind::water_sink`, `Body::keeps_up` | fish, dolphin, guardians, turtle |
| ...only while it swims: `isUnderWater() && wantsToSwim()`; as a zombie the rest of the time | `kWaterSwims`, `Body::wants_to_swim`, `Body::swimming` | drowned (0.01, does not sink) |
| `travel` is `move(getDeltaMovement())` and no more: no input, no drag, no fall, in water or out | `DRIFTS` -> `Kind::drifts` | squids |
| no current carries it (`isPushedByFluid`) | `NOT_PUSHED_BY_FLUID` | all of them but the guardians - and a drowned while it swims |
| the air it has out of water, and what hurts it when that is gone | `gen_damage.GILLS` -> `Kind::gills`, `phys::kDry`, `Game::gasp` | fish, squids (drown); axolotl (rain will do), nautilus (dry out) - these two not with `NoAI`. A dolphin holds its breath, and has all of it back at once |

**What only its mind knows the game says of the body behind the thought**, before it moves (`Game::swims_on`,
`server/mobs/swimming.cpp`): `keeps_up` is "it is after somebody"; a class that asks more has the hook `swims`
(`class_hooks.hpp`) and changes it there - a guardian that is moving sets `b.keeps_up`, a turtle on its way home `b.has_berth` and
`b.berth` (`false` again once it is not): whether it is within twenty blocks of there is asked where its move ends. A drowned's `wantsToSwim` is the
hook `wants_to_swim`, asked twice a tick: as it begins (`updateSwimming`, which is also what its viewers see, and by which a current carries it or not
from the next tick on; of one at rest `think_at_rest` asks, ahead of its thought, and wakes it where the answer is another) and as it moves.

**Its controls** (`src/ai/control.hpp`), from its constructor: `"smooth_swim"` and `"smooth_look"` in its entry are the numbers of a
`SmoothSwimmingMoveControl` and a `SmoothSwimmingLookControl`, and `Game::think` ticks them; `AbstractFish.FishMoveControl` is
`"move_control": "AbstractFish$FishMoveControl"`. Any other - a turtle's, a guardian's, a drowned's - ticks in the hook `move_control`, over
`ai::turn_to` (the turn to where it goes, and the body with it), `ai::ease_speed` (an eighth of the way to its speed) and
`ai::set_speed`; what it adds to the velocity it adds to `ents_.vx/vy/vz` of its row. One that never goes back to waiting is entered as `"move_control"` too: it
could not come to rest else. A class of a smooth one that sometimes does nothing (an axolotl that plays dead) enters both the numbers
and its class, and its hooks call `ai::smooth_swim_control`, `ai::smooth_look_control`.

**A goal that moves its mob itself** (`BreathAirGoal.tick`: `moveRelative`, then `move`) does so by `Game::stroke`: a move more in a tick
for each goal that does (`Body::kMaxMoves`: three, and the tick's own), and the blocks are asked about all of these ways. (A thought that puts its mob elsewhere, as an enderman's does, is `snap_mob`.)

**A squid's velocity is its class's** (the tail of its `aiStep`: the hook `after`, `server/mobs/mob_squid.cpp`): `travel` takes it where the last
tick left it, and then its stroke says what it has for the next - the arithmetic is `ai/squid.hpp`. In water it never rests: its strokes go
on, and its clients are told of each. A dolphin's leap, its flop on land, its moistness, and that one with `NoAI` has all its air, are its
class's too (`server/mobs/mob_dolphin.cpp`).

**What a class does to its body ahead of `super.aiStep()`** is the hook `acts`: behind the base tick, ahead of the thought and the move,
on the `Motion` and the `Body` the rest of the tick goes by - a fish that lies on land and jumps (`mob_fish.cpp`), a guardian there
(`mob_guardians.cpp`). A row at rest has no such tick: what `acts` waits for has to keep one from resting, as the fish's fall to the
ground and its collision do. None of all this is recorded: it is held by `tests/unit/swim_test.cpp` and `tests/unit/mobs/`, and by the
probe's steps of each of these mobs (`mob_probe.py`, parts `fish`, `guardians`, `squids`, `dolphin`).

## A player's velocity

There is one, the entity table's (`Entity.deltaMovement`), and what changes it does so the way it does a mob's: `Game::knockback`,
`push`, `mark_hurt`. Two things are a player's own: it dies away in the player's tick, by a travel that takes the body nowhere
(`phys::player_tick`), and where the body is its client says. So:

- what threw a player *inside* the tick of the entities is told one travel later, what did so *between* two ticks - a packet, a
  command - as it was given. A test of a throw says which of the two it is, and works its numbers out: the friction of the
  block x 0.91 along the ground, (y - 0.08) x 0.98 up, and then the push of whatever the thrower touched it with;
- whether it stands is two flags. `flag::kOnGround` is its client's word, and what the game asks; `phys::OwnWay::on_ground` is
  the server's own body's, which a knockback, a jump, the start of a glide and `Block.stepOn` ask; what that came down on last
  (`Body::vertical_collision_below`) is what the next packet that says "on the ground" is held against;
- whether it glides is one: `OwnWay::glides`, which its travel goes by, and the flag that its client goes by
  (`shared_flag::kFallFlying`) are the same behind everything that changes either (`Game::on_player_command`,
  `Game::tick_player_body`). A client never ends a glide by itself: one that is over on the server alone goes on there, held to ten
  blocks a packet instead of seventeen (below), and the next it asks for is refused;
- whatever but its client puts a player somewhere calls `Game::put_down` behind it: that gives it its velocity there (none, as a
  rule), and leaves the ground for its next travel to find. And `Game::reset_position`, where vanilla resets what the connection
  holds for the player's place (`Player::first_good`) - or a tick of the player's own takes it back to where that began
  (`Game::go_back`), and its client's answer is held against where it stood before;
- how far its client may say that it is, by the velocity the server knows of too, is the first of the checks below; the game rule
  `player_movement_check` lets anybody say anything: what looks along a player's way needs an end of its own all the same;
- its velocity is bounded where it is used (`phys::kFastest`), because a travel reads every block of the box it goes through; and
  what its client adds to it by itself, jump by jump, has an end in each tick of the server's (`phys::kJumpPushes`).

## What a client says of its place

`ServerGamePacketListenerImpl.handlePlayerPositionChange` (`Game::on_move`), in its order. A packet is taken whole or not at all.

1. **Too far** - `phys::too_quick`, "moved too quickly!": ten blocks from where the player's tick on the server began, seventeen of who
   glides, beyond what its velocity takes it. A game rule says whether anybody asks, and a game that stands does not.
2. **Through something** - `phys::player_moved`: the server moves the body along the same way by its own world (`Entity.move`: what held
   it, an edge it sneaks at, the blocks, who is a wall, the border, a step up). Where that ends more than a quarter of a block *beside* the
   client's word it "moved wrongly!" - how high it got is not asked, of nobody: a client may say that it went through a ceiling. Nobody says
   that of a creative player, nor for two seconds behind a gust or a mace's blow, nor for half a second behind a spear's lunge
   (`Checked::excused`), **and that is all they are spared**.
3. **Is it put back?** (`went_astray`) If it moved wrongly and was in nothing before; or if it would be in anything that it was not in -
   however little it went, creative or not. So who had a block set on it gets out as it likes, a creative player goes through a wall and
   stands in none, and no game rule changes any of it. Only who watches is not asked. The border is in the way of the second and
   unknown to the third, and to that powder snow and scaffolding have no shape (`world::Who::placing`).
4. **Put back** (`Game::put_back`): it is where the packet found it, turned as it said, still, its legs of this tick forgotten
   - its jump, its step and the ground under it are as the server's own move left them, and if it says that it stands its fall is over
   there. Then nothing it says of its place counts until it has answered (`awaits_answer`: asked again if it goes on for twenty ticks). The
   answer is a place like any other, and held to the same. Each question has its number and only the last one's is an answer: whose line
   takes longer than those twenty ticks there and back is asked anew before its answer is in, and never moves again - as on vanilla.
5. **In the air** - `clientIsFloating`, `Game::floats`: it did not fall in this packet, stood on nothing before it, and no block that is
   not air is within a sixteenth of it or half a block under it - and it may not fly, does not rise, glide or spin. It is the *second* word
   that says so: by the first it left the ground. `tick_aloft` counts the server's ticks, those of a frozen game too, whether the client says
   anything more or not, and after eighty - more of who weighs less - it is out: "multiplayer.disconnect.flying". `allow-flight` in
   `server.properties` lets anybody; `/tp`, into another dimension too, begins the count anew (`resetFlyingTicks`), another teleport does not.

What a player steers is held to the same by `Game::on_move_vehicle` (`riding.md`).

- **It costs one look at the blocks** a packet, about a dozen cells: where nothing stands anywhere about the way (`CollideScratch::colliders` is
  empty) nothing stands where it ends, and the third question is not asked. What the sections there hold is asked once for all of a packet
  (`look_along`). A long way - a rule may allow any - is looked at axis by axis (`kCellsAtOnce`), one of more than 231 blocks not at all:
  only whether it ends in something. (`bench "physics: a player's packet"`.) An edge is looked for along no more of the way than it takes to
  know that this is wrong (`kEnoughBeside`), and an answer to a teleport is no way round the one place that a client may say in a tick:
  one that comes in the loop in which its teleport was sent is guessed, and names none.
- **Nobody honest may be put back who is not on vanilla.** So whatever changes a shape, what a body is to it, how a player is moved between two
  packets (a piston, a lid) or when it learns its pose is felt by every player who is near, and is run through what holds this:
  `Shapes.NobodyWhoGoesByTheRulesIsPutBack` (every shape there is, by a client's own physics that keeps its pose: a packet a tick, and five at
  once), `Shapes.NobodyWhoStoopsIsPutBack` (one that crouches and crawls under each: a packet a tick), `Moves.OneLookSaysWhatTheLongWayRoundDoes`,
  the scenarios `moves_*`, and `records_probe.py -k moves` - the same walks and the same lies on both servers.
- **Some honest players are put back, and on vanilla the same.** The server learns a pose with its own tick (`Game::update_pose`, by what the level
  has room for: `phys::fits`), so who stands up or lies down between packets that come in one loop is as high as before to it. Whom a piston
  lifts is put back once, whom a lid lifts two or three times: its client says where it was a tick ago, and that is in what has come up here
  since (`Moves.WhoIsLiftedIsPutBackAsOftenAsByVanilla`, by vanilla's own records; a slime block throws it clear). And so is who is half a
  thousandth of a block too deep on a boat, whose place a client knows no better than that.
- **A client that has a body** is `tests/integration/body.py`: a player that goes by its keys as the vanilla client does - and crouches, crawls and
  swims where it has to -, over what it was told stands there, and says what `LocalPlayer.sendPosition` says. The test client by itself has none: it goes ten blocks a tick (`Client.go`)
  *through free air or not at all*, creative too; what it shall stand in is set where it stands already. It has no weight either, so the servers of
  scenarios say `allow-flight=true` (`@test(allow_flight="false")`: of who is to be put out, and of who goes by the rules and is not). A vanilla server is run without that: in a probe a
  survivor that hangs somewhere for a hundred ticks says that it falls, or is creative.

Where this differs from vanilla - each takes a hostile client, a game rule or a game that stands:

- a way of more than 1024 cells takes no step up, and one of more than 231 blocks is not looked at but for where it ends (vanilla reads every block of
  the box between);
- an answer to a teleport that comes in the same loop as the question names no place (vanilla holds each to its blocks: 256 looks in a tick for one client);
- `Entity.updateFallDistanceAndCheckFallDamageForClientControlledEntity` returns where it touches a chunk that is not loaded; here it is not asked, and such a chunk is air. Who hangs there is
  not counted as floating (vanilla loads the chunk to look);
- of a vehicle that is put back vanilla forgets the last way it *recorded*, which may be the packet before's; here it is this one's;
- the pitch that a client is put back with is a pitch (vanilla sends what was said, and keeps what it clamps);
- "moved wrongly!" and its kin are in the log once a second for a player at the most, with how many there were since.
