#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Is the terrain this server makes the terrain a vanilla server makes of the same seed?

    terrain_probe.py vanilla <out.json>          # runs vanilla in a world of this probe's own; what it saved
    terrain_probe.py ours <exe> <out.json>       # the same chunks as the generator here makes them
    terrain_probe.py diff <vanilla.json> <ours.json>
    tools/vanilla/compare.py terrain_probe       # all three
    ... --dimension=the_nether | the_end         # (each of the three steps) that level instead of the overworld
    ... --pack=DIR | ZIP                         # (the first two; repeatable) a data pack that lies in the world: compare.py's --pack
    ... --height=MIN_Y:HEIGHT[:MIN_Y:HEIGHT]     # (the first two) that level as high as this, and its noise as high as that (or as the level)

The unit tests hold every step of the generator to vanilla's own classes, called one by one
(`mcgen.py worldgen golden`). This holds the whole of it to a vanilla *server*: the chunks a
running server made on its worker threads, each with whatever its neighbours and its thread had
done before, and wrote to its region files.

What is compared is not what a client is sent. In a chunk a client sees the water has begun to
run - in an order that is the server's business. But a server makes more chunks than it shows:
around what a player sees lie rings of chunks that got only as far as some earlier status, and
those are saved as they stand. So:

  * every chunk vanilla saved with its biomes: the biome of each cell of four blocks, where the chunk still has them (status
    `noise_biomes` up to `spawn`), and that of each block (`biomes` or later);
  * every chunk it saved with its terrain and before it was a chunk of the world (`terrain` up to
    `spawn`) - density, aquifers, surface, carvers, and nothing run in it yet: its blocks, the
    blocks marked to be let flow, in vanilla's order, and the two heightmaps generation goes by
    where the chunk still has them.

`vanilla` writes a world by hand - a level.dat and a world_gen_settings.dat that say: this seed,
the overworld's noise generator, no structures (they would press their shapes into the terrain) -
and a data pack in it that is every biome of the jar with its features taken out (the trees and
ores of a chunk reach into the chunks beside it, also into one that is itself still bare terrain;
carvers and all else stay). It starts the reference server on it (under the rules of AGENTS.md: from .cache/vanilla-server/, the
cached jar, Java 25, `--world terrain-probe`: server.properties stays as it is), walks a bot to a
few places far apart, and stops the server. The world is removed and made anew every time.

With `--pack` the world has those data packs beneath that one, which then is every biome of theirs as well: their ground, their caves
and where their biomes lie, and nothing that stands on it. How high the level is, is what the last of them says of its dimension type.

With `--height` it has one more, made of the jar's own files like that of the biomes: the level's dimension type and its noise settings
with other heights in them. So the game's own terrain is compared where it lies in the middle of a higher world, and where its functions
are asked at heights at which no world of the game asks them.

`ours` asks the generator itself, not a server: build/<preset>/terrain_dump, a few lines over
src/worldgen that write a chunk as the steps of `terrain` leave it (tools/vanilla/terrain_dump.cpp;
this builds it if it is not there; an <exe> of that name is it). It makes every chunk near the places the bot went to; `diff`
takes those vanilla saved.

