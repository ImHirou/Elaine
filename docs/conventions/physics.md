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
that cannot be recorded at all is not moved (`OWN_MOVEMENT` in gen_physics.py), never moved by guess. How a type
moves in a fluid is a row of `gen::physics::kEntity`, read off its classes; the generator stops at a class that
declares a fluid method it has no word for. `phys` says what a tick did to an entity's fire and what lava and fire
took of it (`Body::burned`, `lava_hurts`, `fire_hurts`: a block of fire it was in, `physics_probe.py`'s lot `block_fire_` and the `hurt_fire_block_` ones); whose health that is, is the game's business (`Game::took_fire`: an item's).
