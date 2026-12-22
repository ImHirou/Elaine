# Physics

`src/phys` is a port, and it is right when it gives vanilla's bits - not when it looks right. Keep
vanilla's expressions as they are written (`v + 0.0`, two multiplications where one would do, float where vanilla
has float); a shortcut must give the same answer as the long way and is tested against it (`world::slow::`, the
lockstep test of what is at rest). New behaviour - a block that acts on entities, a fluid, another kind of mover -
gets scenarios in `physics_probe.py`, a new recording (`record`, then `emit` into `tests/unit/data/`), and passes
`Physics.ReplaysWhatAVanillaServerRecorded` before it is called done. Whatever changes what an entity at rest would
read wakes it (`Game::wake`, `wake_near`, `wake_touching`): a tick that is skipped must be one that changes nothing.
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
and by `Physics.ASpiderGoesUpWhatItRanInto`; a ladder and a vine (`onClimbable` by the block) are not ported. What else
the state of a class says of its body the game tells it in the same way: a camel that lies, or is on its way down or up,
holds still on the ground whatever pushes it (`Body::holds_still`), who is in the middle of a long jump is slowed by nothing
(`Body::discard_friction`), a sniffer that jumps all but standing is pushed ahead (`Steer::pushes_off`). A body of another
size than its type's gets it by `phys::resize`, and with its eyes what goes by them: how deep a fluid has to be to float it
(`Entity.getFluidJumpThreshold`: a chick floats in water a hen stands in). How a type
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

## Who is a wall

`Entity.canBeCollidedWith`: a shulker while it lives, a boat - and a happy ghast that holds still for who stands on it, which
nothing here makes one do. Whoever moves is stopped by such a box, stands on it, steps up onto it, and an item inside one looks
for a way out, as of a block; what flies hits it as before. Which type is one is `SOLID` in gen.py (held to the classes that
declare the method). They are in a grid of their own beside the one they are in for everything else (`Game::wall_grid_`), and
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
  anywhere calls `Game::wake_at_wall` (what is made, `snap_mob` and `teleport` do), for an item it now stands in.
- the block under who stands on one is the air that the shulker sits in: the friction of a plain block, a fall that hurts as on
  one and thuds on none, no step to be heard, and no supporting block (`Body::on_ground_no_blocks`).
- one that hangs from a ceiling opens down out of the section of the chunk it is in, and whoever is wholly in the section below
  does not find it (`EntitySectionStorage` looks up to the section the asking box ends in). Whatever asks who is in a box asks
  `out_of_search` of each: `walls_in`, `entities_in`, `anybody_in`, `collect_entities`.

What it does is compared by `mob_probe.py -k placing`.

## Who touches whom

`Game::push_entities` is `LivingEntity.pushEntities` over `push_grid_`: the living and the players by cells of four blocks (what
nothing here moves is in `still_grid_`). **A search looks as far beyond its box as the widest type that is in the grid now
reaches** (`Game::side_of`: half its width; a shulker, open at a wall, a block and a half): who enters widens that, and
`left_grid` takes it back when the last of the widest type leaves, or one shulker would have every search look further for as
long as the server runs. An entity that comes to be wider than its type - a slime's size, a `scale` - has to be told to
`side_of`.

**Whoever looks for who lives in a box** - a blast, a sweep, a smash, an anvil that comes down, a bed - asks both grids
(`gather_near`; `living_in` for the ones that touch it): an elder guardian or an allay is hurt like anybody. It is not thrown:
`push`, `knockback` and `add_delta_movement` give no velocity to what nothing here moves (`stays_put`), which would keep it for good.

One at rest does not push, so whoever comes to touch it wakes it: a player before the entities tick (`wake_at_players`), what
was put there (`wake_touching`: a summon, a teleport, a piston), and what walks there by pushing it (`Game::push`). A shulker
is not pushed by anybody, and who is in its open lid is pushed by its own tick alone: `push_entities` wakes one at rest that
it touches - but not for another shulker, or two that touch would never rest. A body without a mind that the sun burns (a zombie
villager, a drowned: `gen::mobs::kBurnsInDaylight`) rests as any other, with a bit of its own in `tick_order_` (`kAsleepBurns`):
by day the pass asks the sun about it and nothing else (`burn_at_rest`), by night it goes by. Those of a structure stay for good,
and there are more of them the further somebody has walked. Where a chunk stops ticking whoever rests in it is woken too
(`tend_chunks`), and is passed by with the others there; and nobody there is pushed (`LivingEntity.isPushable`: `push_entities` asks
behind the boxes, once a chunk) but a horse and its kin, whose own `isPushable` asks nothing of the kind
(`EntityPhysics::pushed_anyhow`).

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