One thing can differ and be no fault: where two biomes are *exactly* as near a climate, vanilla
gives the one its thread found last, which depends on what that thread did before - another run
of the same server may give the other. `diff` counts such cells apart (`ours` says of each cell
whether it is one) and they do not fail it.
"""
from __future__ import annotations

import base64
import gzip
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from entity_probe import Bot  # noqa: E402
from world_probe import PORT, SERVER_DIR, Vanilla, fresh_name, raw_pump  # noqa: E402

WORLD = "terrain-probe"
SEED = 20261123
# Where the bot stands, in chunks: the first is the world's spawn. Far enough apart that what is
# loaded around one is not what is loaded around another.
STOPS = [(0, 0), (60, -45), (-70, 30), (25, 90)]
REACH = 7           # chunks around a stop that `ours` makes: as far as vanilla gets to biomes for a view of two
# The statuses of a chunk whose terrain is made and in which nothing has ticked yet (ChunkStatus).
BARE = ("terrain", "features", "initialize_light", "light", "spawn")
MIN_Y, SECTIONS = -64, 24
# --dimension=the_nether | the_end: that level instead - its name, its generator here (terrain_dump's
# WORLDGEN_PRESET), and where its sections begin and how many it has (its dimension type).
PACKS: list[Path] = []      # --pack=...: the lowest first; behind them that of --height
DIMENSION = "overworld"
DIMENSIONS = {"overworld": (None, -64, 24), "the_nether": ("nether", 0, 16), "the_end": ("end", 0, 16)}


# ----------------------------------------------------------------------------- vanilla's world

def named(tag: dict) -> bytes:
    """A tag as a file holds it: the root compound, with a name (the empty one)."""
    return b"\x0a\x00\x00" + mc.nbt(tag)[1:]


PACK = "no-features"


def files_of_pack(pack: Path, data: int, kind: str) -> dict:
    """The files of a data pack that are of this kind (`worldgen/biome`), by their names: those of its overlays for this version lie over its own
    (PackMetadataSection, OverlayMetadataSection). Read, and nothing else: a pack is a stranger's."""
    archive = zipfile.ZipFile(pack) if pack.is_file() else None
    names = archive.namelist() if archive else [p.relative_to(pack).as_posix() for p in pack.rglob("*") if p.is_file()]
    read = archive.read if archive else (lambda name: (pack / name).read_bytes())

    def ends(entry: dict) -> tuple[int, int]:
        major = lambda v: v[0] if isinstance(v, list) else v     # noqa: E731  ([major, minor])
        if "min_format" in entry:
            return major(entry["min_format"]), major(entry["max_format"])
        its = entry["formats"]
        return (its, its) if isinstance(its, int) else tuple(its) if isinstance(its, list) else (its["min_inclusive"], its["max_inclusive"])

    lie = [""]
    for entry in json.loads(read("pack.mcmeta")).get("overlays", {}).get("entries", []):
        least, most = ends(entry)
        if least <= data <= most:
            lie.append(entry["directory"] + "/")
    out = {}
    for root in lie:
        for name in names:
            if name.startswith(root + "data/") and f"/{kind}/" in name and name.endswith(".json"):
                out[name[len(root):]] = json.loads(read(name))
    return out


def jar_and_format() -> tuple[zipfile.ZipFile, int]:
    jar = zipfile.ZipFile(ROOT / ".cache" / "mc" / mc.META["version"] / "server-inner.jar")
    return jar, json.loads(jar.read("version.json"))["pack_version"]["data_major"]


def write_height_pack(path: Path, dimension: str, level: tuple[int, int], noise: tuple[int, int]) -> None:
    """The jar's own dimension type and noise settings of this dimension, with these heights. Made of the jar every time, inside .cache, and gone with
    the world."""
    jar, data = jar_and_format()
    kind = f"data/minecraft/dimension_type/{dimension}.json"
    settings = f"data/minecraft/worldgen/noise_settings/{DIMENSIONS[dimension][0] or dimension}.json"
    for name, says in ((kind, {"min_y": level[0], "height": level[1]}), (settings, {"noise": {"min_y": noise[0], "height": noise[1]}})):
        its = json.loads(jar.read(name))
        for key, value in says.items():
            its[key] = {**its[key], **value} if isinstance(value, dict) else value
        if "logical_height" in its:
            its["logical_height"] = min(its["logical_height"], its["height"])
        (path / name).parent.mkdir(parents=True, exist_ok=True)
        (path / name).write_text(json.dumps(its))
    (path / "pack.mcmeta").write_text(json.dumps({"pack": {"description": "terrain_probe.py: another height", "min_format": data, "max_format": data}}))


def level_of(packs: list[Path], dimension: str) -> tuple[int, int]:
    """The lowest block of this level and how many sections it has: what the last of the packs says that says anything of its type."""
    _, min_y, sections = DIMENSIONS[dimension]
    data = jar_and_format()[1]
    for pack in packs:
        its = files_of_pack(pack, data, "dimension_type").get(f"data/minecraft/dimension_type/{dimension}.json")
        if its:
            min_y, sections = its["min_y"], its["height"] // 16
    return min_y, sections


