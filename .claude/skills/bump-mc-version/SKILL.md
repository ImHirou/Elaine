---
name: bump-mc-version
description: Move the server to a new Minecraft release or snapshot (new protocol number, new packet ids, changed packet layouts, new or changed synchronized registries). Use when the user asks to support/update to a version, when a client reports "Outdated server", or when checking what changed between two versions' network protocol.
---

# Bumping the Minecraft version

The server speaks exactly one protocol version. A bump regenerates the data, then fixes by hand only the layouts
that changed. Budget: ids and registries are automatic; expect a handful of layout changes per release.

Let `OLD` be the current version (see `src/proto/gen/current.hpp` and `meta.hpp`) and `NEW` the target.

## 1. Fetch and extract (no code from the jar is executed)

```sh
python3 tools/mcgen/mcgen.py --version NEW fetch --client
python3 tools/mcgen/mcgen.py --version NEW packets
```
`fetch` prints the new protocol number and required Java version. It refuses versions older than 26.1 (obfuscated).

## 2. Reports — needs the user

`python3 tools/mcgen/mcgen.py --version NEW reports` runs Mojang's data generator (executes the downloaded
server jar, Java version from step 1). **Ask the user to run it or to approve it.** Without it `generate` still
works but emits no tags and no block ids, and vanilla clients cannot join. When reports exist, `packets` cross-checks
its static extraction against Mojang's `packets.json` and exits non-zero on any difference — if that happens, fix
`static_packets()` in `mcgen.py` before going on.

Under the same approval, run `mcgen.py --version NEW gamedata` (it executes the jar too). It fails with a list of
problems when a field or class it names is gone - fix the extractor (`tools/mcgen/extract/`), do not skip the line.
Its files keep one record per line, so what the version changed outside the protocol is a diff away:
`diff .cache/mc/{OLD,NEW}/gamedata/blocks.json` (new blocks, changed hooks and properties), likewise `entities.json`
(synchronized data ids move when a class gains a field), `enums.json`, `registries.json`.

And `mcgen.py --version NEW worldgen` (the jar again): the density functions as the new version compiles them
and its biome parameters. `diff .cache/mc/{OLD,NEW}/worldgen/program.json` is by sampler class and field - a
class that is new there is one `src/worldgen` has no word for yet.

## 3. Generate and switch

```sh
python3 tools/mcgen/mcgen.py --version NEW generate      # writes src/proto/gen/v<NEWPROTO>/ and its lock, v<NEWPROTO>.sha256
```
Then replace the old directory name everywhere in `src/proto/gen/current.hpp` (it is the only source file that
names one) and update `DEFAULT_VERSION` in `tools/mcgen/mcgen.py`. Keep the old `v<OLDPROTO>/` directory until the
bump is finished (it is the diff base), then delete it. Neither directory is in git: what the bump commits of
`src/proto/gen/` is `current.hpp`, the new lock, and the removal of the old one (`git rm v<OLDPROTO>.sha256`).

Before the server of `OLD` is gone, have it make a world: `tests/integration/kept_world.py` (its own text says how), the older one's scenarios kept beside it.
Then the numbers that the worlds of `OLD` have in their files: enter `NEW` in `RELEASES` of `tools/mcgen/older.py` and run it with `--write` (it needs the
reports of both versions). Until `src/world/older_rows.hpp` has the step nothing compiles, and what it cannot work out it stops for. What to do then, and which
layouts to look at besides, is `docs/conventions/what-is-kept-on-disk.md`, "Files of an older version"; tags are `docs/conventions/old-versions.md`,
"When the version moves".

## 4. Find what changed

The protocol is the smaller part: behaviour changes in classes that no packet and no table names. Compare **every class of
the server's jar**, and give each one that differs a verdict (ported, mechanical, not ours, left - and why): what is not on a
list is not looked at, and a list that says "the same" without having been compared is where the bugs are.

```sh
python3 tools/mcgen/cdiff.py --old OLD --new NEW --names --from classes.txt   # which of a list differ
python3 tools/mcgen/cdiff.py --old OLD --new NEW <class>...                  # how (--codec: the wire codec alone)
```

The libraries beside the jar change too (authlib, DataFixerUpper, gson, netty: a header of a request, a text of an error,
what a strict reader takes): compare those whose version moved, as far as the server's jar uses them. What breaks first are
the extractors and generators (`gamedata`, `generate`): a name or a field of the jar that is gone stops them, and the fix is
to find out what took its place, never to skip the line. Then:

```sh
diff <(grep -h constexpr src/proto/gen/vOLD/packet_ids.hpp) <(grep -h constexpr src/proto/gen/vNEW/packet_ids.hpp)
diff src/proto/gen/vOLD/registries.hpp src/proto/gen/vNEW/registries.hpp | grep '^[<>] namespace'
```
- **Renamed/removed packets** show up as compile errors on `ids::…::kName` — good, follow them.
- **Shifted ids** need nothing: code uses the generated constants.
- **Layout changes are silent.** For *every* packet struct in `src/proto/packets.hpp`, compare the codec between
  versions:
  ```sh
  python3 tools/mcgen/cdiff.py --old OLD --new NEW --codec <class>...
  ```
  Do the same for the nested types each packet uses and for `LevelChunkSection`, `PalettedContainer`,
  `ClientboundLevelChunkPacketData`, `ClientboundLightUpdatePacketData`, `ByteBufCodecs` (new or changed
  primitives). Update `packets.hpp`, its unit tests and `tests/integration/mcproto.py` together.
- **Flow changes**: diff the bytecode of `ServerLoginPacketListenerImpl`, `ServerConfigurationPacketListenerImpl`
  and `PlayerList.placeNewPlayer` (`mcgen.py javap … --method …`) for new mandatory packets or reordered steps.
- **New synchronized registries** are picked up by `generate` automatically (it reads
  `RegistryDataLoader.SYNCHRONIZED_REGISTRIES`). `generate` warns about any that came out empty: check whether the
  registry really has no vanilla entries or its data directory is not named after its key
  (`unzip -l .cache/mc/NEW/server-inner.jar | grep 'data/minecraft/'`).

## 5. What is of a version

Recordings and golden files are of the version that made them - the unit tests' `physics_*.bin`, `walks`, `paths`, the dragon's
flights, the goldens of world generation: a change of behaviour (or of a number table) makes them disagree until a server of
NEW has recorded them anew. A test that fails for its own number, not for the server, is changed with the jar read, not to what
the server says. And a server of NEW upgrades its own worlds for good: keep a copy of the worlds that OLD made before it is started
on them.

## 6. Verify

```sh
python3 tools/mcgen/mcgen.py check                       # the directory current.hpp names is what its lock says
cmake --build --preset release && ctest --preset release
cmake --build --preset dev && ASAN_OPTIONS=detect_leaks=1 python3 tests/integration/run.py build/dev/elaine
```
The integration client reads ids and the protocol number from the generated headers, so it follows the bump; its
parsers do not — a layout you changed in C++ must be changed there too.

Finally update the Status table in `docs/status.md`, and tell the user which layouts changed and that a real-client join
test on NEW is still theirs to do.
