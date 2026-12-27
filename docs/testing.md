# Testing rules

The whole of them; AGENTS.md has the gate.

- Every packet layout gets a unit test that decodes field by field (`tests/unit/wire_test.cpp` pattern) and,
  if it is part of a flow, an assertion in `tests/integration/run.py`.
- `tests/integration/mcproto.py` is an independent implementation (own framing, zlib, OpenSSL via
  ctypes). Keep it independent: never import server code or copy constants other than the generated ids.
  Its `Client` keeps a model of the entities it was shown (`c.entities`) and of its own menu (`c.slots`,
  `c.cursor`), written from the vanilla client's handlers; scenarios assert on that model, and `settle()`
  waits whole server ticks. `server_menu()` in run.py makes the server send its whole menu (a click with
  a stale state id): the way to see what the server holds rather than what the client believes.
  It models what it is told of statistics, advancements, the recipe book and the scoreboard as well; `recv()` hands none of those packets
  out, `Client.wait(name)` does: the next one of a name that the model takes. Nearly any stack that a scenario gives a player is an advancement
  by now, and teaches recipes - packets, a toast, a line to everybody, sometimes experience: a scenario that lists what was said passes
  over the lines with `mcproto.is_announcement`, or turns the rule `show_advancement_messages` off.
  It has no ticks, and a client that says twice in one of its ticks where it is is put out: every place it sends is the last
  word of a tick (`Client.ends_ticks`: `client_tick_end` goes out behind it), and a scenario sends one by itself where a tick
  without a move matters (what a player is known to move by is nothing then). A probe's bot says itself when its tick ends (`Bot.tick_end`).
  A packet takes a player ten blocks from where the server's tick began, five of them in one tick twenty-two, and one that names a
  place further off is put back: `Client.go()` goes there in as many ticks as it takes, `sent_to_chunk()` in run.py has the console
  send it, and a place that a tick may not take is a mistake that the client itself reports - unless the scenario means it
  (`Client.leaps`), or the game stands still. Nor does a packet take anybody through a block, or into one: who says so is put back
  (`docs/conventions/physics.md`, "What a client says of its place"), a creative player from where it would stand in something. What
  a player is to be in is set where it is; and who has to go as a client goes has a body (`tests/integration/body.py`).
  And one that says it stands where the server's body of it came down on nothing - nearly any that is put down by a packet - is
  told the blocks under it once more, two hundred ticks since the last time: a client has those already, so they are kept in
  `Client.told_again` and handed to no scenario; an update of them that says something new is, as ever (`Client.block_at`: what it has).
- **Where a scenario goes**: a mob family's in a file of its own, `tests/integration/scenarios/<family>.py` - run in the names of
  `run.py`, whose helpers, `mc` and `@test` it uses without an import; the first line is the SPDX one, and the names of its
  tests begin with the family's (`def test_wolf_sits(srv)`) -, so is what is kept of
  what players did and who may come in, a file a part (`stats.py`, `teams.py`, `access.py`...: `docs/conventions/records.md`), with
  the steps of its probe in `tools/vanilla/record_steps/<part>.py`; everything else is in `run.py`. A family's steps of the mob probe
  are `tools/vanilla/mob_steps/<family>.py` (its `__init__.py` says what one has), its unit tests
  `tests/unit/mobs/<family>_test.cpp`: what lies there is built.