def write_pack(path: Path, beneath: list[Path] = ()) -> int:
    """A data pack of the jar's own biomes and of those of the packs beneath it, each without its features. Made of the jar every time,
    inside .cache, and gone with the world."""
    jar, data = jar_and_format()
    prefix = "data/minecraft/worldgen/biome/"
    biomes = {n: json.loads(jar.read(n)) for n in jar.namelist() if n.startswith(prefix) and n.endswith(".json")}
    for pack in beneath:
        biomes |= files_of_pack(pack, data, "worldgen/biome")
    for name, biome in biomes.items():
        biome["features"] = []
        target = path / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(json.dumps(biome))
    (path / "pack.mcmeta").write_text(json.dumps({"pack": {"description": "terrain_probe.py: no features", "min_format": data, "max_format": data}}))
    return len(biomes)


def write_world(path: Path, seed: int, pack=write_pack, pack_name: str = PACK, structures: bool = False, packs: list[Path] = ()) -> None:
    """A world vanilla has not run yet, as LevelStorageSource reads one (26.3: the dimensions and the
    seed are in data/minecraft/world_gen_settings.dat, the rest in level.dat). `pack` writes the data
    pack the world has beside vanilla's (None: it has none), `packs` lie under it, each a folder or an archive, in this order; `structures`: WorldOptions.generateStructures."""
    version = mc.META["world_version"]
    (path / "data" / "minecraft").mkdir(parents=True)
    if pack:
        pack(path / "datapacks" / pack_name)
    given = []
    for i, one in enumerate(packs):
        given.append(f"given-{i}{'.zip' if one.is_file() else ''}")
        (path / "datapacks").mkdir(exist_ok=True)
        (shutil.copytree if one.is_dir() else shutil.copy2)(one, path / "datapacks" / given[-1])
    x, z = STOPS[0][0] * 16 + 8, STOPS[0][1] * 16 + 8
    level = {"Data": {
        "DataPacks": {"Disabled": [], "Enabled": ["vanilla"] + [f"file/{one}" for one in given] + ([f"file/{pack_name}"] if pack else [])},
        "DataVersion": version, "GameType": 1, "LastPlayed": mc.Long(int(time.time() * 1000)), "LevelName": path.name,
        "ServerBrands": ["vanilla"], "Time": mc.Long(0),
        "Version": {"Id": version, "Name": mc.META["version"], "Series": "main", "Snapshot": mc.Byte(0)},
        "WasModded": mc.Byte(0), "allowCommands": mc.Byte(0),
        "difficulty_settings": {"difficulty": "peaceful", "hardcore": mc.Byte(0), "locked": mc.Byte(0)},
        "initialized": mc.Byte(1),
        "spawn": {"dimension": f"minecraft:{DIMENSION}", "pitch": mc.Float(0.0), "pos": mc.IntArray((x, 200, z)), "yaw": mc.Float(0.0)},
        "version": 19133, "version_history": mc.IntArray((version,))}}
    (path / "level.dat").write_bytes(gzip.compress(named(level)))
    noise = lambda preset, settings, kind: {
        "generator": {"biome_source": {"preset": preset, "type": "minecraft:multi_noise"}, "settings": settings, "type": "minecraft:noise"},
        "type": kind}
    settings = {"DataVersion": version, "data": {
        "bonus_chest": mc.Byte(0), "generate_structures": mc.Byte(1 if structures else 0), "seed": mc.Long(seed),
        "dimensions": {
            "minecraft:overworld": noise("minecraft:overworld", "minecraft:overworld", "minecraft:overworld"),
            "minecraft:the_nether": noise("minecraft:nether", "minecraft:nether", "minecraft:the_nether"),
            "minecraft:the_end": {"generator": {"biome_source": {"type": "minecraft:the_end"}, "settings": "minecraft:end",
                                                "type": "minecraft:noise"}, "type": "minecraft:the_end"}}}}
    (path / "data" / "minecraft" / "world_gen_settings.dat").write_bytes(gzip.compress(named(settings)))


def region_chunks(path: Path):
    """The chunks of a region file (RegionFile): their tags."""
    data = path.read_bytes()
    for i in range(1024):
        where = struct.unpack_from(">I", data, 4 * i)[0]
        if where == 0:
            continue
        at = (where >> 8) * 4096
        length, kind = struct.unpack_from(">IB", data, at)
        raw = data[at + 5:at + 4 + length]
        if kind == 2:
            raw = zlib.decompress(raw)
        elif kind == 1:
            raw = gzip.decompress(raw)
        elif kind != 3:
            raise SystemExit(f"{path}: a chunk compressed in a way this probe does not read ({kind})")
        name = struct.unpack_from(">H", raw, 1)[0]
        yield mc.Reader(raw[:1] + raw[3 + name:]).nbt()


