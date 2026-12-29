#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Are the structures of a world the ones a vanilla server puts there?

    structure_probe.py run [-k WORD]... [--stops=X:Z,...] [--keep=DIR]   # vanilla, the jar's own classes in its order, their diff
    structure_probe.py vanilla <out.json> [-k WORD]... [--stops=X:Z,...] [--ported=<exe>]  # runs vanilla in a world of this probe's own
    structure_probe.py jar <out.bin> <vanilla.json>                       # the jar's classes without a server, in that order
    structure_probe.py ours <exe> <out.bin> <vanilla.json>                # src/worldgen, the same (build/<preset>/feature_dump)
    structure_probe.py diff <vanilla.json> <out.bin>
    structure_probe.py ported [-k WORD]... [--keep=DIR] <exe>             # vanilla with the ported structures only, src/worldgen, their diff
    structure_probe.py ported --pack=PATH... [--per=N] [-k WORD]... <exe> # ...of a world with those data packs: where N of each of their structures start
    structure_probe.py attempts <exe> <vanilla.json>                      # what src/worldgen would try to start, chunk by chunk
    structure_probe.py window <exe> <vanilla.json> <x,z> [--radius=8]     # around a chunk that differs: src/worldgen against the jar's classes
    structure_probe.py locate [-k WORD]... [--places=X:Y:Z,...] <exe>     # `/locate structure` on both servers, their answers
    structure_probe.py eyes [--places=X:Y:Z,...] <exe>                    # an eye of ender thrown on both servers, and its flight
    structure_probe.py herds [--places=X:Y:Z,...] [--keep=FILE | --theirs=FILE] <exe>   # the animals new chunks are made with, on both
    structure_probe.py people [--places=X:Y:Z,...] [--keep=FILE | --theirs=FILE] <exe>  # who lives in the structures of new chunks, on both
    structure_probe.py spawns [-k WORD]... [--rounds=N] [--keep=FILE | --theirs=FILE] <exe>  # who comes by itself in a structure that says who

feature_probe.py with the world's structures in it (WorldOptions.generateStructures): the same
world written by hand, the same flight recording, the same replay of the server's order - see
there for why a server's order is needed at all. What a structure adds:

  * what starts in a chunk, and what a chunk refers to. A server saves both with every chunk it
    has got as far as `structure_starts` (SerializableChunkData: `structures`), the pieces as they
    are when the chunk is saved - with what their decoration left in them (the height a temple
    found for itself, whether a corridor has its spider). Compared as the tags they are.
  * the terrain that gives way to a structure (Beardifier): chunks saved with their terrain only.
  * the entities a structure makes. A chunk that is not a chunk of the world yet keeps them as
    their tags. An entity has things no generator decides - an id drawn from a source of its own -
    so what is compared is which entities there are, and where; what else differs is counted by the
    key it is under, so that it can be seen to be that and nothing more.

`run` is the probe's own soundness: the jar's classes on a stand against the server they come
from, every structure in the world. What holds src/worldgen to the server is `ported` (and
`compare.py structure_probe`, which is the same): the server's world has a data pack that gives the
structures src/worldgen does not make no biome to start in (`--ported=<exe>`: the tags
`has_structure/*` of those, emptied) - the world src/worldgen makes of the same seed - the player is
taken to starts of the ported structures only, and feature_dump replays the server's order. A start
is compared as the tag it is saved as; src/worldgen's is the start as it was made, and a server
saves one with what placing left in it (the height a hut found, the chest it has set): those entries
are told apart and counted, not held equal. An entity is compared by what it is and where.

`attempts` holds src/worldgen (build/<preset>/structure_dump, built beside the server `exe`) to the
recording's `minecraft.StructureGeneration`: every attempt at a start a server made, and how it
ended. Which structure a chunk tries is decided before any structure is asked anything - the set's
placement, its frequency, the sets it keeps away from, the draw among a set's structures, and the
next draw when the one drawn does not start - so, told how each attempt ended on the server,
src/worldgen must try the same structures in the same order in every chunk the server gave its
starts, and none in the others. That holds with no structure ported.

Where the player is taken to: the starts mcgen's census found (`mcgen.py worldgen structure_census`,
.cache/mc/<version>/worldgen/structure_census.json - the same seed), a few chunks beside each. With a
view of two chunks a server makes the chunks within four of a player chunks of the world, and
decorates the ring around them: those are the chunks that are saved exactly as generation left them.
`run` stops three chunks east of a start (what is large reaches the ring from there); `ported` five
east and five south, so that the chunk a small structure starts in, the one east of it and the one
south lie in the ring.

`window` is for a chunk `ported` says differs. A replay knows a server's order by its flight
recording, and what a server did that the recording does not tell - which of two orders a set had that
was read back from a file, what else there may be - it cannot follow. So the question a difference
asks is whether src/worldgen is wrong or the replay: `window` replays the server's steps of the chunks
within `--radius` of the chunk twice - src/worldgen, and the jar's own classes on the extractor's
stand - and compares the two with each other, chunk by chunk, and each with the server's chunk. The
two the same: src/worldgen does there what the game's code does in that order, and what the server
has otherwise is the server's. The two apart: src/worldgen is wrong, and the chunk that differs first
is where.

`herds` compares the animals chunks are generated with (NaturalSpawner.spawnMobsForChunkGeneration;
docs/conventions/spawning.md): both servers in a world of the seed without structures, the game frozen,
a bot sent to a dozen places - what it is shown there of the types our server makes, each with its place
and the way it looks, must be the same.

`people` is that with the structures in the world and nothing that spawns by itself (the game rule spawn_mobs): who
stands in a village, a hut, an igloo, a mansion, a ruin under the sea, a monument - and, beside its place and the way it
looks, what a client is told of it that its finalizeSpawn draws or its template says: which hand it uses, whether it is
young, the coat of a cat, a horse and a sheep, a villager's kind and trade, what it holds and wears. Two that differ there
stand in chunks a server decorated in another order than ours has (a chunk's draws go on from each other): `window` tells.
A zombie villager whose trade is the one the server itself drew for it as it was made is told of by nobody on vanilla.

`spawns` is about those that come afterwards, by themselves (NaturalSpawner; Structure.spawnOverrides): a bot hovers some
forty blocks over a trial chamber, then over a fortress of the nether, the game sprints a few hundred ticks and is cleared, and
again. Which places are in a piece of the structure, and which in the box around it all, is read of the world vanilla has saved.
In the rooms of a trial chamber nobody comes on either server; in a fortress's pieces the same types come on both.
How many of each is chance, and is printed.

`locate` asks both servers where the nearest of every structure and of every tag of structures is,
from a few places far apart: a player who is an operator is taken there and types `/locate
structure`, and what it is told - the component, as the tag it is sent as - is compared. The servers
are this script's two: vanilla in the world of `ported` (the structures src/worldgen does not make
have no biome to start in), ours in a new world of the same seed. A search of vanilla's loads the
chunks it asks about as far as their starts and keeps them; ours makes a chunk's starts and forgets
them: the answers are to be the same.

`eyes` throws an eye of ender (EnderEyeItem.use, EyeOfEnder) from a few places far apart, and from beside the stronghold that is
nearest to the first of them - over it, where the eye goes down -, on the two servers of `locate`, their games frozen: how it
appears and what is heard, seen and used of it; then after 1, 20, 40 and 80 ticks where it is and what it moves by, each a double
in full, which is the same on both to the last bit; and that it is gone with the next, heard. Whether it is an item then or broken
is a draw of each server's own: that it is one of the two is compared.

