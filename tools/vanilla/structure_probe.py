#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Are the structures of a world the ones a vanilla server puts there?

    structure_probe.py run [-k WORD]... [--stops=X:Z,...] [--keep=DIR]   # vanilla, the jar's own classes in its order, their diff
    structure_probe.py vanilla <out.json> [-k WORD]... [--stops=X:Z,...]  # runs vanilla in a world of this probe's own
    structure_probe.py jar <out.bin> <vanilla.json>                       # the jar's classes without a server, in that order
    structure_probe.py diff <vanilla.json> <out.bin>
    structure_probe.py attempts <exe> <vanilla.json>                      # what src/worldgen would try to start, chunk by chunk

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

`attempts` holds src/worldgen (build/<preset>/structure_dump, built beside the server `exe`) to the
recording's `minecraft.StructureGeneration`: every attempt at a start a server made, and how it
ended. Which structure a chunk tries is decided before any structure is asked anything - the set's
placement, its frequency, the sets it keeps away from, the draw among a set's structures, and the
next draw when the one drawn does not start - so, told how each attempt ended on the server,
src/worldgen must try the same structures in the same order in every chunk the server gave its
starts, and none in the others. That holds with no structure ported.

Where the player is taken to: the starts mcgen's census found (`mcgen.py worldgen structure_census`,
.cache/mc/<version>/worldgen/structure_census.json - the same seed), three chunks beside each: a chunk a
server decorates and does not make a chunk of the world is one that lies three from the player
(view-distance 2), and those are the chunks that are saved exactly as generation left them.

The server's world is peaceful where server.properties says so, and makes no monster then
(EntityType.canSpawn): the probe says `difficulty easy` on the console before anything is
generated beyond the spawn, which is what a server is by default. The world and the recording are
removed afterwards.
"""
from __future__ import annotations

import base64
import json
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
import mcproto as mc  # noqa: E402
import feature_probe as fp  # noqa: E402
from entity_probe import Bot  # noqa: E402
from terrain_probe import SEED, States, region_chunks, write_world  # noqa: E402
from world_probe import PORT, SERVER_DIR, Vanilla, fresh_name, raw_pump  # noqa: E402

WORLD = "structure-probe"
WORK = ROOT / ".cache" / "mc" / mc.META["version"] / "worldgen"


def census_stops(words: list[str]) -> list[tuple[int, int, str]]:
    """Where the census found a start of each structure (the first of each), as the chunk three east of it."""
    path = WORK / "structure_census.json"
    if not path.exists():
        raise SystemExit(f"{path} is missing - run: python3 tools/mcgen/mcgen.py worldgen structure_census   (or give --stops)")
    census = json.loads(path.read_text())
    if census["seed"] != SEED:
        raise SystemExit(f"the census is of seed {census['seed']}, this probe's world of {SEED}")
    stops, seen = [], set()
    for site in census["sites"]:
        if site["structure"] in seen or (words and not any(w in site["structure"] for w in words)):
            continue
        seen.add(site["structure"])
        stops.append((site["x"] + 3, site["z"], site["structure"]))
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
    valid = {name: start for name, start in (s.get("starts") or {}).items() if start.get("id") != "INVALID"}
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


def record_vanilla(out: str, seed: int, stops: list[tuple[int, int, str]], name: str | None = None) -> None:
    world = SERVER_DIR / WORLD
    if world.exists():
        shutil.rmtree(world)
    log = Path(tempfile.gettempdir()) / "structure_probe_vanilla.log"
    debug = SERVER_DIR / "debug"
    before = set(debug.glob("*.jfr")) if debug.exists() else set()
    t0 = time.time()
    try:
        write_world(world, seed, pack=None, structures=True)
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
        bad = [line for line in log.read_text().splitlines() if "Exception" in line or "ERROR" in line]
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
                statuses[tag["Status"]] = statuses.get(tag["Status"], 0) + 1
                key = f"{int(tag['xPos'])},{int(tag['zPos'])}"
                status_of[key] = tag["Status"].removeprefix("minecraft:")
                chunk = fp.read_chunk(tag, states)
                if chunk:
                    chunks[key] = chunk
                of = structures_of(tag)
                if of:
                    of["status"] = tag["Status"].removeprefix("minecraft:")
                    structures[key] = of
        Path(out).write_text(json.dumps({"seed": seed, "kept": None, "structures": True, "stops": stops, "events": events, "attempts": attempts,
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


def read_structures(path: str) -> dict:
    """replay.structures.bin (WorldgenStructures.saved), in the shape structures_of gives vanilla's."""
    r = fp.In(Path(path).read_bytes())
    assert r.bytes(8) == b"WGSTRU00", "not what a replay with structures writes"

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
    return chunks


