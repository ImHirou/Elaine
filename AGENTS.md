# AGENTS.md

**Elaine**: a Minecraft: Java Edition server core written from scratch in C++ (the name stays out of
the code, see "Naming"). The goal is **500 concurrent players on one machine**. Performance is
the product: when speed and elegance disagree, speed wins, and a claim of speed needs a number.

Code, comments, commit messages and docs are English. README.md says what the project is for and
where it is going, CONTRIBUTING.md what a contribution needs; this file is the rules of the code.

This file is what holds for every task. What holds for one area is in a file of its own - **read it
before working there**, and keep it true when the work changes it:

| Before | Read |
|---|---|
| Anything, if you are Claude Opus | `docs/for-opus.md` - where your work here broke, and what to check before a commit |
| Asking what exists, or finishing work that changes it | `docs/status.md` - what is there and what is not, by area (keep it true) |
| Looking for where something lives | `docs/layout.md` - every directory and file, what each is for |
| Touching an area that has rules of its own | `docs/conventions/<area>.md`, listed under "Conventions" |
| Running mcgen beyond a lookup, a probe, or the vanilla server | `docs/vanilla-reference.md` |
| Writing or changing tests | `docs/testing.md` |
| Anything a plugin will reach (handles, C views of game state, commands) | `docs/plugins.md` |
| Asking the operating system for anything (a file, a socket, a thread, the clock), or the build | `docs/conventions/platforms.md` |
| Giving the server a version, or making a release | `docs/versioning.md` |
| Understanding why something is built the way it is | `docs/architecture.md` (large: grep for the section) |

## Status

Minecraft **26.4.1**, protocol **779** (one version at a time, `src/proto/gen/current.hpp`). The table of what is
done and what is not - network, world and world generation, blocks, block updates, block entities, entities,
attributes, physics, health, combat, hunger, effects, experience, players, items, commands, time, weather, chat, NBT - is
`docs/status.md`. It is kept true: work that changes what the server does changes its row. README.md's Roadmap (what is
not done) and `site/roadmap.html` repeat it for people, both written by `roadmap.py` from `tools/mcgen/site_areas.py`: work that finishes
or starts an area moves it there (`DONE_AREAS`, `IN_PROGRESS`, `NEXT`, `LATER`; the counts are computed), what a player
would notice gets a dated line in `RECENT`, and an area in progress has its page changed there too - then `roadmap.py`.
The rest of README.md is the user's to edit.

## Commands

```sh
cmake --preset release && cmake --build --preset release   # -O3, x86-64-v3, LTO  -> build/release/elaine
cmake --build --preset release --target server_exe         # while iterating: server_exe, unit_tests or bench - each an LTO link
tools/check.py -k chest --unit 'Container*'                # build what these need, run them, print only what failed
tools/check.py full                                        # the gate before "done": release + dev (ASan/UBSan), all tests
build/release/unit_tests --gtest_filter='Cfb8*'            # one unit suite
python3 tests/integration/run.py build/release/elaine -k join   # one scenario (--slow: the timer tests; -j 0: side by side)
build/release/bench [filter]                               # micro-benchmarks (release/native builds only)
build/release/elaine --online-mode=false --server-port=25565   # run; any server.properties key works as --key=value
cmake --preset windows-cross && cmake --build --preset windows-cross --target server_exe unit_tests   # the Windows side still builds (platforms.md)
python3 tools/mcgen/mcgen.py data blocks '^minecraft:oak_stairs$'   # a fact of the jar: the mc-reference skill
python3 tools/vanilla/compare.py command_probe -k give     # a probe on both servers, diffed
python3 tools/mcgen/roadmap.py                             # after porting a block class, adding a command or moving an area: the roadmap, the site's lists
```

The rest - presets, settings, what each takes - is `docs/commands.md`; how to build and test at the least cost is
the `verify` skill.

## Layout

File by file: `docs/layout.md`.

## Skills

Read the matching `SKILL.md` before starting that kind of task (agents without native skill support: open the file).