The server's world is peaceful where server.properties says so, and makes no monster then
(EntityType.canSpawn): the probe says `difficulty easy` on the console before anything is
generated beyond the spawn, which is what a server is by default. The world and the recording are
removed afterwards.
"""
from __future__ import annotations

import base64
import contextlib
import io
import json
import math
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
import feature_probe as fp  # noqa: E402
from entity_probe import Bot  # noqa: E402
from terrain_probe import SEED, States, region_chunks, write_world  # noqa: E402
from world_probe import OUR_PORT, PORT, SERVER_DIR, Vanilla, fresh_name, raw_pump  # noqa: E402

WORLD = "structure-probe"
WORK = ROOT / ".cache" / "mc" / mc.META["version"] / "worldgen"


def census_stops(words: list[str], per: int = 1, beside: tuple[int, int] = (3, 0)) -> list[tuple[int, int, str]]:
    """Where the census found a start of each structure (the first `per` of each), as the chunk `beside` it (so far east and south)."""
    path = WORK / "structure_census.json"
    if not path.exists():
        raise SystemExit(f"{path} is missing - run: python3 tools/mcgen/mcgen.py worldgen structure_census   (or give --stops)")
    census = json.loads(path.read_text())
    if census["seed"] != SEED:
        raise SystemExit(f"the census is of seed {census['seed']}, this probe's world of {SEED}")
    stops, seen = [], {}
    for site in census["sites"]:
        if seen.get(site["structure"], 0) >= per or (words and not any(w in site["structure"] for w in words)):
            continue
        seen[site["structure"]] = seen.get(site["structure"], 0) + 1
        stops.append((site["x"] + beside[0], site["z"] + beside[1], site["structure"]))
    if not stops:
        raise SystemExit("the census has no structure that is named so")
    return stops


def structure_events(recording: Path) -> list[dict]:
    """minecraft.StructureGeneration of the overworld: every Structure.generate a server ran - {structure, x, z, success}."""
    printed = subprocess.run([fp.JFR, "print", "--json", "--events", "minecraft.StructureGeneration", str(recording)], capture_output=True, text=True)
    if printed.returncode != 0:
        raise SystemExit(f"jfr print failed: {printed.stderr[-2000:]}")
    events = []
    for e in json.loads(printed.stdout)["recording"]["events"]:
        v = e["values"]
        if v["level"] != "minecraft:overworld":
            continue
        events.append({"structure": v["structure"], "x": v["chunkPosX"], "z": v["chunkPosZ"], "success": bool(v["success"]), "start": fp.instant(v["startTime"])})
    events.sort(key=lambda e: e["start"])
    return events


def structures_of(tag: dict) -> dict | None:
    """What a saved chunk says of structures and entities: starts and entities as text, references as they are."""
    out = {}
    s = tag.get("structures") or {}
    valid = {name: start for name, start in (s.get("starts") or {}).items() if start.get("Children")}
    if valid:
        out["starts"] = {name: mc.snbt(start) for name, start in valid.items()}
        out["start_tags"] = {name: base64.b64encode(mc.nbt(start)).decode() for name, start in valid.items()}
    references = {name: [int(v) for v in longs] for name, longs in (s.get("References") or {}).items() if len(longs)}
    if references:
        out["references"] = references
    if tag.get("entities"):
        out["entities"] = [mc.snbt(e) for e in tag["entities"]]
        out["entity_tags"] = [base64.b64encode(mc.nbt(e)).decode() for e in tag["entities"]]
    return out or None


def tool_beside(exe: str, name: str) -> Path:
    """The program `name` that is built beside the server `exe`, as its preset builds it now. A folder that is no preset's has it ready or not at
    all: then whoever put the server there puts this there too."""
    tool = Path(exe).resolve().parent / plat.exe(name)
    presets = {p["name"] for p in json.loads((ROOT / "CMakePresets.json").read_text())["buildPresets"]}
    if tool.parent.name not in presets:
        if not tool.exists():
            raise SystemExit(f"{tool} is not there, and {tool.parent.name} is no preset that it could be built of")
        return tool
    built = subprocess.run(["cmake", "--build", "--preset", tool.parent.name, "--target", name], cwd=ROOT, capture_output=True, text=True)
    if built.returncode != 0 or not tool.exists():
        raise SystemExit(f"could not build {tool}:\n{built.stdout[-3000:]}{built.stderr[-3000:]}")
    return tool


def with_packs(packs: list[str]) -> list[str]:
    """`--pack <each>`, as both dumps take them (tools/vanilla/packs_of.hpp)."""
    return [word for pack in packs for word in ("--pack", str(pack))]


def ported_structures(exe: str, packs: list[str] = ()) -> list[str]:
    """The structures src/worldgen makes (build/<preset>/structure_dump beside the server `exe`), those of the packs among them."""
    tool = tool_beside(exe, "structure_dump")
    return subprocess.run([str(tool), "ported", *with_packs(packs)], capture_output=True, text=True, check=True).stdout.split()


def pack_stops(exe: str, seed: int, packs: list[str], words: list[str], per: int = 1) -> list[tuple[int, int, str]]:
    """Where the structures of the packs start next to the origin, as src/worldgen has it: a chunk five east and five south of each
    (ported_stops), once where two come to the same."""
    named = [name for name in ported_structures(exe, packs) if ":" in name and (not words or any(w in name for w in words))]
    if not named:
        raise SystemExit("the packs have no structure that is named so and starts")
    said = subprocess.run([str(tool_beside(exe, "structure_dump")), "sites", str(seed), str(per), *named, *with_packs(packs)],
                          capture_output=True, text=True, check=True).stdout
    stops = {}
    for line in said.splitlines():
        name, x, z = line.split()
        stops.setdefault((int(x) + 5, int(z) + 5), name)
    if missing := sorted(set(named) - {line.split()[0] for line in said.splitlines()}):
        print(f"{len(missing)} structures start nowhere near in the overworld: {', '.join(missing[:12])}")
    return [(x, z, name) for (x, z), name in stops.items()]


def isolation_pack(ported: list[str], more: bool = False):
    """Writes a data pack in which every structure but `ported` has no biome to start in: the tag its `biomes` names, emptied. `more`: some of
    them are other data packs', whatever they are called."""
    def write(path: Path) -> None:
        import zipfile
        jar = zipfile.ZipFile(ROOT / ".cache" / "mc" / mc.META["version"] / "server-inner.jar")
        data = json.loads(jar.read("version.json"))["pack_version"]["data_major"]
        prefix = "data/minecraft/worldgen/structure/"
        tags: dict[str, set[str]] = {}
        for entry in jar.namelist():
            if not entry.startswith(prefix) or not entry.endswith(".json"):
                continue
            name = entry[len(prefix):-5]
            biomes = json.loads(jar.read(entry))["biomes"]
            if not isinstance(biomes, str) or not biomes.startswith("#minecraft:"):
                raise SystemExit(f"the structure {name} names its biomes as {biomes!r}: this probe empties a tag")
            tags.setdefault(biomes[len("#minecraft:"):], set()).add(name)
        for name in ported:
            if not more and not any(name in of for of in tags.values()):
                raise SystemExit(f"the jar has no structure {name}")
        for tag, of in sorted(tags.items()):
            if of <= set(ported):
                continue
            if of & set(ported):
                raise SystemExit(f"the biome tag {tag} is that of {sorted(of)}: of structures that are ported and of ones that are not")
            file = path / "data" / "minecraft" / "tags" / "worldgen" / "biome" / f"{tag}.json"
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(json.dumps({"replace": True, "values": []}))
        path.mkdir(parents=True, exist_ok=True)     # (where every structure is ported there is no tag to empty)
        (path / "pack.mcmeta").write_text(json.dumps({"pack": {"description": "structure_probe.py: only some structures", "min_format": data, "max_format": data}}))
    return write


def record_vanilla(out: str, seed: int, stops: list[tuple[int, int, str]], name: str | None = None, ported: list[str] | None = None,
                   packs: list[str] = ()) -> None:
    """`ported`: the structures the world has (None: the game's own, all of them). `packs`: the data packs it has on."""
    world = SERVER_DIR / WORLD
    if world.exists():
        shutil.rmtree(world)
    log = Path(tempfile.gettempdir()) / "structure_probe_vanilla.log"
    debug = SERVER_DIR / "debug"
    before = set(debug.glob("*.jfr")) if debug.exists() else set()
    t0 = time.time()
    try:
        write_world(world, seed, pack=None if ported is None else isolation_pack(ported, bool(packs)), pack_name="only-some-structures", structures=True,
                    packs=[Path(p) for p in packs])
        v = Vanilla(WORLD, log, ("--jfrProfile",))
        try:
            v.until(r"Done \(")
            v.cmd("difficulty easy")
            bot = Bot(PORT, name or fresh_name("Sp"))
            bot.join()
            for cx, cz, what in stops:
                v.cmd(f"tp {bot.name} {cx * 16 + 8} 250 {cz * 16 + 8}")
                # Until the chunks of the view have come and nothing more does. (A chunk the player had in
                # view at the place before is not sent again: where two places are near each other, fewer
                # than the twenty-five come, and then it is the silence that says the server is done.)
                seen, quiet, end = set(), 0, time.time() + 180
                while time.time() < end and (quiet < 15 or (len(seen) < 25 and quiet < 60)):
                    got = [mc.Reader(data) for kind, data in raw_pump(bot, 0.2) if kind == "level_chunk_with_light"]
                    near = {(x, z) for x, z in ((r.i32(), r.i32()) for r in got) if max(abs(x - cx), abs(z - cz)) <= 2}
                    quiet = 0 if near - seen else quiet + 1
                    seen |= near
                if quiet < 15:
                    raise SystemExit(f"vanilla was still sending the chunks around {cx}, {cz} ({what}) after three minutes ({len(seen)} of 25)")
            bot.c.close()
            time.sleep(1.0)
        finally:
            v.stop()
        bad = [line for line in log.read_text().splitlines() if ("Exception" in line or "ERROR" in line)
               and "Failed to parse jigsaw replacement state" not in line]      # (a pack's template may say what is none: the block is left out)
        if bad:
            raise SystemExit("vanilla did not take the world as it was written:\n  " + "\n  ".join(bad[:8]))
        recordings = sorted(set(debug.glob("*.jfr")) - before)
        if len(recordings) != 1:
            raise SystemExit(f"the server left {len(recordings)} flight recordings in {debug}: one was expected (--jfrProfile)")
        events = fp.generation_events(recordings[0])
        attempts = structure_events(recordings[0])
        states = States()
        chunks, structures, statuses, status_of = {}, {}, {}, {}
        for region in sorted((world / "dimensions" / "minecraft" / "overworld" / "region").glob("*.mca")):
            for tag in region_chunks(region):
                statuses[tag["status"]] = statuses.get(tag["status"], 0) + 1
                key = f"{int(tag['xPos'])},{int(tag['zPos'])}"
                status_of[key] = tag["status"].removeprefix("minecraft:")
                chunk = fp.read_chunk(tag, states)
                if chunk:
                    chunks[key] = chunk
                of = structures_of(tag)
                if of:
                    of["status"] = tag["status"].removeprefix("minecraft:")
                    structures[key] = of
        Path(out).write_text(json.dumps({"seed": seed, "min_y": fp.MIN_Y, "sections": fp.SECTIONS, "kept": None, "structures": True, "only": ported,
                                         "packs": [str(p) for p in packs], "stops": stops, "events": events, "attempts": attempts,
                                         "chunks": chunks, "of": structures, "statuses": status_of}))
        print(f"vanilla was taken to {len(stops)} places in {time.time() - t0:.0f} s and saved {sum(statuses.values())} chunks: "
              + ", ".join(f"{n} {s.removeprefix('minecraft:')}" for s, n in sorted(statuses.items(), key=lambda kv: fp.rank(kv[0].removeprefix("minecraft:")))))
        made = {}
        for a in attempts:
            if a["success"]:
                made[a["structure"]] = made.get(a["structure"], 0) + 1
        print(f"its flight recording has {len(events)} generation events and {len(attempts)} attempts at a structure, of which "
              f"{sum(made.values())} made one: " + ", ".join(f"{n} {s.removeprefix('minecraft:')}" for s, n in sorted(made.items())))
        print(f"{len(chunks)} chunks with terrain, {len(structures)} with something of a structure -> {out}")
    finally:
        shutil.rmtree(world, ignore_errors=True)
        for recording in (set(debug.glob("*.jfr")) - before) if debug.exists() else ():
            recording.unlink()