def unpack(longs, bits: int, count: int) -> list[int]:
    """SimpleBitStorage: `count` values of `bits` bits, none across two longs."""
    per, mask, out = 64 // bits, (1 << bits) - 1, []
    for v in longs:
        v &= (1 << 64) - 1
        for k in range(per):
            out.append(v >> (k * bits) & mask)
            if len(out) == count:
                return out
    raise SystemExit("a packed array that is too short")


class States:
    """Block states by name and properties, as vanilla's own report lists them."""

    def __init__(self):
        path = ROOT / ".cache" / "mc" / mc.META["version"] / "reports" / "blocks.json"
        self.ids, self.defaults = {}, {}
        for name, block in json.loads(path.read_text()).items():
            for s in block["states"]:
                self.ids[(name, tuple(sorted(s.get("properties", {}).items())))] = s["id"]
                if s.get("default"):
                    self.defaults[name] = s.get("properties", {})

    def of(self, entry) -> int:
        """BlockState.CODEC: a name - the block's default state - or a name with the properties that are not the default's."""
        if isinstance(entry, str):
            name, given = entry, {}
        else:
            name = entry.get("Name") or entry.get("id")
            given = entry.get("Properties") or entry.get("properties") or {}
        properties = {**self.defaults[name], **{k: str(v) for k, v in given.items()}}
        return self.ids[(name, tuple(sorted(properties.items())))]


class Names(dict):
    """A number for each name, in the order they are met."""

    def __missing__(self, name: str) -> int:
        self[name] = len(self)
        return self[name]


def read_chunk(tag: dict, states: States, biome_ids: dict) -> dict | None:
    """What a saved chunk says of itself, in the ids of this version (SerializableChunkData)."""
    status = tag["status"].removeprefix("minecraft:")
    if status in ("empty", "structure_starts", "structure_references"):
        return None
    sections = {int(s["Y"]): s for s in tag["sections"]}
    # (A finished chunk has no cells any more; one that has only cells says "plains" of its blocks.)
    out = {"status": status, "biomes": [] if any("noise_biomes" in s for s in tag["sections"]) else None}
    blocks, of_blocks = bytearray(), bytearray()
    for y in range(MIN_Y >> 4, (MIN_Y >> 4) + SECTIONS):
        s = sections.get(y, {})
        for b, count in ((s.get("noise_biomes"), 64), (s.get("biomes"), 4096)):
            if b is None:
                if count == 4096 or out["biomes"] is None:
                    continue
                raise SystemExit(f"a chunk whose section {y} has no cells, and another has")
            palette = [biome_ids[name] for name in b["palette"]]
            cells = [0] * count if len(palette) == 1 else unpack(b["data"], max(1, (len(palette) - 1).bit_length()), count)
            if count == 64:
                out["biomes"] += [palette[i] for i in cells]
            else:
                of_blocks += struct.pack("<4096H", *(palette[i] for i in cells))
        bs = s.get("block_states")
        if bs is None:
            blocks += bytes(8192)
            continue
        palette = [states.of(entry) for entry in bs["palette"]]
        cells = [0] * 4096 if len(palette) == 1 else unpack(bs["data"], max(4, (len(palette) - 1).bit_length()), 4096)
        blocks += struct.pack("<4096H", *(palette[i] for i in cells))
    if status != "noise_biomes" and len(of_blocks) == SECTIONS * 8192:
        out["of_blocks"] = base64.b64encode(zlib.compress(bytes(of_blocks), 1)).decode()
    if status not in BARE:
        return out
    out["blocks"] = base64.b64encode(zlib.compress(bytes(blocks), 1)).decode()
    for kind in ("WORLD_SURFACE_WG", "OCEAN_FLOOR_WG"):
        packed = tag.get("Heightmaps", {}).get(kind)
        bits = (SECTIONS * 16).bit_length()     # ("Mth.ceillog2(chunk.getHeight() + 1)")
        out[kind] = [MIN_Y + v for v in unpack(packed, bits, 256)] if packed is not None else None
    marks = []
    for index, of in enumerate(tag.get("PostProcessing", [])):
        marks += [index << 12 | (int(m) & 0xFFF) for m in of]
    out["marks"] = marks
    return out


