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
and by `Physics.ASpiderGoesUpWhatItRanInto`; a ladder and a vine (`onClimbable` by the block) are not ported. How a type
moves in a fluid is a row of `gen::physics::kEntity`, read off its classes; the generator stops at a class that
declares a fluid method it has no word for. A mob with a mind is moved by what the mind wants: its tick is cut around the thought
(`phys::living_begin`, then `living_move` with a `phys::Steer` - the input, the speed, the jump - and the mob's `yRot`;
`living_tick` is the two with nothing wanted, and what the recordings above replay), and what a walk is - the input
turned and scaled (`moveRelative`, `getFrictionInfluencedSpeed`), the jump and its ten ticks, a step - is held by
the walks a vanilla server's cows took (`tests/unit/walk_test.cpp`, `docs/conventions/mob-ai.md`). A `Mob` whose tag
says `NoAI` is not moved (`living_stay`): it neither falls nor is thrown. `phys` says what a tick did to an entity's fire and what lava and fire
took of it (`Body::burned`, `lava_hurts`, `fire_hurts`: a block of fire it was in, `physics_probe.py`'s lot `block_fire_` and the `hurt_fire_block_` ones); whose health that is, is the game's business (`Game::took_fire`: an item's).