def record_jar(out: str, vanilla_path: str) -> None:
    """The jar's own classes on the extractor's stand, in the server's order - with structures."""
    theirs = json.loads(Path(vanilla_path).read_text())
    # (What the server did not get as far as the terrain of: its starts, and what it refers to once it had got to that.)
    early = "".join(f"{'S' if status == 'structure_starts' else 'R'} {key.replace(',', ' ')}\n" for key, status in theirs["statuses"].items()
                    if fp.rank(status) < fp.rank("terrain") and status != "empty")
    (WORK / "replay.txt").write_text(f"seed {theirs['seed']}\nstructures\n" + "".join(f"{what} {x} {z}\n" for what, x, z in fp.steps(theirs["events"])) + early)
    t0 = time.time()
    ran = subprocess.run([sys.executable, str(ROOT / "tools" / "mcgen" / "mcgen.py"), "worldgen", "replay"], cwd=ROOT, capture_output=True, text=True)
    if ran.returncode != 0:
        raise SystemExit(f"mcgen.py worldgen replay failed:\n{ran.stdout[-3000:]}{ran.stderr[-3000:]}")
    said = json.loads((WORK / "replay.json").read_text())
    shutil.copyfile(WORK / "replay.bin", out)
    shutil.copyfile(WORK / "replay.structures.bin", out + ".structures")
    print(f"the jar's classes: {said['decorated']} chunks decorated in the server's order, {said['terrain']} with terrain, in {time.time() - t0:.0f} s -> {out}")
    far = {k: v for k, v in said["far"].items() if not k.endswith("far_chunk_accesses")}     # (a start is looked up in the chunk it is in)
    if far:
        print(f"read further off than a decoration writes: {far}")


def long_set_order(keys: list[int], expected: int | None = None) -> list[int]:
    """fastutil's LongOpenHashSet: the keys in the order its iterator gives them, added in the order given - to a
    new set, or (`expected`) to one made of an array of so many, whose table is another."""
    mask64 = (1 << 64) - 1

    def mix(k: int) -> int:
        h = (k & mask64) * 0x9E3779B97F4A7C15 & mask64
        h ^= h >> 32
        return (h ^ (h >> 16)) & 0xFFFFFFFF

    def array_size(n: int) -> int:
        wanted, size = math.ceil(n / 0.75), 2
        while size < wanted:
            size <<= 1
        return size

    def put(table: list, k: int) -> bool:
        at = mix(k) & (len(table) - 1)
        while table[at] is not None:
            if table[at] == k:
                return False
            at = (at + 1) & (len(table) - 1)
        table[at] = k
        return True

    table: list = [None] * array_size(16 if expected is None else expected)   # (a new set is one for sixteen)
    size, zero = 0, False
    for k in keys:
        if k == 0:
            if zero:
                continue
            zero = True
        elif not put(table, k):
            continue
        size += 1
        if size - 1 >= min(math.ceil(len(table) * 0.75), len(table) - 1):
            grown: list = [None] * array_size(size + 1)
            for old in reversed(table):
                if old is not None:
                    put(grown, old)
            table = grown
    return ([0] if zero else []) + [k for k in reversed(table) if k is not None]


def read_back(theirs: dict) -> set[str]:
    """The chunks a server read back from their files - before it decorated them, or after: `x,z` of each.
    A chunk's references to the starts of one structure are a set of chunks, walked in the set's order; a set that
    grew as createReferences added to it and one made of the list a file holds (which is that order) are two
    tables, and for some sets two orders. What a server saved says which it had when it saved: the one or the
    other - a third there is not. Which it had when it decorated the chunk, a file does not say: record_ours
    takes the one that gives the server's chunk."""
    def unpacked(v: int) -> tuple[int, int]:
        x, z = v & 0xFFFFFFFF, (v >> 32) & 0xFFFFFFFF
        return (x - (1 << 32) if x >= 1 << 31 else x, z - (1 << 32) if z >= 1 << 31 else z)

    keys = set()
    for key, of in theirs["of"].items():
        back = False
        for name, saved in of.get("references", {}).items():
            saved = [int(v) for v in saved]
            fresh = long_set_order(sorted(saved, key=unpacked))
            if saved == fresh:
                continue
            if saved != long_set_order(fresh, len(fresh)):
                raise SystemExit(f"chunk {key} refers to the starts of {name} in an order no set of them has: {[unpacked(v) for v in saved]}")
            back = True
        if back:
            keys.add(key)
    return keys


def record_ours(exe: str, out: str, vanilla_path: str) -> None:
    """src/worldgen (tools/vanilla/feature_dump.cpp --structures) in the server's order, in a world of the structures it makes."""
    theirs = json.loads(Path(vanilla_path).read_text())
    if theirs.get("only") is None:
        raise SystemExit(f"{vanilla_path} is of a world with every structure: src/worldgen is held to one that has the ported ones (vanilla --ported=<exe>)")
    packs = theirs.get("packs", [])
    if sorted(theirs["only"]) != sorted(now := ported_structures(exe, packs)):
        raise SystemExit(f"{vanilla_path} is of a world with {theirs['only']}: src/worldgen makes {now} now")
    tool = tool_beside(exe, "feature_dump")
    early = "".join(f"{'S' if status == 'structure_starts' else 'R'} {key.replace(',', ' ')}\n" for key, status in theirs["statuses"].items()
                    if fp.rank(status) < fp.rank("terrain") and status != "empty")
    asked = "".join(f"{what} {x} {z}\n" for what, x, z in fp.steps(theirs["events"])) + early
    t0 = time.time()

    def replay(back: set[str]):
        made = subprocess.run([str(tool), *with_packs(packs), str(theirs["seed"]), out, "--structures"],
                              input="".join(f"B {key.replace(',', ' ')}\n" for key in sorted(back)) + asked, text=True, capture_output=True)
        if made.returncode != 0:
            raise SystemExit(f"feature_dump failed:\n{made.stdout[-2000:]}{made.stderr[-2000:]}")

    # A chunk the server read back from a file was decorated before that, or after: the replay finds out which -
    # all of them the one way, all of them the other, and then each the way its own chunk came out the server's
    # (and what still differs the other way round, once).
    def differing() -> set[str]:
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            fp.diff(vanilla_path, out)
        return set(re.findall(r"DIFFERENT chunk (-?\d+,-?\d+)", said.getvalue()))

    back = read_back(theirs)
    replay(back)
    if back and (after := differing()):
        replay(set())
        before = differing()
        late = {key for key in back if key in after and key not in before}
        replay(back - late)
        if still := differing() & back:
            flipped = late ^ still
            replay(back - flipped)
            if len(differing()) < len(still):
                late = flipped
            else:
                replay(back - late)
        print(f"{len(back)} chunks the server read back from their files (their references are in the order of a set made of a list): "
              f"{len(back) - len(late)} replayed as decorated after that, {len(late)} as decorated before")
    r = fp.In(Path(out).read_bytes())
    assert r.bytes(8) == b"FEATDMP2"
    _, count, *counted = r.take("qI6Q")
    print(f"src/worldgen: {sum(1 for what, _, _ in fp.steps(theirs['events']) if what == 'F')} chunks decorated in the server's order, {count} with terrain, "
          f"in {time.time() - t0:.0f} s -> {out}")
    for n, what in zip(counted, ("reads beyond the nine chunks of a decoration", "writes refused there", "marks beyond them", "ticks beyond them",
                                 "blocks set outside the world's height", "block updates of a class that has no rule (worldgen/shape.hpp)")):
        if n:
            print(f"  {n} {what}")
    if counted[5]:
        raise SystemExit("a block beside a tree or a template is of a class whose updateShape is not ported: its rule goes into src/worldgen/shape.hpp")


def read_structures(path: str) -> dict:
    """replay.structures.bin (WorldgenStructures.saved), in the shape structures_of gives vanilla's - or what
    feature_dump --structures writes, which is the same but for its counts (and says "made": the starts are as
    they were made, not as placing left them)."""
    r = fp.In(Path(path).read_bytes())
    magic = r.bytes(8)
    assert magic in (b"WGSTRU00", b"WGSTRUD0"), "not what a replay with structures writes"
    made = magic == b"WGSTRUD0"

    def tag():
        raw = r.bytes(r.take("i"))
        return mc.Reader(raw[:1] + raw[3:]).nbt()   # (NbtIo.write: a root with the empty name)

    chunks = {}
    for _ in range(r.take("i")):
        x, z = r.take("i"), r.take("i")
        c = {}
        starts = {}
        for _ in range(r.take("i")):
            name = r.str()
            starts[name] = tag()
        if starts:
            c["starts"] = {name: mc.snbt(start) for name, start in starts.items()}
            c["start_tags"] = starts
        references = {}
        for _ in range(r.take("i")):
            name = r.str()
            references[name] = [r.take("q") for _ in range(r.take("i"))]
        if references:
            c["references"] = references
        entities = [tag() for _ in range(r.take("i"))]
        if entities:
            c["entities"] = [mc.snbt(e) for e in entities]
            c["entity_tags"] = entities
        chunks[f"{x},{z}"] = c
    if made:
        chunks["made"] = True
    return chunks


# What placing a piece leaves in it, by the piece's id: the entries of its tag a server saves otherwise than
# the piece was made with. ("BB": the box, which a piece that finds its own height moves.)
PLACED = {
    "minecraft:btp": {"BB"},
    "minecraft:tesh": {"BB", "HPos", "Witch", "Cat"},
    "minecraft:tejp": {"BB", "HPos", "placedMainChest", "placedHiddenChest", "placedTrap1", "placedTrap2"},
    "minecraft:tedp": {"BB", "HPos", "hasPlacedChest0", "hasPlacedChest1", "hasPlacedChest2", "hasPlacedChest3"},
    "minecraft:mscorridor": {"hps"},
    "minecraft:iglu": {"BB"},
    "minecraft:orp": {"BB", "TPY"},
    "minecraft:shipwreck": {"BB", "TPY", "height_adjusted"},
    "minecraft:rupo": {"BB"},
    "minecraft:shcc": {"Chest"},     # (a stronghold's corridor has set its chest, its portal room its spawner)
    "minecraft:shpr": {"Mob"},
}


