# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen worldgen: what vanilla's world generation is once the game has loaded.

`worldgen` RUNS tools/mcgen/extract/WorldgenRef.java against the jar and writes one JSON file per
section into .cache/mc/<version>/worldgen/:

  program   the overworld's density functions as vanilla compiled them: a graph of sampler objects
  climate   the overworld's biome parameters and the R-tree they are searched with
  features  the order vanilla puts the biomes' features in (a feature's index seeds its random
            source), which features each biome has, and the blocks that mark themselves to be
            looked at when their chunk first ticks
  math      where java.lang.Math's sine and cosine are not the ones src/worldgen computes for itself,
            for every angle a feature can make of a float (math.bin beside math.json)
  survive   BlockState.canSurvive of every block world generation names, asked state by state: the states it
            may stand on where that is all it asks, and its class where it asks more
  structures  what the game made of the structures and their sets: the order of both, the biomes of each (its tag,
            resolved), and the kernel of the Beardifier as the floats Math.pow gave it (beard.bin beside structures.json)
  census    vanilla's features run over chunks of every biome: what they do that needs a rule
  replay    chunks decorated in an order that is given (tools/vanilla/feature_probe.py)
  structure_census  vanilla's structures run on the same stand: starts of each, the chunks they stand in decorated,
            and what their pieces do that needs a rule (far reads, entities, the region's random, a piece's own state)
  golden    what vanilla computes, as the scripts the unit tests of src/worldgen replay - written
            only when asked for (`worldgen golden`); `--emit` copies them into tests/unit/data/
            (WORLDGEN_GOLDEN=structures,features in the environment: only those files again)

The JSON under data/minecraft/worldgen/ in the jar says what a world is made of; these files say
what vanilla made of that - which is what decides the bits (a division by a constant compiled into
a multiplication, a `min` that is gone because its ranges do not overlap). gen_worldgen.py turns
them into the tables of src/worldgen and stops where a class or a field it relies on is gone.
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
from pathlib import Path

from mcgen import JAVA_FLAGS, ROOT, die, find_tool, vdir, version_info, write_stamp

SECTIONS = ("program", "climate", "features", "math", "survive", "structures", "golden", "census", "replay", "structure_census")
TABLES = ("program", "climate", "features", "math", "survive", "structures")  # what a run without arguments writes, and `generate` reads


def out_dir(version: str) -> Path:
    return vdir(version) / "worldgen"


def load(version: str, section: str) -> dict:
    path = out_dir(version) / f"{section}.json"
    if not path.exists():
        die(f"{path.relative_to(ROOT)} is missing - run: mcgen.py worldgen   (it executes the jar: ask the user first)")
    return json.loads(path.read_text())


def cmd_worldgen(args) -> None:
    for s in args.sections:
        if s not in SECTIONS:
            die(f"no section '{s}' (have: {', '.join(SECTIONS)})")
    d = vdir(args.version)
    work = d / "datagen"
    jars = sorted((work / "versions").rglob("*.jar")) + sorted((work / "libraries").rglob("*.jar"))
    if not jars:
        die("bundled libraries are not unpacked yet - run: mcgen.py reports")
    java = find_tool("java", version_info(args.version)["java_version"])
    src = Path(__file__).resolve().parent / "extract" / "WorldgenRef.java"
    out = out_dir(args.version)
    out.mkdir(exist_ok=True)
    # The JDK's source launcher compiles WorldgenRef.java and the files next to it in memory, as for gamedata.
    cmd = [java, *JAVA_FLAGS, "--sun-misc-unsafe-memory-access=allow", "-cp", os.pathsep.join(str(j) for j in jars), str(src), str(out), *args.sections]
    print(f"mcgen: running {src.relative_to(ROOT)} against {jars[0].name} ({len(jars) - 1} libraries)", flush=True)
    res = subprocess.run(cmd, cwd=work)
    if res.returncode != 0:
        die(f"worldgen failed (exit {res.returncode}): the problems above are vanilla having changed under the extractor")
    if not args.sections:  # a run of some sections leaves the others as old as they were
        write_stamp(args.version, "worldgen")
    print(f"mcgen: wrote {out.relative_to(ROOT)}/")
    if getattr(args, "emit", False):
        if "golden" not in args.sections:
            die("--emit goes with the golden section: mcgen.py worldgen golden --emit")
        # The scripts are drawn with fixed seeds: the same bytes every run, so this changes a
        # tracked file only when the extractor or vanilla changed.
        dest = ROOT / "tests" / "unit" / "data"
        for src in sorted((out / "golden").glob("*.bin")):
            shutil.copyfile(src, dest / f"worldgen_{src.name}")
            print(f"mcgen: tests/unit/data/worldgen_{src.name}: {src.stat().st_size} bytes")


def register(sub) -> None:
    p = sub.add_parser("worldgen", help="RUN the world generation extractor -> .cache/mc/<version>/worldgen/*.json")
    p.add_argument("sections", nargs="*", help=f"only these sections (default: {', '.join(TABLES)}; also: golden)")
    p.add_argument("--emit", action="store_true", help="with golden: copy the scripts into tests/unit/data/worldgen_*.bin")
    p.set_defaults(fn=cmd_worldgen)