| Skill | Use when |
|---|---|
| `.claude/skills/verify` | Building or testing anything: what to run while iterating, after a failure, before "done" |
| `.claude/skills/mc-reference` | You need a fact about vanilla: a packet layout, an id, what the client does with a packet |
| `.claude/skills/add-packet` | Implementing or changing any packet |
| `.claude/skills/bump-mc-version` | Moving to a new Minecraft version |
| `.claude/skills/perf` | Optimizing anything, writing SIMD, or claiming something is fast/slow |

## Architecture rules (details and reasons: docs/architecture.md)

Threads: **reactor threads** (`net-N`, one io_uring each) own sockets; a **game's thread** (`tick-overworld`,
`tick-the_nether`, `tick-the_end`: a game is one dimension, a row of `server::kDimensions`) owns all game state of
its dimension - "the tick thread" below is the thread of the game in question; the **hub** (`hub`, the main
thread: it has no tick, and sleeps until it is rung) owns what a server has one of - who is online and each one's
seat, joins, the players' files, `world.json`, `ops.json`, the console, stopping; **workers** (`work-N`: one pool,
`base::WorkerPool`, with a port for each owner, `base::Workers`) do what would block or hold up a tick - reading and
writing region files, inflating, deflating, generating; `rcon` is there where the remote console is on. They share
nothing mutable but `server::Shared` (rule 1). A game never reads another game's memory: what crosses is mail, or a
call while it stands still. What is whose, how far it is built (players,
entities and a command's reach cross, by portals too), and where it differs from vanilla: `docs/conventions/dimensions.md`.

1. **Threads exchange data only through SPSC rings** (`base/spsc.hpp`; the hub and a game: `server::Mail`, whole
   things only, as a worker is handed one). No mutex, no atomics-as-locks, no shared containers on any per-packet
   or per-tick path. Two games talk directly in one way: one calls something in the other, which stands still for it
   (`server/floor.hpp`: a command that reaches into another dimension); all else goes through the hub.
   Mutexes exist only on cold paths (`Reactor::run_on_loop`, the auth worker queue, and `server::Shared` - what the
   server has one of and a game needs in the tick it asks: the world's random sequences, the maps' numbers; nothing is
   added there that a tick could want twice). Beside it, each behind a mutex of its own: the scoreboard, which a tick takes
   only when there is something to write or to tell; the door and the names (`access.md`) and Mojang's keys (`chat.md`), which
   a login, a join, a command and a chat session ask; the key pair that logins are shown (`crypto::ServerKeyPair`), once a login; the storages, the stopwatches, the templates and what `/schedule` put off, which commands do.
2. **One writer per outbound stream.** Before `promote_to_play` the reactor thread writes a connection's
   output; after it only the connection's owner does - the hub, then the game the hub hands it to, then the game
   that one sends its player on to. The owner changes in one way, `OutKind::Route`, posted behind the last bytes the
   old owner sends (`server/travel.hpp`). What is posted is plain: both directions of the cipher stay with the connection's reactor.
3. **Inbound play packets** are decrypted, split and inflated on the reactor thread, then copied once into
   the ring of the connection's owner (`Reactor::Port`); the tick thread drains every ring at the start of each
   tick.
4. **Outbound**: packets are appended to one `ByteBuf` per player per tick; `Game::flush` hands each buffer to its
   connection's reactor, which enciphers it just before it is sent (`Reactor::encipher`: eight streams side by side) — one
   send per player per tick, and one for each 64 KiB of a long buffer.
5. **Serialize once.** Anything sent to more than one player is encoded/framed/compressed once and
   `memcpy`'d (see `Game::broadcast`, `Dimension::frame`, the config burst in `static_data`, and the
   entity tracker, where one entity's update is one byte range that every viewer copies). What is for the whole
   server goes to the other games as the same framed bytes, through the hub (`Game::tell_everyone`).
6. **Connection slots are `(slot, generation)` handles**, never pointers across threads. A slot is reused
   only after its owner sends `Release`.
7. **Vanilla on the wire.** The server must be indistinguishable from vanilla to an unmodified client.
   Behaviour that the client can observe is copied from the vanilla jar, not invented. The one exception: what
   crosses from one dimension to another is there a loop later than vanilla has it - the list in
   `docs/conventions/dimensions.md` ("Where this differs from vanilla"), to which nothing is added without asking.
8. **Every block change goes through `Game::set_block`** (never `world_.set_block` from game code): it is
   what removes and creates block entities, spills their contents, and tells the neighbours. Its flags are
   vanilla's (`kUpdate*`): a command that sets blocks passes what `SetBlockCommand` passes. A block that breaks
   by itself goes through `break_block` (`Level.destroyBlock`), and nothing calls another block's hook
   directly: what a change sets off is queued in vanilla's order (`add_update`), never run where it is made.
9. **A block is placeable only when its class is ported** - by hand or by `/setblock`, which refuses the rest. Porting one: read every hook the class chain
   overrides (`mcgen.py data blocks <name> --field hooks`), implement them, enter the class with that hook
   set in `PORTED_BLOCKS` (`tools/mcgen/gen_game.py`), `mcgen.py generate`, `roadmap.py`. The generator
   refuses a placeable block whose signal or explosion hooks it cannot turn into tables, or whose class has a hook
   that a player's breaking runs and nobody entered (`MINING_HOOKS`, gen_mining.py).
10. **A worker is handed a whole thing and hands a whole thing back** (`base::Task`: `work` on the worker, `done`
    on the tick thread): bytes to deflate, a file descriptor and where to read, a chunk outside the world
    (`world::LoadedChunk`, in an arena of its own), the sixteen chunks of an area that is decorated
    (`world::GenChunk`s, which are in one place at a time) - never the world, a pool, or anything the tick thread goes
    on using. What several tasks read at once is made by one task first and never changed afterwards: what starts
    in a square of chunks (`world::GenStarts`, handed to the tasks of every chunk a structure can reach from there;
    which task holds which is counted on the tick thread). What the files hold is known to the tick thread alone
    (`world::ChunkStore`); one write per region at a time owns that region's `RegionFile`.
11. **A chunk enters and leaves the world through `world::Dimension`** (`request` / `pump`, `save`, `unload`; `forget`
    for one that was asked for and is wanted no more), and
    the game is told (`adopted()`, `ready()`, `stopped()`): what it keeps per chunk - block entities, entities -
    is written and read in `server/save/persist.cpp` and nowhere else. Whatever makes a chunk differ from its bytes on
    disk marks it (`Chunk::dirty`, `Dimension::mark_dirty`): a chunk that is not marked is not written again.
    Chunks arrive in the order they were asked for, whichever worker was done first.
12. **A generated chunk is a function of the seed and its place** - not of who asked, when, in which order, or how
    many workers there are. The order features are placed in is `world::GenPipeline`'s and is fixed (four passes over
    areas of 4 x 4 chunks); everything it holds is a cache that may be thrown away and made again, the same to the
    bit. Nothing a generator does may read the world, the clock, or a chunk it was not handed. What a piece of a
    structure learns while it is placed in one chunk and needs in the next (vanilla keeps it in the piece, one object
    for all its chunks) is left in the chunks (`world::GenNote`, `latest_note` / `put_note`) - never in what starts
    there, and never in anything two tasks share.