def as_told(saved: dict, made: dict) -> dict:
    """A start a server saved, with no more said of the element of each of a jigsaw's pieces than src/worldgen says of it: of a
    data pack's that is which one it is, and not all that its file says (worldgen::write_jigsaw)."""
    pieces = []
    for x, y in zip(saved.get("Children", []), made.get("Children", [])):
        if "pool_element" in x and "projection" not in y.get("pool_element", {"projection": 0}):
            x = {**x, "pool_element": {k: v for k, v in x["pool_element"].items() if k in y["pool_element"]}}
        pieces.append(x)
    return {**saved, "Children": pieces + saved.get("Children", [])[len(pieces):]} if pieces else saved


def placed(saved: dict, made: dict) -> bool:
    """Whether a start a server saved is the one src/worldgen made, but for what placing its pieces left in them."""
    a, b = dict(saved), dict(made)
    ca, cb = a.pop("Children", []), b.pop("Children", [])
    if mc.snbt(a) != mc.snbt(b) or len(ca) != len(cb):
        return False
    for x, y in zip(ca, cb):
        left = PLACED.get(x.get("id"), set())
        if mc.snbt({k: v for k, v in x.items() if k not in left}) != mc.snbt({k: v for k, v in y.items() if k not in left}):
            return False
        if "BB" in left:      # (a box is moved up and down, or shrunk to the block the piece came to: never moved aside)
            bx, by = [int(v) for v in x["BB"]], [int(v) for v in y["BB"]]
            if not (by[0] <= bx[0] <= bx[3] <= by[3] and by[2] <= bx[2] <= bx[5] <= by[5]):
                return False
    return True


def entity_keys(a: dict, b: dict, path: str, out: dict) -> None:
    """The keys under which two tags of one entity differ."""
    for key in sorted(set(a) | set(b)):
        here = f"{path}{key}"
        if key not in a or key not in b:
            here += " (only vanilla's)" if key in a else " (only the replay's)"
            out[here] = out.get(here, 0) + 1
        elif isinstance(a[key], dict) and isinstance(b[key], dict):
            entity_keys(a[key], b[key], here + ".", out)
        elif mc.snbt(a[key]) != mc.snbt(b[key]):
            out[here] = out.get(here, 0) + 1


def reloaded(saved: dict, made: dict) -> bool:
    """Whether a start a server saved is the one that was made, but for what reading it back does to it: a piece
    of a jigsaw structure that is read from a chunk has the box of its template again (PoolElementStructurePiece's
    constructor from a tag), not the taller one JigsawPlacement gave it to keep room above it ("expansion hack")."""
    a, b = dict(saved), dict(made)
    ca, cb = a.pop("Children", []), b.pop("Children", [])
    if mc.snbt(a) != mc.snbt(b) or len(ca) != len(cb):
        return False
    for x, y in zip(ca, cb):
        if mc.snbt(x) == mc.snbt(y):
            continue
        if x.get("id") != "minecraft:jigsaw" or y.get("id") != "minecraft:jigsaw":
            return False
        bx, by = [int(v) for v in x["BB"]], [int(v) for v in y["BB"]]
        if bx[:4] != by[:4] or bx[5] != by[5] or bx[4] > by[4]:
            return False
        if mc.snbt({k: v for k, v in x.items() if k != "BB"}) != mc.snbt({k: v for k, v in y.items() if k != "BB"}):
            return False
    return True


def where(entity: dict) -> tuple:
    return (entity.get("id"), *(round(float(v), 4) for v in entity.get("Pos", ())))


def diff(a_path: str, b_path: str) -> int:
    failed = fp.diff(a_path, b_path)
    theirs = json.loads(Path(a_path).read_text())
    their, ours = theirs["of"], read_structures(b_path + ".structures")
    made = ours.pop("made", False)
    counts = {"starts": 0, "bad_starts": 0, "reloaded": 0, "placed": 0, "references": 0, "bad_references": 0, "order": 0, "entities": 0, "bad_entities": 0,
              "chunks_with_entities": 0}
    kinds, keys = {}, {}
    for key in sorted(theirs["statuses"], key=lambda k: tuple(int(v) for v in k.split(","))):
        # (What vanilla did not save, it did not get to; what it saved without a word of structures has none.)
        a, b = their.get(key, {}), ours.get(key, {})
        a["status"] = theirs["statuses"][key]
        if a["status"] == "empty":
            continue
        for name in sorted(set(a.get("starts", {})) | set(b.get("starts", {}))):
            counts["starts"] += 1
            kinds[name] = kinds.get(name, 0) + 1
            sa, sb = a.get("starts", {}).get(name), b.get("starts", {}).get(name)
            if sa != sb and sa is not None and sb is not None and "start_tags" in a \
                    and reloaded(as_told(mc.Reader(base64.b64decode(a["start_tags"][name])).nbt(), b["start_tags"][name]), b["start_tags"][name]):
                counts["reloaded"] += 1
            elif sa != sb and sa is not None and sb is not None and made and "start_tags" in a \
                    and placed(mc.Reader(base64.b64decode(a["start_tags"][name])).nbt(), b["start_tags"][name]):
                counts["placed"] += 1
            elif sa != sb:
                counts["bad_starts"] += 1
                if counts["bad_starts"] <= 8:
                    if sa is None or sb is None:
                        print(f"DIFFERENT start of {name} in chunk {key}: only {'vanilla' if sb is None else 'the replay'} has it")
                    else:
                        at = next(i for i in range(min(len(sa), len(sb)) + 1) if i >= min(len(sa), len(sb)) or sa[i] != sb[i])
                        print(f"DIFFERENT start of {name} in chunk {key} ({a['status']}): vanilla ...{sa[max(0, at - 90):at + 60]}\n"
                              f"{' ' * 61}the replay ...{sb[max(0, at - 90):at + 60]}")
        # References: a chunk has them from `structure_references` on.
        if fp.rank(a["status"]) >= fp.rank("structure_references"):
            for name in sorted(set(a.get("references", {})) | set(b.get("references", {}))):
                counts["references"] += 1
                ra, rb = a.get("references", {}).get(name, []), b.get("references", {}).get(name, [])
                if sorted(ra) != sorted(rb):
                    counts["bad_references"] += 1
                    if counts["bad_references"] <= 8:
                        print(f"DIFFERENT references to {name} in chunk {key} ({a['status']}): vanilla {sorted(ra)}, the replay {sorted(rb)}")
                elif ra != rb:
                    counts["order"] += 1
        # Entities: of a chunk that is not a chunk of the world yet (those of the world's chunks are in files of their own).
        if a["status"] != "full" and (a.get("entities") or b.get("entities")):
            counts["chunks_with_entities"] += 1
            ea = [mc.Reader(base64.b64decode(t)).nbt() for t in a.get("entity_tags", [])]
            eb = b.get("entity_tags", [])
            counts["entities"] += max(len(ea), len(eb))
            if sorted(where(e) for e in ea) != sorted(where(e) for e in eb):
                counts["bad_entities"] += 1
                if counts["bad_entities"] <= 8:
                    print(f"DIFFERENT entities in chunk {key} ({a['status']}): vanilla {sorted(where(e) for e in ea)[:6]}, the replay {sorted(where(e) for e in eb)[:6]}")
            else:
                for x, y in zip(sorted(ea, key=where), sorted(eb, key=where)):
                    entity_keys(x, y, f"{x.get('id', '?').removeprefix('minecraft:')}: ", keys)
    print(f"{counts['starts']} starts in chunks vanilla saved ({', '.join(f'{n} {s.removeprefix(chr(109) + 'inecraft:')}' for s, n in sorted(kinds.items()))}): "
          f"{counts['bad_starts']} differ"
          + (f"; {counts['reloaded']} more are the same but for a box that reading a start back makes smaller" if counts["reloaded"] else "")
          + (f"; {counts['placed']} more are the same but for what placing their pieces left in them" if counts["placed"] else ""))
    print(f"{counts['references']} lists of references: {counts['bad_references']} differ, {counts['order']} more are the same in another order")
    print(f"{counts['entities']} entities in {counts['chunks_with_entities']} chunks that were not chunks of the world yet: {counts['bad_entities']} chunks differ "
          "in which entities there are, or where")
    if keys:
        print("  of the same entity, what differs is under: " + ", ".join(f"{k} ({n})" for k, n in sorted(keys.items())))
    return 1 if failed or counts["bad_starts"] or counts["bad_references"] or counts["bad_entities"] else 0


def attempts(exe: str, vanilla_path: str) -> int:
    """Every chunk the server gave its starts: the structures it tried there against the ones src/worldgen would."""
    theirs = json.loads(Path(vanilla_path).read_text())
    tool = tool_beside(exe, "structure_dump")
    tried: dict[tuple[int, int], list[dict]] = {}
    for a in theirs["attempts"]:           # (in the order they began)
        tried.setdefault((a["x"], a["z"]), []).append(a)
    chunks = sorted({(e["x"], e["z"]) for e in theirs["events"] if e["status"] == "structure_starts"} | set(tried))
    asked = "".join(f"{x} {z} {''.join('1' if a['success'] else '0' for a in tried.get((x, z), [])) or '-'}\n" for x, z in chunks)
    t0 = time.time()
    ran = subprocess.run([str(tool), *with_packs(theirs.get("packs", [])), "attempts", str(theirs["seed"])] + (["ported"] if theirs.get("only") is not None else []),
                         input=asked, capture_output=True, text=True)
    if ran.returncode != 0:
        raise SystemExit(f"structure_dump failed:\n{ran.stdout[-2000:]}{ran.stderr[-2000:]}")
    differ, total, by_structure = [], 0, {}
    for line in ran.stdout.splitlines():
        x, z, *ours = line.split()
        want = [a["structure"].removeprefix("minecraft:") for a in tried.get((int(x), int(z)), [])]
        total += len(want)
        for name in want:
            by_structure[name] = by_structure.get(name, 0) + 1
        if ours != want:
            differ.append(f"  {x}, {z}: {' '.join(ours) or 'nothing'} - the server tried {' '.join(want) or 'nothing'}")
    print(f"{len(chunks)} chunks a server gave their starts, {total} attempts at {len(by_structure)} structures in {len(tried)} of them; "
          f"src/worldgen was asked in {time.time() - t0:.0f} s")
    if differ:
        print(f"{len(differ)} chunks where src/worldgen would try otherwise:\n" + "\n".join(differ[:40]))
        return 1
    print("it would try the same structures in the same order in every one")
    return 0


