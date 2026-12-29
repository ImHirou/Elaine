# Commands

Every command with its notes. The short list is in AGENTS.md.

```sh
cmake --preset release && cmake --build --preset release   # -O3, x86-64-v3, LTO  -> build/release/elaine
cmake --build --preset release --target server_exe         # while iterating: only what is about to be run - server_exe
                                                           # (elaine), unit_tests or bench, several may be named. Each is
                                                           # an LTO link of the whole program: 10 s alone, 40 s when all
                                                           # three run at once, which is what a build without --target does
ctest --preset release                                     # unit tests + integration tests; wants server_exe and unit_tests
tools/check.py -k chest --unit 'Container*'                # build what these need, run them, print a line a step and only
                                                           # what failed; --failed: the scenarios that failed last time;
                                                           # `tools/check.py full`: everything "done" asks for (the verify skill)
cmake --preset dev && cmake --build --preset dev           # -O1 + ASan/UBSan + DCHECKs; --target server_exe is all the line
                                                           # below needs: no tests, no benchmarks, a third fewer files.
                                                           # (-DMC_SANITIZE_OPT=0 -DMC_DEBUG_LEVEL=2: for a debugger;
                                                           # -DMC_SANITIZE_TRAP=OFF: a null or misaligned pointer in words)
python3 tests/integration/run.py build/dev/elaine -j 0     # must be clean before "done"; undefined behaviour and a leak stop
                                                           # the server and fail the scenario (so they do one started by hand)

build/release/unit_tests --gtest_filter='Cfb8*'            # one unit suite
python3 tests/integration/run.py build/release/elaine -k join   # one scenario; --slow adds the timer tests (15 s .. 5 min);
                                                           # -j 0: 24 side by side, forks of one process, the longest first;
                                                           # several binaries are one pool; --costs: what the processor's
                                                           # time went to - servers starting, used, stopping, the client -
                                                           # and the dearest scenarios (--costs FILE: a line of JSON each);
                                                           # --clock: servers that tick by the clock and not when a scenario
                                                           # asks them to (`tick-on-ping`, docs/testing.md);
                                                           # --more-dimensions N: every world has N dimensions more, of a data
                                                           # pack: what is said of the dimensions holds with any number
python3 tests/integration/run.py build/release/elaine -k crowd_500 --slow   # 500 bots in sight of each other: tick time, bytes
build/release/bench [filter]                               # micro-benchmarks (release/native builds only); `bench tracker` = entities,
                                                           # `bench item` / `bench menu` / `bench pickup` = items, `bench nbt` / `bench text`,
                                                           # `bench craft` / `bench furnace` / `bench collide` / `bench clip` / `bench blast` = blocks,
                                                           # `bench physics` = an entity's tick, by what it is doing (ns per entity),
                                                           # `bench command` = reading a command line, encoding its answer,
                                                           # `bench attributes` = asking, changing and telling an attribute
                                                           # `bench steps` = 500 players who walk within hearing of one another:
                                                           # the tracker alone, with their bodies, with their steps told (ms, KiB) -
                                                           # and 500 who stand, sprint and jump, climb stairs (`bench 'steps: 500 climb'`)
                                                           # `bench 'gen stages'` = a generated chunk step by step, `'gen terrain'`, `'gen starts'`;
                                                           # `bench 'gen view'`, `'gen flight'` = how fast a new world comes, by the number of
                                                           # workers; `bench 'gen hash'` = is it still the same world (before a change and after)
                                                           # `bench 'ai: paths'` = a mob's path search, by length and by ground (us a search)
                                                           # `bench flush` = the end of a tick for 500 players: the game's part and the reactors',
                                                           # `bench cfb8`, `bench 'chat:'` = a line to 500, signed and not, `bench waypoints`
tools/idle_cost.py build/release/elaine                    # what a server costs that nobody is on - memory, threads, processor time -, with
                                                           # three dimensions and fewer, or with `--dimensions 3,5,16`: so many, those of a data
                                                           # pack behind the three; `--asleep`: when it stands (pause-when-empty-seconds)
build/release/elaine --version                            # its own version and Minecraft's: 0.1.0+26.4.1 (docs/versioning.md)
build/release/elaine --online-mode=false --server-port=25565   # run; any server.properties key works as --key=value
                                                           # (`level-seed`, `level-type` - minecraft:normal, the default as in
                                                           # vanilla, minecraft:flat, minecraft:amplified... or a preset of a data
                                                           # pack's - say what a world that is made new is, `generator-settings` what a
                                                           # flat one is of (vanilla's JSON: `{"layers": [{"block": "stone",
                                                           # "height": 9}], "biome": "desert"}`),
                                                           # `generate-structures` whether it has the structures this server makes,
                                                           # `generate-nether-and-end` - on, as in vanilla - whether its nether and
                                                           # its end have their terrain or are the void)
                                                           # (`difficulty`: peaceful, easy - the default, as in vanilla -, normal or hard; `natural-health-regeneration`
                                                           # and `pvp`: the game rules of those names; `players-sleeping-percentage`:
                                                           # that rule too - how many of a hundred must sleep for a night to pass)
                                                           # (`gamemode` and `force-gamemode`: what a newcomer is, and whether
                                                           # everyone who joins is; creative unless it is set)
                                                           # (and `random-tick-speed`, `advance-time`, `advance-weather`, `spawn-mobs`, `spawn-monsters`, `water-source-conversion`,
                                                           # `lava-source-conversion`, `respawn-radius` and `tick-rate`: game rules, and what
                                                           # `/tick rate` begins at, in vanilla; what `/gamerule` has set is
                                                           # the world's, and stands over these. `respawn-radius` is there for the
                                                           # tests, whose players all stand on one block: who runs a server says
                                                           # `/gamerule respawn_radius`)
                                                           # (`generation-cache-mb`: how much of what the generator made beyond
                                                           # what was asked for is kept for the chunks beside it - without
                                                           # what is out with the workers; a dimension, and three times it at
                                                           # the most for all, however many a data pack brings)
                                                           # (`worker-threads`: threads that read, write and generate chunks -
                                                           # one of them is kept for what is short, so of two one generates;
                                                           # 0, the default: as many as there are processors for the server,
                                                           # a container's quota counted, two at least and sixteen at most)
                                                           # (`net-threads`: threads that read, encipher and send what goes over
                                                           # the network; 0, the default: one, and in online mode one for every
                                                           # 250 seats begun, a quarter of the processors at the most)
                                                           # (`white-list`: only who is on the whitelist, or an operator, comes in - off
                                                           # unless it is set, where vanilla's default is on; `/whitelist on` and
                                                           # `off` stand over it until it is changed (access.json); `enforce-whitelist`:
                                                           # who is not on it is put out as well; `profile-server`: who is asked, in
                                                           # online mode, whose a name is that a command names)
                                                           # (`enforce-secure-profile`: in online mode, who has no key that Mojang
                                                           # signed says nothing - vanilla's default; `services-server`: who is
                                                           # asked for the keys that is checked by)
                                                           # (`ops-file`: the operators; whitelist.json, banned-players.json,
                                                           # banned-ips.json and usercache.json, in vanilla's formats, lie beside it)
                                                           # (`key-rotation-period-seconds`: how long logins are shown one public key - 60,
                                                           # 0: each its own; `allowed-connection-ids`: who names none of these behind the
                                                           # host in its handshake is not let in; `status-contact-details`: whom to ask
                                                           # about this server, told in its status)
                                                           # (`allow-flight`: nobody is put out who hangs in the air for eighty ticks;
                                                           # false unless it is set, as in vanilla)
                                                           # (`pause-when-empty-seconds`: with nobody on for so long the world is saved and nothing
                                                           # ticks until somebody comes; 60 as in vanilla, 0: never)
                                                           # (what this server can leave out, and the proxy: elaine.json, or `--dimensions.nether=false`
                                                           # and its like - docs/config.md; `--options=<path>`: another file)
                                                           # (`function-permission-level`: what a data pack's functions may do, 2 as in vanilla;
                                                           # `initial-enabled-packs`, `initial-disabled-packs`: of a world that is made
                                                           # new (`vanilla,trade_rebalance`: a world with that feature; the other
                                                           # two of the jar's are refused); `--safeMode`: no pack but the
                                                           # server's own - and what
                                                           # packs have brought into the world is forgotten by all that is
                                                           # read then, for good: copy the world first)
                                                           # (`enable-rcon`, `rcon.port`, `rcon.password`: a console from outside;
                                                           # `enable-query`, `query.port`: docs/conventions/remote-console.md)
                                                           # its stdin is the console: `op <name>` there makes the first operator
                                                           # the world is kept in ./world (--level-name=<dir>; --level-name= keeps
                                                           # nothing): a directory with a vanilla world in it is imported first

./install.sh                                               # a fresh clone, once: packages, the jar, the generated tables, a release
                                                           # build (it runs Mojang's code - see "Protocol data")
                                                           # Windows: powershell -ExecutionPolicy Bypass -File install.ps1, then
                                                           # MSYS2's UCRT64 shell for the commands of this file (`python`, not `python3`)
python3 tools/mcgen/mcgen.py --help                        # protocol data pipeline
python3 tools/mcgen/mcgen.py setup                         # only the tables: whatever of fetch / reports / blockdata / gamedata /
                                                           # worldgen is not done yet, then generate, then compare with the lock
python3 tools/mcgen/mcgen.py data blocks '^minecraft:oak_stairs$'   # a fact that only exists at runtime (shapes, hooks,
                                                           # fields, attributes, enums, menus): see the mc-reference skill
python3 tools/mcgen/cdiff.py --old 26.3 Zombie             # what a version changed in a class (docs/vanilla-reference.md)
python3 tools/mcgen/older.py [--write]                     # the numbers of older versions' files: src/world/older_rows.hpp, out of the
                                                           # reports of every version in its RELEASES (not part of `mcgen.py check`)
python3 tools/mcgen/mcgen.py worldgen_packs                # what vanilla makes of worlds out of data packs, written down for the unit tests
                                                           # (it runs Mojang's code: ask first)
python3 tools/vanilla/compare.py records_probe -k tall_ --pack tools/vanilla/packs/tall   # a probe with a data pack in both servers' worlds;
                                                           # `terrain_probe --pack=<folder or .zip>`: a pack's ground;
                                                           # `--height=<lowest>:<how high>`: the game's own, in a world as high as that
python3 tools/mcgen/roadmap.py                             # after porting a block class, adding a command or moving an area: docs/blocks-roadmap.md, site/data.js, site/areas.js, README.md's Roadmap, site/roadmap.html's lists (--check: stale?)
```

Other presets: `native` (`-march=native`, for the production box), `profile` (frame pointers + `-g`, for `perf`),
`windows-cross` (a Windows build made on Linux, after `tools/cross/sysroot.py`: it proves the Windows side compiles
and links - `docs/conventions/platforms.md`). On Windows `dev` is a debug build without sanitizers.
