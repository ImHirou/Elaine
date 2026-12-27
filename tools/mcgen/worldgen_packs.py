# SPDX-License-Identifier: GPL-3.0-or-later
"""What vanilla makes of worlds that data packs have a say in (mcgen.py worldgen_packs): scripts that the unit tests replay
(tests/unit/packs/generation_golden_test.cpp), of a pack of our own that has every type there is, of the noise settings of the jar's
that no dimension goes by - and, for whoever has them, of the packs in .cache/packs, whose scripts stay there.

It RUNS tools/mcgen/extract/WorldgenPacks.java against the jar: ask the user first. (No table is made of what it writes, and so it is no
step of `setup`.)
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import zipfile
from pathlib import Path

from mcgen import JAVA_FLAGS, ROOT, die, find_tool, vdir, version_info

PACK = "tests/unit/data/worldgen_pack.json"  # a pack of our own that has every type there is
# What of it is a test's: the file that is made -> the one in tests/unit/data.
EMITTED = {"jar.bin": "worldgen_packs_jar.bin", "mine.bin": "worldgen_packs_mine.bin", "mine.order.json": "worldgen_packs_mine_order.json",
           "blocks.bin": "worldgen_blocks.bin"}


# The packs of .cache/packs whose jigsaw structures are asked about: pools, templates of older versions and aliases that the jar has not.
STRUCTURES = ("dungeons-and-taverns", "trek", "towns-and-towers", "explorify", "katters-structures", "stellarity")


def of_the_corpus() -> list[str]:
    """The packs of .cache/packs that have something of what is asked, each as <name>:<parts>=<path>: `worlds` where one says anything of what
    a world of noise is made of, `order` with a biome of its own, `structures` of those above. The heaviest last: those with the most
    to read of world generation."""
    worlds = re.compile(r"(?:^|/)data/[^/]+/(?:worldgen/(?:noise_settings|noise|density_function|material_rule|material_condition|carver|"
                        r"multi_noise_biome_source_parameter_list|world_preset)|dimension|dimension_type)/.")
    biomes = re.compile(r"(?:^|/)data/[^/]+/worldgen/biome/.")
    out = []
    for pack in (ROOT / ".cache" / "packs").glob("*/pack.bin"):
        with zipfile.ZipFile(pack) as z:
            files = [(i.filename, i.file_size) for i in z.infolist()]
        parts = [part for part, has in (("worlds", any(worlds.search(n) for n, _ in files)), ("order", any(biomes.search(n) for n, _ in files)),
                                        ("structures", pack.parent.name in STRUCTURES)) if has]
        if parts:
            weight = sum(size for n, size in files if worlds.search(n))
            out.append((weight, f"{pack.parent.name}:{','.join(parts)}={pack.resolve()}"))
    return [said for _, said in sorted(out)]


def cmd_worldgen_packs(args) -> None:
    d = vdir(args.version)
    work = d / "datagen"
    jars = sorted((work / "versions").rglob("*.jar")) + sorted((work / "libraries").rglob("*.jar"))
    if not jars:
        die("bundled libraries are not unpacked yet - run: mcgen.py reports")
    java = find_tool("java", version_info(args.version)["java_version"])
    src = Path(__file__).resolve().parent / "extract" / "WorldgenPacks.java"
    out = d / "worldgen" / "packs"
    out.mkdir(parents=True, exist_ok=True)
    for old in [*out.glob("*.bin"), *out.glob("*.order.json")]:  # (what is not made this time is not there)
        old.unlink()
    ours = ["jar:worlds,order,structures=", f"mine={(ROOT / PACK).resolve()}"]
    packs = [p if "=" in p else f"{Path(p).stem}={Path(p).resolve()}" for p in args.packs] or ours
    if args.corpus:
        packs += of_the_corpus()
    cmd = [java, *JAVA_FLAGS, "--sun-misc-unsafe-memory-access=allow", "-Xmx3g", "-Xss16m", "-cp", os.pathsep.join(str(j) for j in jars), str(src), str(out), *packs]
    print(f"mcgen: running {src.relative_to(ROOT)} against {jars[0].name}, for {len(packs)} packs", flush=True)
    if subprocess.run(cmd, cwd=work).returncode != 0:
        die("worldgen_packs: some of it was not done: see above (what was done is written)")
    if args.emit:
        dest = ROOT / "tests" / "unit" / "data"
        for name, to in EMITTED.items():
            if not (out / name).exists():
                print(f"mcgen: {name} was not made: tests/unit/data/{to} is as it was")
                continue
            shutil.copyfile(out / name, dest / to)
            print(f"mcgen: tests/unit/data/{to}: {(dest / to).stat().st_size} bytes")


def register(sub) -> None:
    q = sub.add_parser("worldgen_packs", help="RUN the extractor of what vanilla makes of worlds out of data packs -> .cache/mc/<version>/worldgen/packs/*.bin")
    q.add_argument("packs", nargs="*", help=f"a folder, a zip or a .json of paths, or <name>[:<parts>]=<that> (default: {PACK}, and the jar's own files)")
    q.add_argument("--corpus", action="store_true", help="...and those of .cache/packs that have world generation")
    q.add_argument("--emit", action="store_true", help="copy what is a test's of it into tests/unit/data")
    q.set_defaults(fn=cmd_worldgen_packs)