def window(exe: str, vanilla_path: str, cx: int, cz: int, radius: int) -> int:
    """The server's steps of the chunks within `radius` of one, replayed by src/worldgen and by the jar's classes."""
    theirs = json.loads(Path(vanilla_path).read_text())
    inside = lambda x, z, margin=0: abs(x - cx) <= radius - margin and abs(z - cz) <= radius - margin
    steps, with_terrain = [], set()
    for what, x, z in fp.steps(theirs["events"]):
        # (A chunk is decorated here if the nine it writes to have their terrain here: not the window's rim.)
        if not inside(x, z) or (what == "F" and not all((x + dx, z + dz) in with_terrain for dx in (-1, 0, 1) for dz in (-1, 0, 1))):
            continue
        if what == "T":
            with_terrain.add((x, z))
        steps.append((what, x, z))
    asked = "".join(f"{what} {x} {z}\n" for what, x, z in steps)
    decorated = [f"{x},{z}" for what, x, z in steps if what == "F"]
    with tempfile.TemporaryDirectory(prefix="structure-window-") as work:
        made = subprocess.run([str(fp.dump_tool(exe)), str(theirs["seed"]), f"{work}/ours.bin", "--structures"], input=asked, text=True, capture_output=True)
        if made.returncode != 0:
            raise SystemExit(f"feature_dump failed:\n{made.stdout[-2000:]}{made.stderr[-2000:]}")
        (WORK / "replay.txt").write_text(f"seed {theirs['seed']}\nstructures\n" + asked)
        ran = subprocess.run([sys.executable, str(ROOT / "tools" / "mcgen" / "mcgen.py"), "worldgen", "replay"], cwd=ROOT, capture_output=True, text=True)
        if ran.returncode != 0:
            raise SystemExit(f"mcgen.py worldgen replay failed:\n{ran.stdout[-3000:]}{ran.stderr[-3000:]}")
        _, ours = fp.read_ours(f"{work}/ours.bin")
        _, jar = fp.read_replay(str(WORK / "replay.bin"))
    cells = lambda chunk: struct.unpack(f"<{fp.SECTIONS * 4096}H", chunk["blocks"])
    count = lambda a, b: sum(1 for p, q in zip(a, b) if p != q)
    apart = [(key, n) for key in decorated if key in ours and key in jar and (n := count(cells(jar[key]), cells(ours[key])))]
    print(f"{len(decorated)} chunks within {radius} of {cx}, {cz} decorated in the server's order, by the jar's classes and by src/worldgen: "
          f"{len(apart)} differ between the two")
    for key, n in apart[:8]:
        print(f"DIFFERENT chunk {key}: {n} blocks are not what the jar's classes make in this order (the first to differ is where to look)")
    # What the server has: only of a chunk whose neighbours are all in the window is this the server's whole chunk.
    for key in (f"{cx + dx},{cz + dz}" for dz in (-1, 0, 1) for dx in (-1, 0, 1)):
        if key in theirs["chunks"] and key in ours and key in jar and theirs["chunks"][key]["status"] != "empty":
            served = struct.unpack(f"<{fp.SECTIONS * 4096}H", zlib.decompress(base64.b64decode(theirs["chunks"][key]["blocks"])))
            print(f"  chunk {key} ({theirs['chunks'][key]['status']}): the server's differs from the jar's classes' in {count(served, cells(jar[key]))} blocks, "
                  f"from src/worldgen's in {count(served, cells(ours[key]))}")
    if not apart:
        print("src/worldgen does what the game's code does in this order: what the server has otherwise, the replay's order does not tell")
    return 1 if apart else 0


LOCATE_PLACES = [(0, 64, 0), (2600, 120, -3300), (-7100, -30, 5200)]


def locate_names(ported: list[str], words: list[str]) -> list[str]:
    """What is asked for: every structure the world has, two it has not, and every tag of structures the jar has."""
    import zipfile
    jar = zipfile.ZipFile(ROOT / ".cache" / "mc" / mc.META["version"] / "server-inner.jar")
    prefix = "data/minecraft/tags/worldgen/structure/"
    tags = sorted("#minecraft:" + n[len(prefix):-5] for n in jar.namelist() if n.startswith(prefix) and n.endswith(".json"))
    names = ["minecraft:" + name for name in ported] + ["minecraft:fortress", "minecraft:end_city"] + tags
    return [name for name in names if not words or any(word in name for word in words)]


def locate_answers(bot: Bot, console, places: list[tuple[int, int, int]], names: list[str], patience: float) -> dict[str, str]:
    """`console(line)` types on the server's console. The answers by "x y z name"."""
    def told(seconds: float):
        """What the commands of this script are answered with: a system message about a search."""
        for kind, data in raw_pump(bot, seconds):
            if kind != "system_chat":
                continue
            value = mc.Reader(data).nbt()
            text = mc.snbt(value)
            if "commands.locate." in text or "command." in text or "argument." in text:
                return text
        return None

    console(f"op {bot.name}")
    answers = {}
    for x, y, z in places:
        console(f"tp {bot.name} {x} {y} {z}")
        end = time.time() + 60
        while time.time() < end and not any(kind == "player_position" for kind, _ in raw_pump(bot, 0.2)):
            pass
        for name in names:
            bot.c.send("chat_command", mc.mc_str(f"locate structure {name}"))
            end, answer = time.time() + patience, None
            while answer is None:
                if time.time() > end:
                    raise SystemExit(f"no answer to /locate structure {name} at {x} {y} {z} within {patience:.0f} s")
                answer = told(0.5)
            answers[f"{x} {y} {z} {name}"] = answer
    return answers


def locate(exe: str, seed: int, words: list[str], places: list[tuple[int, int, int]]) -> int:
    ported = ported_structures(exe)
    names = locate_names(ported, words)
    world = SERVER_DIR / WORLD
    if world.exists():
        shutil.rmtree(world)
    t0 = time.time()
    try:
        write_world(world, seed, pack=isolation_pack(ported), pack_name="only-some-structures", structures=True)
        v = Vanilla(WORLD, Path(tempfile.gettempdir()) / "structure_probe_vanilla.log")
        try:
            v.until(r"Done \(")
            bot = Bot(PORT, fresh_name("Lo"))
            bot.join()
            theirs = locate_answers(bot, v.cmd, places, names, 600)
            bot.c.close()
        finally:
            v.stop()
    finally:
        shutil.rmtree(world, ignore_errors=True)
    t1 = time.time()
    tmp = Path(tempfile.mkdtemp(prefix="structure-probe-"))
    log = open(tmp / "server.log", "w")
    proc = subprocess.Popen([str(Path(exe).resolve()), "--server-ip=127.0.0.1", f"--server-port={OUR_PORT}", "--online-mode=false", "--white-list=false", "--respawn-radius=0", "--spawn-mobs=false", "--view-distance=2",
                             "--config=/nonexistent", f"--level-name={tmp / 'world'}", f"--level-seed={seed}", f"--ops-file={tmp / 'ops.json'}"],
                            stdin=subprocess.PIPE, stdout=log, stderr=log, cwd=tmp)
    try:
        end = time.time() + 120
        while "the world begins at" not in (tmp / "server.log").read_text():
            if proc.poll() is not None or time.time() > end:
                raise SystemExit("our server did not start:\n" + (tmp / "server.log").read_text())
            time.sleep(0.05)

        def console(line: str) -> None:
            proc.stdin.write((line + "\n").encode())
            proc.stdin.flush()
        bot = Bot(OUR_PORT, fresh_name("Lo"))
        bot.join()
        ours = locate_answers(bot, console, places, names, 600)
        bot.c.close()
    finally:
        plat.ask_stop(proc)
        proc.wait(timeout=60)
        log.close()
        if proc.returncode != 0:
            print((tmp / "server.log").read_text()[-3000:])
        shutil.rmtree(tmp, ignore_errors=True)
    differ = [key for key in theirs if theirs[key] != ours[key]]
    for key in differ[:20]:
        print(f"/locate structure {key.split(' ', 3)[3]} at {' '.join(key.split(' ')[:3])}:\n  vanilla: {theirs[key]}\n  ours:    {ours[key]}")
    found = sum("commands.locate.structure.success" in answer for answer in theirs.values())
    print(f"{len(theirs)} searches from {len(places)} places ({found} found something on vanilla; vanilla {t1 - t0:.0f} s, ours {time.time() - t1:.0f} s): "
          + (f"{len(differ)} answers DIFFER" if differ else "every answer the same"))
    return 1 if differ or proc.returncode != 0 else 0


# ---- eyes: an eye of ender thrown on both servers.
EYE_PLACES = [(0, 200, 0), (2600, 120, -3300), (-7100, 150, 5200)]