- `run.py --more-dimensions N` gives every world N flat dimensions more, of a data pack, where nobody ever is: a scenario about the dimensions (`-k dims_ -k engine_ -k portal`) has to pass with 2 and with 13.
- No server a scenario starts asks Mojang for anything: `run.py` gives each a `profile-server` and a `services-server` that refuse, and says `--white-list=false`.
- Every server a scenario starts has a world of its own (`Server` in run.py: a temporary `level-name`, removed
  when it stops; `world=` runs a directory that is kept, for scenarios that stop a server and start it again) -
  and runs in a directory of its own where the scenario says so (`@test(own_folder=True)`, `srv.folder`: for what a server writes where it stands) -
  a flat one, with a nether and an end of nothing (`Server` says `level-type=minecraft:flat` and `generate-nether-and-end=false`; the server's own defaults are terrain, in all three) unless the scenario
  asks for terrain (`@test(level_type="minecraft:normal")`), and so do the probes that start ours (`compare.py`,
  `block_probe.py`) -
  and no random ticks (`random-tick-speed=0`) unless the scenario asks for them (`@test(random_tick_speed=4096)`):
  grass under a block that was placed dies whenever chance has it, and what a scenario is told must not depend on when.
  Nor is anybody put out for hanging in the air (`allow-flight=true`; `@test(allow_flight="false")`): the test client has no weight.
  Whoever is new, or comes back with no place of their own, stands on the world's spawn itself (`respawn-radius=0`;
  `@test(respawn_radius=10)`), and so in the probes, on both servers: where ten blocks about it is drawn.
  Nor does anything spawn by itself (`spawn-mobs=false`; `@test(spawn_mobs="true")`), in a scenario or in a probe's
  server of ours: a sheep that walks by is no part of what is recorded.
  A mob that thinks does what it likes: one that a scenario only wants to stand there - to be hit, thrown, burnt,
  dropped on something - is summoned with no speed (`NO_SPEED` in run.py: it turns and looks about, and goes
  nowhere - but a rabbit, whose every hop pushes it a quarter of a block), not with `NoAI`, which keeps a mob from being moved at all (it neither falls nor is thrown, as on a
  vanilla server); it still keeps itself up in water (a `FloatGoal`: put a lid on the water of what is to drown). One that
  must keep its speed is put back to its place every tick. What a mob with a Brain makes of who stands by it is asked once
  all its sensors have looked (`SETTLED` ticks: `docs/conventions/mob-brains.md`, which has the rest of what such a scenario
  has to know). And whoever has just been summoned stands on nothing until its second tick is over, whatever `OnGround` its
  tag says (`Entity.move` finds the ground by the way down, and what is new has no velocity in its first tick): what a mob
  does of itself only where it stands - a leap, a ram, a laying - is asked for from its third tick on.
  The id of an entity that is gone is another's half a minute after it went, and no sooner (`Store::kRestMs`): who has
  turned into another, or has died, is told by its type beside its id.
  What a mob says by itself now and then (`Mob.playAmbientSound`: a draw a tick) is not among a client's `sounds`
  but in its `ambient_sounds`: a scenario that lists the sounds it expects is not asked to expect those. Nor is what is
  heard of it as it goes: steps and strokes in water are in `step_sounds`. (`heard` has all three lists as one, in the
  order they came, for a scenario that asks what was heard before what.)
  **Its server ticks when it is asked to** (`tick-on-ping`, a setting for these tests alone; `Hub::when_asked`): a scenario counts
  ticks, not seconds, and waits for each with a ping - so the next tick begins as soon as the ping is there and nothing is under
  way any more: no worker has anything in hand, no line of the console is on its way, every game has ended its loop and has what
  the others mailed it. From a ping to its answer goes one tick, however busy the machine is; several clients that ping before one
  of them waits (`settle(a, b)`) mean the same one. Who waits while no ping is out - for a packet, for a line of the log
  (`wait_log`) - lets one tick go by after another. While a scenario thinks, none does; if it says nothing for 0.4 s - it sleeps,
  or waits for something without asking - the clock has the time again. While a worker is at something there are twenty ticks a
  second, and so a scenario still waits for what a worker does (the chunks of a view: `sync_chunks`), never a number of ticks for
  it. What asks is a `pong`, which `mcproto.Room` sends behind a ping: a scenario that writes its frames to a socket itself asks
  for nothing, and has the clock. (The server's last line counts what its loops began for: a tick too many was the clock's, or
  somebody's.) One that measures ticks or times something by the clock asks for the clock and says how fast
  (`@test(tick_rate=20)`: the crowds, `heavy_stacks`; without it `TICK_RATE`, a hundred a second, is what the server says of
  itself), or for the clock alone (`@test(tick_on_ping="false")`); a window in seconds is a number of ticks times `srv.tick`.
  `run.py --clock` gives it to all of them: a scenario that fails with it too is not about this. Nor is who is seen a sign that its chunk is there: in one that is
  loaded and cannot be sent yet it is shown at once, taken away as the chunk is about to be sent, and shown again behind it (vanilla's:
  `PlayerChunkSender.isPending`) - the chunk is waited for, which ticks once it has been sent, and then who stands in it. A server of a world of terrain that is new is waited for until it
  says where the world begins (`Server` in run.py does): its first chunks are made before the game runs.
  A world that comes back is compared as frames: the chunks one client was sent before, another after, byte
  for byte (`frames()`). A vanilla world for the import is written out by hand (`anvil_world()` in run.py, from
  the jar's layouts), as NBT is.
- The unit tests run in shards, eight at the most, each a process of its own (`tools/check.py`; gtest gives test i to shard
  i mod n): none leans on the one before it, and one that would take longer than a shard's share of the rest is cut into
  slices by a parameter, eight tests in a row, so that every shard gets one - the overworld's structures are
  `Structure/PortedStructures.AreVanillas/0` to `/7`. A test that puts an entity into the table keeps its handle, never its
  row: a player takes the first row behind the players, and who had it is moved.
- NBT in tests is written out by hand, never by the code under test: `tests/unit/nbt_bytes.hpp` (C++) builds
  tags from the layouts in the jar, `mc.nbt()` / `Reader.nbt()` in mcproto.py are the test client's own
  reader and writer (`mc.snbt()` prints a value; a dict keeps the wire's entry order, so `mc.nbt(read) ==
  mc.nbt(expected)` compares bytes). What a *codec* makes of a tag is not a layout and cannot be checked by
  reading alone: extend `tools/vanilla/component_probe.py` and compare with the vanilla server.
- The integration tests prove framing, crypto, compression and sequencing. They do **not** prove that a
  layout matches the vanilla client — that comes from reading the jar. Say "verified against the jar"
  or "not verified" in your summary; a real-client check is the user's to run.
- Scenarios run side by side (`run.py -j`, which ctest and `tools/check.py` use), each in a process of its own:
  a scenario shares nothing with another - no fixed port, no file outside its own world - and waits for events
  (`settle()`, `wait_log()`), not for an amount of time - and what one dimension's game says to the players of
  another is an event too (`pass_ticks`: it is there a loop or two later, through the hub, never in a counted tick). So is what
  a line of the console does (`srv.console` goes through the hub: what follows waits for its answer in the log, or for what it
  changes, or for `srv.typed()`: all that was typed is done). Where a scenario has the clock (`tick_rate`) one round of `settle(a, b)` is
  answered in two ticks as often as in one - what `b` was told `a` may not have read yet -, how long something took is counted in
  round trips from above alone - none is less than a tick, and one may be ten where the cores are busy -, and what is asked while
  something lasts is asked in a game that stands still, or, of a player (whose ticks go on in it), at twenty ticks a second
  (`a_player_eats`). A player
  that goes to another dimension is waited for the same way (`cross_over()` sends the line, `crossed()` reads up to the `respawn`
  and the answer behind it; `Client.order`, set to a list, keeps the names of the play packets in the order they came, which is
  how a scenario holds a burst to the order of the vanilla method it was read from). One that measures the server's ticks with every core
  to itself (the crowds of `--slow`) is `@test(alone=True)` and runs after the rest; one that fills cores and measures nothing
  (a world of terrain, `many_players`) is `@test(heavy=True)`: it counts for three of the pool's places. A client joins with the smallest view (`join()`'s
  default, 2): chunks are sent at the pace of ticks, and a scenario that is about the view asks for one.
- **What comes by a draw is waited for, and as the very thing that is asserted.** A mob strolls, looks about it and comes into
  the world in a tick of its own choosing. So a scenario waits for what it asks for (`until`), not for what is as a rule
  beside it: near a stick is not at play with it, and there is not seen - a view ends three chunks from who looks. And what
  is laid down for one mob has gone before another comes that would look at it. One that hangs on a draw fails one time in
  twenty, or in a hundred, and then each run of all of them has two or three: a new one is run forty times by itself before
  it is called done (a loop around `run.py <exe> -k <name>`, four side by side), and one that failed once is read and
  mended, not run until it passes. (Why it failed stands above its `FAIL` line.)
- Before calling work done: `ctest --preset release` passes **and** the integration suite is clean under
  the `dev` preset (ASan/UBSan/LSan) - `tools/check.py full` runs both. The server must exit with code 0 on SIGTERM.
  Undefined behaviour is a failure there: whatever is built with sanitizers ends at it, and looks for leaks as it ends
  (`src/base/sanitizers.cpp`; `ASAN_OPTIONS` and `UBSAN_OPTIONS` stand over that). What is wrong with a number - an overflow, a shift, an
  index - is said in words; a null or misaligned pointer, or one past its object, is a trap: "AddressSanitizer: ILL", and the stack
  under it names the line (`MC_SANITIZE_TRAP` in CMakeLists.txt: what the words of those cost; `OFF` has them).
  That gate is Linux's: on Windows there are no sanitizers, a server is stopped by `stop` on its console (and must
  exit with 0 then), and `MC_WINDOWS_WAYS=1` runs the scenarios that way on Linux (`docs/conventions/platforms.md`).
  (The dev build leaves the sanitizers off the terrain's arithmetic - noise, density, cells, biomes, aquifers, the
  surface, the carvers. A chunk with its features needs the terrain of 96, and instrumented it took the scenarios
  of such worlds a minute each; CMakeLists.txt has the list and the numbers. Everything that places a feature keeps them.
  So the gate says nothing of those files: who changes one builds once with them in - `cmake --preset dev
  -DMC_SANITIZE_WORLDGEN=ON`, `--target unit_tests` - and runs `WorldgenWays.*:Worldgen.*:Light.*`; then `=OFF` again.)