**Where it falls in a tick** is vanilla's: what the base tick does to it (fire, the void, a wall, its breath, poison), then its
move - the fall that ended in it, then the step -, then the blocks it is in, and behind them the hiss of a fire they put out
(`Game::hiss`: everybody near hears it, and whoever burned; that of a freeze which a block ended is left out). One thing is
not in its place: the splash of who meets water inside its move, which vanilla has between the base tick and the fall.
`took_fire` plays it before either.

**Who hears it** is asked of the players near its chunk (`Game::play_sound_near`), not of all there are: most steps are out of
everybody's hearing. The list is `Game::players_near`'s - whoever is in the 5 x 5 chunks around it, which is everybody within
32 blocks of anything in the chunk -, made once a tick for a chunk that asks: `despawn_check` has asked, of a mob that thinks;
the first step in a chunk where nobody thinks pays for one walk over the players, the others there for none. It
is made of the players' rows and chunks and is void as soon as one of those changes (`forget_near`), so it holds at any time
of a loop, in the middle of the entities' tick and while packets are read. A volume above two carries further than it goes
(`SoundEvent.getRange`: sixteen blocks for each) and is asked of everybody - a warden's step, by its volume and not by its name.

**A new class needs nothing here**: `tools/mcgen/gen_steps.py` holds every entity class of the jar that declares `playStepSound`,
`getStepSound`, `getMovementEmission`, `nextStep`, `onFlap` or a swim sound to its bytecode, those of types that do not think
included, and stops at one it has no word for - and at one that overrides what is ported of `Entity` itself (`waterSwimSound`,
`processFlappingMovement`). What does not live is entered by name as left out. In `gen_mobs.PORTED_MOBS` the methods' word is
`"engine"`. What a type says is compared by `mob_probe.py -k steps`; a scenario finds it in a client's `step_sounds`.

Left out, and why:

- the game events of the same place (`STEP`, `SWIM`, `FLAP`): nothing here listens to vibrations;
- who rides, which takes no step (`isPassenger()`, asked by `Entity.move`), a horse's gallop and what else a rider changes:
  nobody rides;
- what does not live: most of it is `NONE`, a boat and a minecart `EVENTS` (no sound). A firework that goes along the ground is
  heard in vanilla, and flies nowhere here; what else has `Entity`'s `ALL` (a snowball, a painting) is moved so only by a push;
- three questions of `vibrationAndSoundEffectsFromBlock` that nothing moved here answers yes to yet: `isCrouching` (a cat, an
  ocelot, a fox that stalks), `isOnRails`, `isSwimming` (a drowned, a cat that sprints under water). Whoever gives one of
  those a mind, or moves a minecart, adds its question to `step_due`;
- **a player's steps, to the others: not yet - decided on 2026-12-22, the next work on this.** A client makes its own and
  none of anybody else's; vanilla's server sends each player's to everyone near but that player (`Player.playSound`: the
  `but` of `play_sound_near`), on the walk it repeats of every move packet. This server does not move a player's
  body, so which tick a step falls in has to come from the moves the client reports (`phys::player_moved` is where they
  arrive). What it costs at the worst, by arithmetic and not by measurement: 500 players who walk within hearing of one
  another take about 65 steps a tick, each sent to 499 in 34 bytes with its frame - 32 000 packets, 1.1 MB, about 3.3 ms of
  encryption a tick (sprinting 84 steps: 1.4 MB, 4.3 ms).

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
- its client may say that it is so far from where its tick on the server began and no further: ten blocks, seventeen of who
  glides, beyond what that velocity takes it - `phys::too_quick`, vanilla's "moved too quickly!" with its numbers. What is
  further is not taken, and its client is put back (`Game::moved_too_quickly`). A scenario goes far by `Client.go`, which takes
  it ten blocks a tick, or by `/tp`; and the game rule `player_movement_check` lets anybody say anything: what looks along a
  player's way needs an end of its own all the same;
- its velocity is bounded where it is used (`phys::kFastest`), because a travel reads every block of the box it goes through; and
  what its client adds to it by itself, jump by jump, has an end in each tick of the server's (`phys::kJumpPushes`).