def eye_flights(bot: Bot, console, places: list[tuple[int, int, int]]) -> dict[str, list[str]]:
    """What came of an eye thrown at each of the places, and a few blocks beside the nearest stronghold to the first."""
    sounds = {i: name for name, i in mc.SOUND.items() if name.startswith("kEntityEnderEye")}
    EYE = mc.ENTITY_TYPE["kEyeOfEnder"]
    seq = [0]

    def asked(line: str, word: str, seconds: float = 600) -> str:
        """What a command of the bot's is answered, as the tag it is sent as."""
        bot.c.send("chat_command", mc.mc_str(line))
        end = time.time() + seconds
        while time.time() < end:
            for kind, data in raw_pump(bot, 0.2):
                if kind == "system_chat" and word in (text := mc.snbt(mc.Reader(data).nbt())):
                    return text
        raise SystemExit(f"no answer to /{line} within {seconds:.0f} s")

    def rows(sent: list) -> tuple[list[str], int | None]:
        out, eye = [], None
        for kind, data in sent:
            r = mc.Reader(data)
            if kind == "add_entity":
                eid = r.varint()
                r.take(16)
                if (what := r.varint()) == EYE:
                    eye = eid
                    out.append(f"an eye at {(r.f64(), r.f64(), r.f64())} moving {mc.read_lp_vec3(r)}")
                elif what == mc.ENTITY_TYPE["kItem"]:
                    out.append("an item or a break")
            elif kind == "swing_animation":
                out.append("the arm")
            elif kind == "sound" and (sound := r.varint() - 1) in sounds:
                source, _ = r.varint(), r.take(12)
                volume, pitch = r.f32(), r.f32()
                out.append(f"{sounds[sound]} source {source} volume {volume:g}" + (f" pitch {pitch:g}" if "Death" in sounds[sound] else ""))
            elif kind == "level_event" and r.i32() == 2003:
                out.append("an item or a break")
        return sorted(out), eye

    def thrown_at(x: float, y: float, z: float) -> list[str]:
        console(f"tp {bot.name} {x} {y} {z}")
        end = time.time() + 60
        while time.time() < end and not any(kind == "player_position" for kind, _ in raw_pump(bot, 0.2)):
            pass
        raw_pump(bot, 3.0)      # (its chunks, so that what is there is shown)
        seq[0] += 1
        bot.c.send("use_item", mc.varint(0) + mc.varint(seq[0]) + struct.pack(">ff", 0.0, -90.0))
        sent, end = [], time.time() + 300
        while rows(sent)[1] is None:       # (a vanilla server makes the starts of the chunks it asks about first)
            if time.time() > end:
                raise SystemExit(f"no eye was seen at {x} {y} {z} within five minutes")
            sent += raw_pump(bot, 0.2)
        sent += raw_pump(bot, 1.0)
        bot.c.send("player_action", mc.varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))     # RELEASE_USE_ITEM
        out, _ = rows(sent)
        ticks = 0
        for until in (1, 20, 40, 80):
            console(f"tick step {until - ticks}")
            raw_pump(bot, 0.5 + (until - ticks) / 20)
            ticks = until
            for path in ("Pos", "Motion"):
                out.append(f"{ticks}: " + asked(f"data get entity @e[type=eye_of_ender,distance=..64,limit=1] {path}", "commands.data.entity", 30))
        console("tick step 1")
        sent = raw_pump(bot, 1.5)
        console("kill @e[type=item]")
        return out + ["81:"] + rows(sent)[0]

    console(f"op {bot.name}")
    console(f"gamemode creative {bot.name}")
    console("tick freeze")
    console(f"give {bot.name} ender_eye 2")
    raw_pump(bot, 2.0)
    out = {}
    for x, y, z in places:
        out[f"{x} {y} {z}"] = thrown_at(x, y, z)
    x, y, z = places[0]
    console(f"tp {bot.name} {x} {y} {z}")
    raw_pump(bot, 2.0)
    found = asked("locate structure #minecraft:eye_of_ender_located", "commands.locate.structure")
    at = re.search(r"/tp @s (-?\d+) ~ (-?\d+)", found)
    if not at:
        raise SystemExit(f"no stronghold is near {x} {y} {z}: {found}")
    out[f"beside {found}"] = thrown_at(int(at[1]) + 5.25, 150, int(at[2]) + 3.75)
    return out


def eyes(exe: str, seed: int, places: list[tuple[int, int, int]]) -> int:
    world = SERVER_DIR / WORLD
    if world.exists():
        shutil.rmtree(world)
    t0 = time.time()
    try:
        write_world(world, seed, pack=isolation_pack(ported_structures(exe)), pack_name="only-some-structures", structures=True)
        v = Vanilla(WORLD, Path(tempfile.gettempdir()) / "structure_probe_vanilla.log")
        try:
            v.until(r"Done \(")
            bot = Bot(PORT, fresh_name("Ey"))
            bot.join()
            theirs = eye_flights(bot, v.cmd, places)
            bot.c.close()
        finally:
            v.stop()
    finally:
        shutil.rmtree(world, ignore_errors=True)
    t1 = time.time()
    with our_server(exe, seed, "--generate-structures=true", "--spawn-mobs=false") as (proc, console):
        bot = Bot(OUR_PORT, fresh_name("Ey"))
        bot.join()
        ours = eye_flights(bot, console, places)
        bot.c.close()
    differ = 0
    for place in {**theirs, **ours}:
        a, b = theirs.get(place, []), ours.get(place, [])
        if a == b:
            continue
        differ += 1
        print(f"at {place}:")
        for i in range(max(len(a), len(b))):
            if a[i:i + 1] != b[i:i + 1]:
                print(f"  vanilla: {a[i:i + 1]}\n  ours:    {b[i:i + 1]}")
    print(f"{len(theirs)} eyes (vanilla {t1 - t0:.0f} s, ours {time.time() - t1:.0f} s): " + (f"{differ} DIFFER" if differ else "every one the same"))
    return 1 if differ or proc.returncode != 0 else 0


# ---- herds: the animals a chunk is generated with (NaturalSpawner.spawnMobsForChunkGeneration), on both servers.
# The game stands still, so each is where it was put; a bot is sent from place to place, and what it is shown
# of the types our server makes in the chunks about it is compared - type, place and the way it looks, which
# is the draw behind its place. (What a mob is made as - its colour, its young - is another random's.)
# Where the seed has herds of what our server makes (found by asking ours; both servers are asked about all that
# stands near each): a bot's view of two chunks shows it what is within 32 blocks, and what is within 30 is compared.
HERD_PLACES = [(-1576, 200, -1202), (-1140, 200, -1170), (-1148, 200, -844), (-806, 200, -1171), (-844, 200, -1247), (-794, 200, -370),
               (-765, 200, 817), (-742, 200, 1209), (-372, 200, -805), (3, 200, -1180), (37, 200, -1205), (53, 200, -760),
               (18, 200, 1169), (355, 200, -1219), (406, 200, 787), (820, 200, -395), (830, 200, 1200), (1180, 200, 0),
               (1253, 200, 828), (1610, 200, 790), (1650, 200, 354)]
HERD_TYPES = ("kCow", "kPig", "kSheep", "kChicken", "kMooshroom")
HERD_REACH = 30.0   # blocks, flat, from the bot
# people: who lives in a structure (EntityType.loadEntitiesRecursive of what a ProtoChunk holds), the same way. The
# places are of structure_test's sites of this seed: a village of the desert - with its camel - and one of the snow, a hut,
# an igloo, a mansion, a warm ruin with its drowned, a monument.
PEOPLE_PLACES = [(-5212, 150, 4926), (586, 150, 552), (597, 150, 2898), (323, 150, 795), (672, 150, 3335), (439, 150, -1520), (-872, 150, 208)]
PEOPLE_TYPES = ("kVillager", "kZombieVillager", "kIronGolem", "kCat", "kCow", "kPig", "kSheep", "kHorse", "kCamel", "kWitch", "kEvoker",
                "kVindicator", "kAllay", "kElderGuardian", "kDrowned", "kZombieNautilus", "kArmorStand")
PIG_DATA = mc._constants("entities.hpp", "pig")
# What is asked of the synchronized data of each: accessors, by the class that has them.
PEOPLE_TOLD = {"kVillager": (mc.AGEABLE_DATA["kBaby"], mc.VILLAGER_DATA["kVillagerData"]),
               "kZombieVillager": (mc.ZOMBIE_DATA["kBaby"], mc.ZOMBIE_VILLAGER_DATA["kVillagerData"]), "kDrowned": (mc.ZOMBIE_DATA["kBaby"],),
               "kCat": (mc.CAT_DATA["kVariant"], mc.CAT_DATA["kSoundVariant"]), "kCow": (mc.COW_DATA["kVariant"], mc.COW_DATA["kSoundVariant"]),
               "kPig": (PIG_DATA["kVariant"], PIG_DATA["kSoundVariant"]), "kSheep": (mc.SHEEP_DATA["kWool"],),
               "kHorse": (mc.COAT_DATA["kIdTypeVariant"],), "kZombieNautilus": (mc.ZOMBIE_NAUTILUS_DATA["kVariant"],)}


def shown_at(bot: Bot, console, x: int, y: int, z: int, quiet: float):
    """The bot is taken there: every packet it is sent, until the chunks about it have come and nothing more has for a while."""
    console(f"tp {bot.name} {x} {y} {z}")
    end = time.time() + 60
    while time.time() < end and not any(kind == "player_position" for kind, _ in raw_pump(bot, 0.2)):
        pass
    # Until the chunks about it have come and nothing more has for a while: they are made, lit and sent, and
    # what stands in them shown. Then the bot says where it stands, as a client does every second, and is
    # waited for once more: a vanilla server looks again at what a player may be shown when the player moves
    # (ChunkMap.move), not when a chunk goes out to it. (With the end of its tick: two positions in one are a kick.)
    chunks = 0
    for moved in (False, True):
        if moved:
            bot.c.send("move_player_pos", struct.pack(">dddB", x + 0.5, float(y), z + 0.5, 0))
            bot.c.send("client_tick_end")
        last, begun = time.time(), time.time()
        while (time.time() - last < quiet or chunks < 25) and time.time() - begun < 180:
            for kind, data in raw_pump(bot, 0.5):
                if kind in ("level_chunk_with_light", "add_entity"):
                    last = time.time()
                chunks += kind == "level_chunk_with_light"
                yield kind, data