def record_vanilla(out: str, seed: int, name: str | None = None) -> None:
    world = SERVER_DIR / WORLD
    if world.exists():
        shutil.rmtree(world)
    log = Path(tempfile.gettempdir()) / "terrain_probe_vanilla.log"
    try:
        write_world(world, seed, pack=lambda path: write_pack(path, PACKS), packs=PACKS)
        v = Vanilla(WORLD, log)
        try:
            v.until(r"Done \(")
            bot = Bot(PORT, name or fresh_name("Tp"))
            bot.join()
            for cx, cz in STOPS:
                v.cmd(f"execute in minecraft:{DIMENSION} run tp {bot.name} {cx * 16 + 8} 200 {cz * 16 + 8}")
                # Until the chunks of the view have come and nothing more does.
                seen, quiet, end = set(), 0, time.time() + 60 * max(1, SECTIONS // 24)
                while time.time() < end and (quiet < 15 or len(seen) < 25):
                    got = [mc.Reader(data) for name, data in raw_pump(bot, 0.2) if name == "level_chunk_with_light"]
                    near = {(x, z) for x, z in ((r.i32(), r.i32()) for r in got) if max(abs(x - cx), abs(z - cz)) <= 2}
                    quiet = 0 if near - seen else quiet + 1
                    seen |= near
                if len(seen) < 25:
                    raise SystemExit(f"vanilla sent {len(seen)} of the 25 chunks around {cx}, {cz}")
            bot.c.close()
            time.sleep(1.0)
        finally:
            v.stop()
        bad = [line for line in log.read_text().splitlines() if "Exception" in line or "ERROR" in line]
        if bad:
            raise SystemExit("vanilla did not take the world as it was written:\n  " + "\n  ".join(bad[:8]))
        states = States()
        biome_ids = Names()
        chunks, statuses = {}, {}
        for region in sorted((world / "dimensions" / "minecraft" / DIMENSION / "region").glob("*.mca")):
            for tag in region_chunks(region):
                statuses[tag["status"]] = statuses.get(tag["status"], 0) + 1
                chunk = read_chunk(tag, states, biome_ids)
                if chunk:
                    chunks[f"{int(tag['xPos'])},{int(tag['zPos'])}"] = chunk
        Path(out).write_text(json.dumps({"seed": seed, "min_y": MIN_Y, "sections": SECTIONS, "biomes": list(biome_ids), "chunks": chunks}))
        print(f"vanilla saved {sum(statuses.values())} chunks: " + ", ".join(f"{n} {s.removeprefix('minecraft:')}" for s, n in sorted(statuses.items())))
        print(f"{len(chunks)} with biomes, {sum(1 for c in chunks.values() if c['status'] in BARE)} with terrain nothing has run in -> {out}")
    finally:
        shutil.rmtree(world, ignore_errors=True)


# ----------------------------------------------------------------------------- ours

def record_ours(exe: str, out: str, seed: int) -> None:
    tool = Path(exe).resolve()
    if not tool.name.startswith("terrain_dump"):
        tool = tool.parent / plat.exe("terrain_dump")
        built = subprocess.run(["cmake", "--build", "--preset", tool.parent.name, "--target", "terrain_dump"], cwd=ROOT, capture_output=True, text=True)
        if built.returncode != 0 or not tool.exists():
            raise SystemExit(f"could not build {tool}:\n{built.stdout[-3000:]}{built.stderr[-3000:]}")
    wanted = sorted({(cx + dx, cz + dz) for cx, cz in STOPS for dx in range(-REACH, REACH + 1) for dz in range(-REACH, REACH + 1)})
    asked = "".join(f"{x} {z}\n" for x, z in wanted)
    env = dict(os.environ)
    if DIMENSIONS[DIMENSION][0]:
        env["WORLDGEN_PRESET"] = DIMENSIONS[DIMENSION][0]
    packs = [word for pack in PACKS for word in ("--pack", str(pack))]
    made = subprocess.run([str(tool), *packs, str(seed), out], input=asked, text=True, capture_output=True, env=env)
    if made.returncode != 0:
        raise SystemExit(f"terrain_dump failed:\n{made.stdout[-2000:]}{made.stderr[-2000:]}")
    print(f"{len(wanted)} chunks of seed {seed} -> {out}")


def read_ours(path: str) -> tuple[int, list, dict]:
    """terrain_dump's file: see tools/vanilla/terrain_dump.cpp."""
    data = Path(path).read_bytes()
    assert data[:8] == b"TERRDMP3", "not a file of terrain_dump"
    seed, count, named = struct.unpack_from("<qII", data, 8)
    at, names, chunks = 24, [], {}
    for _ in range(named):
        length = struct.unpack_from("<I", data, at)[0]
        names.append(data[at + 4:at + 4 + length].decode())
        at += 4 + length
    for _ in range(count):
        cx, cz = struct.unpack_from("<ii", data, at)
        at += 8
        biomes = struct.unpack_from(f"<{SECTIONS * 64}H", data, at)
        at += SECTIONS * 64 * 2
        tied = data[at:at + SECTIONS * 64]
        at += SECTIONS * 64
        heights = struct.unpack_from("<512i", data, at)
        at += 512 * 4
        marks_n, packed_n, biomes_n = struct.unpack_from("<III", data, at)
        at += 12
        marks = list(struct.unpack_from(f"<{marks_n}I", data, at))
        at += 4 * marks_n
        chunks[f"{cx},{cz}"] = {"biomes": biomes, "tied": tied, "WORLD_SURFACE_WG": list(heights[:256]), "OCEAN_FLOOR_WG": list(heights[256:]),
                                "marks": marks, "blocks": data[at:at + packed_n], "of_blocks": data[at + packed_n:at + packed_n + biomes_n]}
        at += packed_n + biomes_n
    return seed, names, chunks


# ----------------------------------------------------------------------------- diff

def diff(a_path: str, b_path: str) -> int:
    global MIN_Y, SECTIONS
    theirs = json.loads(Path(a_path).read_text())
    MIN_Y, SECTIONS = theirs["min_y"], theirs["sections"]
    seed, our_names, ours = read_ours(b_path)
    if theirs["seed"] != seed:
        raise SystemExit(f"two seeds: {theirs['seed']} and {seed}")
    names = theirs["biomes"]
    block_names = {}
    path = ROOT / ".cache" / "mc" / mc.META["version"] / "reports" / "blocks.json"
    for name, block in json.loads(path.read_text()).items():
        for s in block["states"]:
            block_names[s["id"]] = name.removeprefix("minecraft:")
    missing = sorted(set(theirs["chunks"]) - set(ours))
    if missing:
        print(f"{len(missing)} chunks vanilla saved lie further from the bot's stops than this probe makes them: {missing[:6]}")
    cells = biome_differ = biome_tied = 0
    blocks_asked = blocks_differ = blocks_tied = 0
    terrain = terrain_bad = 0
    failed = 0
    for key in sorted(set(theirs["chunks"]) & set(ours), key=lambda k: tuple(int(v) for v in k.split(","))):
        a, b = theirs["chunks"][key], ours[key]
        wrong = [i for i in range(SECTIONS * 64) if names[a["biomes"][i]] != our_names[b["biomes"][i]]] if a["biomes"] is not None else []
        cells += SECTIONS * 64 if a["biomes"] is not None else 0
        hard = [i for i in wrong if not b["tied"][i]]
        biome_tied += len(wrong) - len(hard)
        if hard:
            biome_differ += len(hard)
            failed += 1
            i = hard[0]
            print(f"chunk {key} ({a['status']}): {len(hard)} biome cells differ, first: section {i // 64 + (MIN_Y >> 4)} cell {i % 64}: "
                  f"vanilla {names[a['biomes'][i]]}, ours {our_names[b['biomes'][i]]}")
        if "of_blocks" in a:
            theirs_of = struct.unpack(f"<{SECTIONS * 4096}H", zlib.decompress(base64.b64decode(a["of_blocks"])))
            ours_of = struct.unpack(f"<{SECTIONS * 4096}H", zlib.decompress(b["of_blocks"], wbits=-15))
            as_ours = [our_names.index(name) if name in our_names else -1 for name in names]
            where = [i for i in range(len(ours_of)) if as_ours[theirs_of[i]] != ours_of[i]]
            blocks_asked += len(ours_of)
            if where and any(b["tied"]):     # (a block goes by the cells about it: one of those may be either)
                blocks_tied += len(where)
            elif where:
                blocks_differ += len(where)
                failed += 1
                i = where[0]
                print(f"chunk {key} ({a['status']}): the biomes of {len(where)} blocks differ, first at {i & 15}, {(i >> 8) + MIN_Y}, {i >> 4 & 15}: "
                      f"vanilla {names[theirs_of[i]]}, ours {our_names[ours_of[i]]}")
        if a["status"] not in BARE:
            continue
        terrain += 1
        said = []
        va = struct.unpack(f"<{SECTIONS * 4096}H", zlib.decompress(base64.b64decode(a["blocks"])))
        vb = struct.unpack(f"<{SECTIONS * 4096}H", zlib.decompress(b["blocks"], wbits=-15))     # (raw deflate)
        where = [i for i in range(len(va)) if va[i] != vb[i]]
        if where:
            i = where[0]
            said.append(f"{len(where)} blocks, first at {i & 15}, {(i >> 8) + MIN_Y}, {i >> 4 & 15}: vanilla "
                        f"{block_names.get(va[i], va[i])}, ours {block_names.get(vb[i], vb[i])}")
        for kind in ("WORLD_SURFACE_WG", "OCEAN_FLOOR_WG"):
            if a[kind] is not None and a[kind] != b[kind]:
                said.append(f"{kind} in {sum(1 for i in range(256) if a[kind][i] != b[kind][i])} columns")
        if a["marks"] != b["marks"]:
            said.append(f"the marks to be let flow ({len(a['marks'])} / {len(b['marks'])}, "
                        f"{'the same blocks in another order' if sorted(a['marks']) == sorted(b['marks']) else 'other blocks'})")
        if said:
            terrain_bad += 1
            failed += 1
            print(f"chunk {key}: " + "; ".join(said))
    print(f"biomes: {cells} cells of {len(set(theirs['chunks']) & set(ours))} chunks, {biome_differ} differ"
          + (f" ({biome_tied} more where two biomes are exactly as near: vanilla's own answer there depends on its thread)" if biome_tied else ""))
    print(f"biomes: {blocks_asked} blocks, {blocks_differ} differ" + (f" ({blocks_tied} more in chunks with such a cell)" if blocks_tied else ""))
    print(f"terrain: {terrain} chunks vanilla saved before anything ran in them, {terrain_bad} differ")
    if terrain == 0:
        print("no chunk to compare the terrain of: vanilla saved none at such a status")
        return 1
    return 1 if failed else 0


def main() -> int:
    args = [a for a in sys.argv[1:] if not a.startswith("-")]      # (compare.py hands on -v and --only: not this probe's)
    seed = next((int(a.split("=", 1)[1]) for a in sys.argv[1:] if a.startswith("--seed=")), SEED)
    global DIMENSION, MIN_Y, SECTIONS, PACKS
    PACKS = [Path(a.split("=", 1)[1]).resolve() for a in sys.argv[1:] if a.startswith("--pack=")]
    DIMENSION = next((a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--dimension=")), DIMENSION)
    if DIMENSION not in DIMENSIONS:
        raise SystemExit(f"--dimension={DIMENSION}: one of {', '.join(DIMENSIONS)}")
    height = next((a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--height=")), None)
    if len(args) >= 2 and args[0] in ("vanilla", "ours"):
        with tempfile.TemporaryDirectory(dir=ROOT / ".cache", prefix="terrain-height-") as made:
            if height:
                its = [int(v) for v in height.split(":")]
                if len(its) not in (2, 4):
                    raise SystemExit(f"--height={height}: MIN_Y:HEIGHT, or that and as much for the noise")
                write_height_pack(Path(made) / "height", DIMENSION, (its[0], its[1]), (its[-2], its[-1]))
                PACKS.append(Path(made) / "height")
            MIN_Y, SECTIONS = level_of(PACKS, DIMENSION)
            if args[0] == "vanilla":
                record_vanilla(args[1], seed, args[2] if len(args) > 2 else None)   # (compare.py names the bot)
            elif len(args) >= 3:
                record_ours(args[1], args[2], seed)
            else:
                print(__doc__)
                return 2
    elif len(args) >= 3 and args[0] == "diff":
        return diff(args[1], args[2])
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