## Performance rules

- **Hot path = anything per packet, per entity, per block or per tick.** There: no heap allocation, no
  locks, no exceptions, no virtual calls, no `std::function`, `std::shared_ptr`, `std::string` building,
  iostreams, `std::unordered_map`/`std::map`, or logging. Cold paths (login, config load, errors) may
  use whatever is clearest.
- **That list is a default, not a goal.** If a `bench` number (release build, same machine) shows that a
  listed construct is faster for a given case, use it and put the measurement in a comment. Count the cost
  per item, not per call: one indirect call or one amortized buffer growth per batch is fine, one per
  entity or per packet is not. A lookup by key on a hot path wants a flat open-addressing table, not
  `std::unordered_map` (a heap node and a cache miss per element). Exceptions stay out regardless - the
  build has them off.
- **Data layout follows the access pattern.** Data iterated in bulk is SoA: parallel arrays indexed by a
  dense index, removal by swap-with-last (see `entity::Store`). Data touched one object at a time
  (a `Conn` on a completion, the tracker's `Sent` per entity) stays a struct, hot fields first. Do not
  SoA things that are never iterated.
- **Bytes on the wire are the unit of cost.** In online mode every outbound byte is one AES block
  (CFB8), ~3 ns - several times what encoding and copying it cost. A byte saved in a packet that goes to
  N viewers is saved N times: small entity ids, one-byte frame lengths for tiny packets (`frame_begin`).
- **Encoders write through raw pointers after one capacity check**: `u8* p = buf.reserve(bound)` →
  `put_*` → `buf.commit(p)`. Every packet type exposes `bound()`. `ByteBuf` keeps 64 bytes of slack so
  writers may use wide stores.
- **Bit packing**: keep palettes/bitfields in the smallest width that the wire or the cache allows, pack
  with shifts/`pdep`/`pext`, never one value per byte "for simplicity". Wire layouts are fixed by vanilla;
  in-memory layouts are ours to make dense.
- **SIMD**: the baseline is `x86-64-v3` (AVX2, BMI1/2, FMA, LZCNT, MOVBE) plus AES-NI/PCLMUL, so
  intrinsics up to AVX2 need no guard. Wider code goes under `#if defined(__AVX512F__)` /
  `__VAES__` so a `native` build picks it up; always keep the AVX2 path. No runtime dispatch.
  Give SIMD loops a compile-time trip count — a variable count spills the vectors to the stack
  (this cost 35% in `Cfb8Lanes::run`; see the `perf` skill).
- **No `-ffast-math`**: physics must reproduce vanilla's IEEE results.
- **Built with `-fno-exceptions -fno-rtti`.** Errors are return values or a sticky flag (`proto::Reader::ok`).
  A malformed packet closes the connection; it never throws and never aborts the server.
- **Prove it**: a performance change comes with before/after numbers from `bench` (or `perf`), same
  machine, release build. Add a benchmark when you add a hot path.

## Protocol data - the vanilla jar is the only source of truth

Never write a packet layout, an id, a registry value or a behaviour from memory or from a wiki: 26.x differs from
1.21.x in places nobody documents. Since 26.1 Mojang ships unobfuscated jars, so the answer is one command away -
the `mc-reference` skill. The details of the pipeline and of the reference server are `docs/vanilla-reference.md`.

- `tools/mcgen/mcgen.py` downloads the official jars into `.cache/` and generates `src/proto/gen/v<protocol>/`.
  Steps that only read the jar (`fetch`, `find`, `javap`, `codec`, `packets`, `pseudo`, `data`, `generate`,
  `check`) are safe to run freely.
- **Ask the user before running what executes Mojang's code**: `mcgen.py reports`, `blockdata`, `gamedata`,
  `worldgen`, and `setup` and `./install.sh`, which run them.
- **The generated directory is not in git; its lock is.** `generate` rewrites `src/proto/gen/v<protocol>.sha256` -
  commit it with the change of the generator that moved it. Every build begins with `mcgen.py check`. Never
  commit anything under `src/proto/gen/v*/`, the jars, or anything else from `.cache/`. Never substitute ids
  from memory, guesses or third-party mirrors.
- **The vanilla server** runs only from `.cache/vanilla-server/`, on localhost (`server-ip=127.0.0.1`,
  `online-mode=false`, a port of its own), and only where the user accepted the EULA. **Never create, edit or
  delete `eula.txt`**: if it is missing or not `eula=true`, stop and ask. What it shows is ground truth for
  behaviour; the jar is still the source for layouts and ids.
- Behaviour is compared with it by the probes of `tools/vanilla/` (`compare.py <probe> -k <part>`): a probe
  freezes the game and counts ticks, never seconds. New behaviour gets its steps in the probe its area's
  convention names, and is compared before it is called done.

## Testing rules

All of them: `docs/testing.md`. The gate:

- Every packet layout gets a unit test that decodes field by field and, if it is part of a flow, an assertion in
  `tests/integration/run.py`. `tests/integration/mcproto.py` stays independent of the server's code.
- NBT in tests is written out by hand, never by the code under test.
- A scenario counts ticks and waits for events, never for an amount of time, and shares nothing with another.
- The integration tests do **not** prove that a layout matches the vanilla client - that comes from reading the
  jar. Say "verified against the jar" or "not verified" in your summary; a real-client check is the user's to run.
- Before calling work done: `ctest --preset release` passes **and** the integration suite is clean under the
  `dev` preset (ASan/UBSan/LSan) - `tools/check.py full` runs both, on Linux: the gate is Linux's. The server must exit
  with code 0 on SIGTERM (on Windows: on `stop`).

## Plugins (planned: WebAssembly)

Plugins will be WASM modules, an instance of each a game, on that game's thread only; the runtime and the interface are
not decided yet. That binds
today's code: game state a plugin will read is plain data that can be copied into a module's memory, entities and players
are generation-checked 64-bit handles, a hook costs one bit test when unused, and a command is registered as a plugin's would be.
`docs/plugins.md` before adding state or an interface a plugin could reach. Java plugin compatibility is out of scope.

## Conventions

- **Naming**: the project's name appears only in `CMakeLists.txt` (`project`, `MC_EXE`) and docs. Namespaces are
  layers (`base`, `proto`, `nbt`, `text`, `crypto`, `net`, `item`, `phys`, `worldgen`, `entity`, `world`, `ai`, `server`), macros are unprefixed or `MC_`/`PROTO_`. Do not
  introduce the project's name into identifiers.
- Types `snake_case` for functions/variables, `PascalCase` for types, `kConstant`, members end in `_`.
  Fixed-width ints are `u8…u64`, `i8…i64`, `usize`.
- Comments explain *why* (the constraint, the vanilla behaviour being matched, the measured reason for an
  optimization). No comments restating code.
- `clang-format -i` the files you touch. Generated files are never formatted or edited.
- **Licence**: GPL-3.0-or-later, with the plugin exception (`PLUGIN-EXCEPTION`). Every source file we write
  begins with `// SPDX-License-Identifier: GPL-3.0-or-later` (`#` in Python, shell and CMake, after a shebang);
  `tools/ci/checks.sh` looks. Commits are signed off (`git commit -s`: the DCO, CONTRIBUTING.md).
- **Where code comes from**: written here, from the jar and from watching the vanilla server. Never copy from
  another server implementation (Paper, Minestom, Pumpkin, ...): their licences are not all compatible with
  this one, and they are not the specification. Nothing of Mojang's is committed: no jar, nothing from
  `.cache/`, nothing under `src/proto/gen/v*/`, no `eula.txt`.
- Dependencies are system packages found by CMake: liburing, libdeflate, OpenSSL (libcrypto), libcurl,
  yyjson, GoogleTest (tests only); a WASM runtime later. Ask before adding one. (Windows: without liburing and libcurl.)
- **Linux x86-64 is what the server is built for and measured on**: kernel ≥ 6.0 (io_uring provided-buffer rings);
  developed on 7.0 with GCC 16 / Clang 22. **Windows 10+ runs it** - a developer's machine, a small server: MinGW-w64's
  GCC (MSYS2 UCRT64), one net thread, no sanitizers, no claims of speed. `_WIN32` and the system's headers stand only
  in `src/base/platform*`, `base/aligned.hpp`, the reactor's backends (`src/net/reactor_*.inl`) and
  `session_auth_{curl,winhttp}.cpp`; a call the system must answer goes through `base/platform.hpp`. Nothing done for
  Windows changes what Linux does or costs it time, and what was not run on a Windows machine is said to be unverified
  there (`docs/conventions/platforms.md`).

An area with rules of its own has them in `docs/conventions/` - which function is the one way a thing is
written, which generator table to enter a new case in, which probe it is compared by. Read the file before
changing that area:

| File | Covers |
|---|---|
| `commands.md`, `chat.md`, `time.md` | a command and its arguments, a game rule; whatever reaches a client's chat, and secure chat: sessions, signatures, what one mistake costs; clocks and the weather |
| `physics.md` | `src/phys`, what is at rest, recordings |
| `attributes.md`, `effects.md`, `damage.md`, `combat.md`, `hunger.md`, `experience.md` | the one writer of each, the order of a tick, their tables and probes |
| `projectiles.md` | what flies: the one way one is made, the order of its tick, blocks that answer a hit, the dispenser's table, the probe |
| `mob-ai.md`, `pathfinding.md` | a mob's mind - the order of its tick, mind and body, goals as generated rows (`gen_mobs.PORTED_MOBS`), what a goal may ask and do, a class's own code and its hooks, a family of mobs in files of its own; the path search and the navigation that are vanilla's node for node and step for step, their probe and recordings |
| `mob-brains.md` | a mob whose class makes a `Brain`: the engine and its tables (`gen_brains.BRAINS`), what it remembers and sees, a long jump, entering one, what a test of one has to know |
| `spawning.md` | mobs that come by themselves: what makes a type spawn (a mind, and its rules entered in `gen_spawning.RULES`), the order of a tick, the caps, a new chunk's herds, the spawners with a clock of their own, the probe |
| `taming.md` | whose a mob is, what is tame: the one way to tame, feed, tell to sit; how it follows, whom it defends; who sits on a player's shoulder; what a class that may be tame enters |
| `trading.md` | who sells: offers and prices, a class that sells and what it calls, the screen, a map among the offers, the wandering trader |
| `villages.md` | points of interest and what a village is: how one is asked for, held and given back; who lives by it; `poi.bin` |
| `raids.md` | a raid and a patrol: whose it is, what a raider's class has to do, an illager that casts spells, `raids.bin` |
| `world-generation.md` | `src/worldgen`: density, features, trees, templates, structures, the golden tests |
| `block-updates.md`, `fluids.md`, `beds-and-sleep.md`, `mining-and-loot.md` | block hooks and their orders, porting a block class, loot tables |
| `redstone.md` | signals as tables, the update order that is not improved, pistons, hoppers, rails, the probe sections and the benchmark |
| `world-border.md` | the border of each dimension: its three lines, who asks it and how, what a change of it has to do, the world's spawn outside of it, the probe |
| `game-events.md` | game events and vibrations: how one is posted, who listens, a mob that listens, the sensors, the shrieker and the warden |
| `menus.md`, `item-stacks.md`, `nbt.md` | `server::Menu`, stacks and components, tags and SNBT |
| `what-is-kept-on-disk.md` | chunk and player files, versions, readers that refuse |
| `command-execution.md` | what happens around a handler: runs, `/execute`, functions, what a command came to, and how a line reaches into dimensions that tick on threads of their own |
| `options.md` | `elaine.json`: what the server can leave out - what is an option, entering one, what off means (the manual is `docs/config.md`) |
| `data-packs.md`, `old-versions.md` | what a world's packs hold: what lies over what, the two moments, a kind of its own, what a reload does; tags that older versions of the game wrote, a step a data fix |
| `game-tests.md` | structure templates by name, the structure, jigsaw, test and test instance blocks, `/test` and its runner |
| `waypoints.md` | the locator bar: who is transmitted and who receives, the pass once a tick, `/waypoint` |
| `proxies.md`, `remote-console.md` | the server behind a proxy: what each says and why it is believed, whose a connection's address is; RCON and the query: how a line's answer comes back, the door |
| `platforms.md` | Linux and Windows: the seam (`base/platform.hpp`, the reactor's backends), what Windows lacks, the cross build, the tools' Windows ways |
| `riding.md` | who sits on whom, who steers, boats, mounts: one way on and off, what a vehicle is asked, how riders tick, are kept and cross |
| `leashes.md` | a mob on a lead: the ways on and off one, the pull's place in a tick, a mob's home, the knot |
| `placed-entities.md` | item frames, paintings, cushions, armor stands, a map in a frame: how each is made and goes |
| `records.md` | what a player did, counted and told: statistics, advancements, their triggers and where each is said, the recipe book, the scoreboard and its teams - one for the server, behind a mutex, and what a game has of it; the test client's model of them, the probe |
| `access.md` | who may come in: the whitelist, the bans, the operators, the door a login is held against, whose a name is that is not here (`usercache.json`, Mojang) |
| `end.md` | the dragon of the end, the crystals, the fight, clouds and boss bars: who owns what, a dragon's parts and their ids, who finds them by a box |
| `dimensions.md` | the nether and the end beside the overworld, each ticked by a thread of its own (**steps 1-8 of 9 built: players, entities and a command's reach cross, by portals too**): who owns what, the hub, mail, how a player or an entity crosses, a frozen game ticking together, the one list of what differs from vanilla, the order to build it in |