def told_of(kind: str, data: dict, worn: dict) -> str:
    """What a client knows of one of the people, as text: of its data what is asked of its kind, and what it holds and wears."""
    left = kind != "kArmorStand" and data.get(mc.MOB_DATA["kMobFlags"], (0, 0))[1] & 2      # (Mob.DATA_MOB_FLAGS_ID)
    return " ".join(["left-handed"] * bool(left) + [f"{at}={data[at][1]}" for at in PEOPLE_TOLD.get(kind, ()) if at in data]
                    + [f"slot {slot}: {stack[0]}x{stack[1]}" for slot, stack in sorted(worn.items()) if stack])


def people_seen(bot: Bot, console, places: list[tuple[int, int, int]], quiet: float) -> dict[str, list]:
    """By place, who is shown about it: what it is, where, the way it looks (the byte), what is told of it."""
    kinds = {mc.ENTITY_TYPE[k]: k for k in PEOPLE_TYPES}
    bot.c.send("player_loaded")
    console(f"op {bot.name}")
    console("tick freeze")
    console("gamerule spawn_mobs false")
    console("difficulty easy")
    raw_pump(bot, 1.0)
    seen = {}
    for x, y, z in places:
        shown, data, worn = {}, {}, {}
        for kind, packet in shown_at(bot, console, x, y, z, quiet):
            r = mc.Reader(packet)
            if kind == "add_entity":
                eid = r.varint()
                r.uuid()
                etype, pos = r.varint(), (r.f64(), r.f64(), r.f64())
                mc.read_lp_vec3(r)
                r.i8()
                yaw = r.i8()
                if etype in kinds and math.hypot(pos[0] - (x + 0.5), pos[2] - (z + 0.5)) <= HERD_REACH:
                    shown[eid], data[eid], worn[eid] = (kinds[etype], *pos, yaw), {}, {}
            elif kind in ("set_entity_data", "set_equipment"):
                eid = r.varint()
                if eid not in shown:
                    continue
                if kind == "set_entity_data":
                    data[eid].update(mc.read_entity_data(r))
                    continue
                more = 0x80
                while more:
                    slot = r.u8()
                    worn[eid][slot & 0x7F], more = mc.read_item(r), slot & 0x80
        seen[f"{x} {y} {z}"] = sorted((*who, told_of(who[0], data[eid], worn[eid])) for eid, who in shown.items())
        print(f"{x} {y} {z}: {len(shown)}", flush=True)
    return seen


def herds_seen(bot: Bot, console, places: list[tuple[int, int, int]], quiet: float) -> dict[str, list]:
    """`console(line)` types on the server's console. By place, the animals shown in the chunks about it."""
    kinds = {mc.ENTITY_TYPE[k]: k[1:].lower() for k in HERD_TYPES}
    bot.c.send("player_loaded")   # (a server takes no movement from a client that has not said so)
    console(f"op {bot.name}")
    console("tick freeze")
    raw_pump(bot, 1.0)
    seen = {}
    for x, y, z in places:
        animals = []
        for kind, data in shown_at(bot, console, x, y, z, quiet):
            if kind != "add_entity":
                continue
            r = mc.Reader(data)
            r.varint(), r.uuid()
            etype, pos = r.varint(), (r.f64(), r.f64(), r.f64())
            mc.read_lp_vec3(r)
            r.i8()
            yaw = r.i8()
            if etype in kinds and math.hypot(pos[0] - (x + 0.5), pos[2] - (z + 0.5)) <= HERD_REACH:
                animals.append((kinds[etype], *pos, yaw))
        seen[f"{x} {y} {z}"] = sorted(animals)
        print(f"{x} {y} {z}: {len(animals)}", flush=True)
    return seen


@contextlib.contextmanager
def our_server(exe: str, seed: int, *options: str):
    """Our server in a new world of that seed, with a view of two chunks: its process, and `console(line)`, which types on its console."""
    tmp = Path(tempfile.mkdtemp(prefix="structure-probe-"))
    log = open(tmp / "server.log", "w")
    proc = subprocess.Popen([str(Path(exe).resolve()), "--server-ip=127.0.0.1", f"--server-port={OUR_PORT}", "--online-mode=false", "--white-list=false", "--view-distance=2",
                             "--config=/nonexistent", f"--level-name={tmp / 'world'}", f"--level-seed={seed}", f"--ops-file={tmp / 'ops.json'}", *options],
                            stdin=subprocess.PIPE, stdout=log, stderr=log, cwd=tmp)

    def console(line: str) -> None:
        proc.stdin.write((line + "\n").encode())
        proc.stdin.flush()
    try:
        end = time.time() + 120
        while "the world begins at" not in (tmp / "server.log").read_text():
            if proc.poll() is not None or time.time() > end:
                raise SystemExit("our server did not start:\n" + (tmp / "server.log").read_text())
            time.sleep(0.05)
        yield proc, console
    finally:
        plat.ask_stop(proc)
        proc.wait(timeout=60)
        log.close()
        if proc.returncode != 0:
            print((tmp / "server.log").read_text()[-3000:])
        shutil.rmtree(tmp, ignore_errors=True)


def herds(exe: str, seed: int, places: list[tuple[int, int, int]], kept: str | None = None, people: bool = False) -> int:
    """`kept`: a file `--keep` wrote - vanilla's part is taken from it, and only ours is asked again. `people`: who lives in the
    structures, in a world that has them, and not the animals of one without."""
    look = people_seen if people else herds_seen
    world = SERVER_DIR / WORLD
    t0 = time.time()
    if kept:
        theirs = {place: [tuple(animal) for animal in animals] for place, animals in json.loads(Path(kept).read_text())["vanilla"].items()}
        places = [tuple(int(v) for v in place.split()) for place in theirs]
    else:
        if world.exists():
            shutil.rmtree(world)
        try:
            write_world(world, seed, pack=None, structures=people)
            v = Vanilla(WORLD, Path(tempfile.gettempdir()) / "structure_probe_vanilla.log")
            try:
                v.until(r"Done \(")
                bot = Bot(PORT, fresh_name("He"))
                bot.join()
                theirs = look(bot, v.cmd, places, 2.5)
                bot.c.close()
            finally:
                v.stop()
        finally:
            shutil.rmtree(world, ignore_errors=True)
    t1 = time.time()
    with our_server(exe, seed, f"--generate-structures={'true' if people else 'false'}", f"--spawn-mobs={'false' if people else 'true'}") as (
            proc, console):
        bot = Bot(OUR_PORT, fresh_name("He"))
        bot.join()
        ours = look(bot, console, places, 1.5)
        bot.c.close()
    differ = 0
    for place in theirs:
        a, b = theirs[place], ours[place]
        if a == b:
            continue
        differ += 1
        print(f"at {place}: {len(a)} on vanilla, {len(b)} on ours")
        for animal in sorted(set(a) - set(b))[:12]:
            print(f"  vanilla only: {animal}")
        for animal in sorted(set(b) - set(a))[:12]:
            print(f"  ours only:    {animal}")
    total = sum(len(a) for a in theirs.values())
    print(f"{total} {'people' if people else 'animals'} at {len(theirs)} places (vanilla {t1 - t0:.0f} s, ours {time.time() - t1:.0f} s): "
          + (f"{differ} places DIFFER" if differ else "every one the same"))
    if keep := next((a.split("=", 1)[1] for a in sys.argv if a.startswith("--keep=")), None):
        Path(keep).write_text(json.dumps({"seed": seed, "vanilla": theirs, "ours": ours}, indent=1))
    return 1 if differ or proc.returncode != 0 else 0


# ---- spawns: who comes by itself where a structure says who does. The structure, its dimension, and where the bot hovers: over
# rooms and corridors of the seed's, further than 24 blocks from any (nobody comes nearer) and not as far as 128.
SPAWN_SITES = [("trial_chambers", "overworld", (8, 15, 72)), ("fortress", "the_nether", (-262, 110, -424))]
SPAWN_TICKS = 200       # a round: most of what a cap of seventy leaves room for has come by then
NO_MOB = {"kPlayer", "kItem", "kExperienceOrb", "kArrow", "kFireball", "kSmallFireball", "kFallingBlock", "kTnt", "kChestMinecart", "kItemFrame",
          "kGlowItemFrame", "kArmorStand", "kSplashPotion", "kLingeringPotion", "kAreaEffectCloud", "kLightningBolt"}


def sprinted(bot: Bot, console, ticks: int) -> list[tuple[str, bytes]]:
    """So many ticks of a game that stands still, as fast as they go: what the bot is sent, until the server says they are over."""
    console(f"tick sprint {ticks}")
    sent, end = [], time.time() + 300
    while time.time() < end:
        new = raw_pump(bot, 0.1)
        sent += new
        if any(kind == "system_chat" and b"commands.tick.sprint.report" in data for kind, data in new):
            return sent
    raise SystemExit(f"a sprint of {ticks} ticks was not over in five minutes")


def came_up(bot: Bot, console, sites: list, rounds: int) -> dict[str, list]:
    """By structure, who came by itself about the bot over it, and where: (type, x, y, z)."""
    names = {v: k for k, v in mc.ENTITY_TYPE.items()}
    bot.c.send("player_loaded")
    # (The difficulty while the rule still says that mobs come: whether monsters do is settled as it is set, and by spawn_mobs never -
    # MinecraftServer.updateMobSpawningFlags. Both servers begin in peace, for to set what is so already is no change.)
    for line in (f"op {bot.name}", "tick freeze", "difficulty normal", "gamerule spawn_mobs false", "time set 18000"):
        console(line)
    raw_pump(bot, 1.0)
    came = {}
    for name, dimension, (x, y, z) in sites:
        console(f"execute in minecraft:{dimension} run tp {bot.name} {x} {y} {z}")
        chunks, last, begun = 0, time.time(), time.time()
        while (time.time() - last < 3 or chunks < 25) and time.time() - begun < 180:
            new = sum(kind == "level_chunk_with_light" for kind, _ in raw_pump(bot, 0.5))
            chunks, last = chunks + new, time.time() if new else last
        console("kill @e[type=!player]")        # (who lives there already)
        sprinted(bot, console, 24)
        console("gamerule spawn_mobs true")
        came[name] = []
        for _ in range(rounds):
            sent = sprinted(bot, console, SPAWN_TICKS)
            console("kill @e[type=!player]")
            for kind, data in sent + sprinted(bot, console, 24):    # (they fall over, and go; who comes meanwhile counts as well)
                if kind != "add_entity":
                    continue
                r = mc.Reader(data)
                r.varint(), r.uuid()
                etype = names[r.varint()]
                if etype not in NO_MOB:
                    came[name].append((etype, r.f64(), r.f64(), r.f64()))
        console("gamerule spawn_mobs false")
        console("kill @e[type=!player]")
        sprinted(bot, console, 24)
        print(f"{name}: {len(came[name])} came in {rounds} rounds", flush=True)
    return came