def entity_keys(a: dict, b: dict, path: str, out: dict) -> None:
    """The keys under which two tags of one entity differ."""
    for key in sorted(set(a) | set(b)):
        here = f"{path}{key}"
        if key not in a or key not in b:
            out[here + (" (only vanilla's)" if key in a else " (only the replay's)")] = out.get(here, 0) + 1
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
    counts = {"starts": 0, "bad_starts": 0, "reloaded": 0, "references": 0, "bad_references": 0, "order": 0, "entities": 0, "bad_entities": 0, "chunks_with_entities": 0}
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
                    and reloaded(mc.Reader(base64.b64decode(a["start_tags"][name])).nbt(), b["start_tags"][name]):
                counts["reloaded"] += 1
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
          + (f"; {counts['reloaded']} more are the same but for a box that reading a start back makes smaller" if counts["reloaded"] else ""))
    print(f"{counts['references']} lists of references: {counts['bad_references']} differ, {counts['order']} more are the same in another order")
    print(f"{counts['entities']} entities in {counts['chunks_with_entities']} chunks that were not chunks of the world yet: {counts['bad_entities']} chunks differ "
          "in which entities there are, or where")
    if keys:
        print("  of the same entity, what differs is under: " + ", ".join(f"{k} ({n})" for k, n in sorted(keys.items())))
    return 1 if failed or counts["bad_starts"] or counts["bad_references"] or counts["bad_entities"] else 0


def attempts(exe: str, vanilla_path: str) -> int:
    """Every chunk the server gave its starts: the structures it tried there against the ones src/worldgen would."""
    theirs = json.loads(Path(vanilla_path).read_text())
    tool = Path(exe).resolve().parent / "structure_dump"
    built = subprocess.run(["cmake", "--build", "--preset", tool.parent.name, "--target", "structure_dump"], cwd=ROOT, capture_output=True, text=True)
    if built.returncode != 0 or not tool.exists():
        raise SystemExit(f"could not build {tool}:\n{built.stdout[-3000:]}{built.stderr[-3000:]}")
    tried: dict[tuple[int, int], list[dict]] = {}
    for a in theirs["attempts"]:           # (in the order they began)
        tried.setdefault((a["x"], a["z"]), []).append(a)
    chunks = sorted({(e["x"], e["z"]) for e in theirs["events"] if e["status"] == "structure_starts"} | set(tried))
    asked = "".join(f"{x} {z} {''.join('1' if a['success'] else '0' for a in tried.get((x, z), [])) or '-'}\n" for x, z in chunks)
    t0 = time.time()
    ran = subprocess.run([str(tool), "attempts", str(theirs["seed"])], input=asked, capture_output=True, text=True)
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
    if len(args) >= 2 and args[0] == "vanilla":
        record_vanilla(args[1], seed, stops(), args[2] if len(args) > 2 else None)
    elif len(args) >= 3 and args[0] == "jar":
        record_jar(args[1], args[2])
    elif len(args) >= 3 and args[0] == "diff":
        return diff(args[1], args[2])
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