def saved_boxes(world: Path, dimension: str, structure: str) -> dict[str, list]:
    """Of that structure's starts, as a world vanilla has saved has them: the boxes of their pieces, and the one around each start's."""
    pieces, around = [], []
    for path in sorted((world / "dimensions" / "minecraft" / dimension / "region").glob("r.*.mca")):
        for tag in region_chunks(path) if path.stat().st_size else ():
            start = ((tag.get("structures") or {}).get("starts") or {}).get(f"minecraft:{structure}") or {}
            boxes = [tuple(int(v) for v in piece["BB"]) for piece in start.get("Children") or ()]
            if boxes:
                pieces += boxes
                around.append(tuple(f(box[i] for box in boxes) for i, f in enumerate((min, min, min, max, max, max))))
    return {"pieces": pieces, "around": around}


def spawns(exe: str, seed: int, words: list[str], rounds: int, kept: str | None = None) -> int:
    sites = [site for site in SPAWN_SITES if not words or any(word in site[0] for word in words)]
    if kept:
        saved = json.loads(Path(kept).read_text())
        theirs, boxes = saved["vanilla"], saved["boxes"]
        sites = [site for site in sites if site[0] in theirs]
    else:
        world = SERVER_DIR / WORLD
        if world.exists():
            shutil.rmtree(world)
        try:
            write_world(world, seed, pack=None, structures=True)
            v = Vanilla(WORLD, Path(tempfile.gettempdir()) / "structure_probe_vanilla.log")
            try:
                v.until(r"Done \(")
                bot = Bot(PORT, fresh_name("Sp"))
                bot.join()
                theirs = came_up(bot, v.cmd, sites, rounds)
                bot.c.close()
            finally:
                v.stop()    # (which saves every chunk)
            boxes = {name: saved_boxes(world, dimension, name) for name, dimension, _ in sites}
        finally:
            shutil.rmtree(world, ignore_errors=True)
    with our_server(exe, seed, "--generate-structures=true", "--spawn-mobs=true", "--difficulty=peaceful") as (proc, console):
        bot = Bot(OUR_PORT, fresh_name("Sp"))
        bot.join()
        ours = came_up(bot, console, sites, rounds)
        bot.c.close()
    inside = lambda box, at: all(box[i] <= math.floor(at[i]) <= box[i + 3] for i in range(3))
    wrong = 0
    for name, _, _ in sites:
        if not boxes[name]["pieces"]:
            raise SystemExit(f"vanilla has saved no start of {name} about where the bot was: the site is wrong")
        types = []      # by server, by type: how many came in a piece, how many elsewhere in the box around it all, how many beside
        for came in (theirs[name], ours[name]):
            count: dict[str, list[int]] = {}
            for etype, *at in came:
                where = 0 if any(inside(box, at) for box in boxes[name]["pieces"]) else 1 if any(inside(box, at) for box in boxes[name]["around"]) else 2
                count.setdefault(etype, [0, 0, 0])[where] += 1
            types.append(count)
        print(f"{name}: in a piece / in the box around it / beside it, on vanilla | on ours")
        for etype in sorted({*types[0], *types[1]}):
            a, b = (" / ".join(f"{n:4d}" for n in count.get(etype, (0, 0, 0))) for count in types)
            print(f"  {etype[1:]:<18} {a} | {b}")
        # (A mob is shown where it was made, or a step from there: one in fifty that came in at a door is no answer. And who is
        # rare in a list may have come on one of the two only beside the pieces, on what else the list holds for.)
        there = [{etype for etype, (n, _, _) in count.items() if n > max(1, sum(c[0] for c in count.values()) // 50)} for count in types]
        about = [{etype for etype, (n, around, _) in count.items() if n + around > 0} for count in types]
        want = there[0]
        if not theirs[name] or not ours[name]:
            wrong += 1
            print("  WRONG: nobody came at all, in it or beside it: this says nothing")
        elif bool(there[1]) != bool(want) or there[1] - about[0] or want - about[1]:
            wrong += 1
            print(f"  WRONG: in the pieces come {sorted(there[1])} on ours, on vanilla {sorted(want)}")
    if keep := next((a.split("=", 1)[1] for a in sys.argv if a.startswith("--keep=")), None):
        Path(keep).write_text(json.dumps({"seed": seed, "vanilla": theirs, "ours": ours, "boxes": boxes}, indent=1))
    print(f"{len(sites)} structures, {rounds} rounds of {SPAWN_TICKS} ticks: " + (f"{wrong} WRONG" if wrong else "the same types in each"))
    return 1 if wrong or proc.returncode != 0 else 0


def main() -> int:
    argv = sys.argv[1:]
    words = [argv[i + 1] for i, a in enumerate(argv) if a == "-k" and i + 1 < len(argv)]
    skip = {i + 1 for i, a in enumerate(argv) if a == "-k"}
    args = [a for i, a in enumerate(argv) if not a.startswith("-") and i not in skip]
    option = lambda name: next((a.split("=", 1)[1] for a in argv if a.startswith(f"--{name}=")), None)
    seed = int(option("seed") or SEED)

    def stops():
        if option("stops"):
            return [(*(int(v) for v in stop.split(":")), "asked for") for stop in option("stops").split(",")]
        return census_stops(words)

    keep = option("keep")

    def ported_stops(ported: list[str]):
        # (the places of the ported structures only: the others are not in the world)
        if option("stops"):
            return stops()
        # Five chunks east and south of each: with a view of two chunks a server makes the chunks within four of
        # a player chunks of the world and decorates the ring around them - where the chunk a small structure
        # starts in, the one east of it and the one south are saved as their decoration left them, entities and all.
        return [stop for stop in census_stops(words, per=2, beside=(5, 5)) if stop[2] in ported]

    if len(args) >= 2 and args[0] == "vanilla":
        ported = ported_structures(option("ported")) if option("ported") else None
        record_vanilla(args[1], seed, stops() if ported is None else ported_stops(ported), args[2] if len(args) > 2 else None, ported)
    elif len(args) >= 4 and args[0] == "ours":
        record_ours(args[1], args[2], args[3])
    elif len(args) >= 2 and args[0] == "ported":
        work = Path(keep) if keep else Path(tempfile.mkdtemp(prefix="structure-probe-"))
        work.mkdir(parents=True, exist_ok=True)
        try:
            packs = [str(Path(a.split("=", 1)[1]).resolve()) for a in argv if a.startswith("--pack=")]
            ported = ported_structures(args[1], packs)
            where_to = pack_stops(args[1], seed, packs, words, int(option("per") or 1)) if packs and not option("stops") else ported_stops(ported)
            record_vanilla(str(work / "vanilla.json"), seed, where_to, None, ported, packs)
            record_ours(args[1], str(work / "ours.bin"), str(work / "vanilla.json"))
            failed = diff(str(work / "vanilla.json"), str(work / "ours.bin"))
            return attempts(args[1], str(work / "vanilla.json")) or failed
        finally:
            if not keep:
                shutil.rmtree(work, ignore_errors=True)
    elif len(args) >= 2 and args[0] == "locate":
        places = [tuple(int(v) for v in place.split(":")) for place in option("places").split(",")] if option("places") else LOCATE_PLACES
        return locate(args[1], seed, words, places)
    elif len(args) >= 2 and args[0] == "eyes":
        places = [tuple(int(v) for v in place.split(":")) for place in option("places").split(",")] if option("places") else EYE_PLACES
        return eyes(args[1], seed, places)
    elif len(args) >= 2 and args[0] in ("herds", "people"):
        people = args[0] == "people"
        places = [tuple(int(v) for v in place.split(":")) for place in option("places").split(",")] if option("places") \
            else PEOPLE_PLACES if people else HERD_PLACES
        return herds(args[1], seed, places, option("theirs"), people)
    elif len(args) >= 2 and args[0] == "spawns":
        return spawns(args[1], seed, words, int(option("rounds") or 10), option("theirs"))
    elif len(args) >= 3 and args[0] == "jar":
        record_jar(args[1], args[2])
    elif len(args) >= 3 and args[0] == "diff":
        return diff(args[1], args[2])
    elif len(args) >= 3 and args[0] == "window":   # (the chunk may begin with a minus: it is looked for among all the words)
        cx, cz = (int(v) for v in next(a for a in argv if re.fullmatch(r"-?\d+,-?\d+", a)).split(","))
        return window(args[1], args[2], cx, cz, int(option("radius") or 8))
    elif len(args) >= 3 and args[0] == "attempts":
        return attempts(args[1], args[2])
    elif args == ["run"]:
        work = Path(keep) if keep else Path(tempfile.mkdtemp(prefix="structure-probe-"))
        work.mkdir(parents=True, exist_ok=True)
        try:
            record_vanilla(str(work / "vanilla.json"), seed, stops())
            record_jar(str(work / "jar.bin"), str(work / "vanilla.json"))
            return diff(str(work / "vanilla.json"), str(work / "jar.bin"))
        finally:
            if not keep:
                shutil.rmtree(work, ignore_errors=True)
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
