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


def of_the_corpus() -> list[str]:
    """The packs of .cache/packs that say something of what a world of noise is made of, each as <name>=<path>."""
    said = re.compile(r"(?:^|/)data/[^/]+/(?:worldgen/(?:noise_settings|noise|density_function|material_rule|material_condition|carver|"
                      r"multi_noise_biome_source_parameter_list|world_preset)|dimension|dimension_type)/")
    out = []
    for pack in sorted((ROOT / ".cache" / "packs").glob("*/pack.bin")):
        with zipfile.ZipFile(pack) as z:
            if any(said.search(n) for n in z.namelist()):
                out.append(f"{pack.parent.name}={pack.resolve()}")
    return out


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
    ours = ["jar=", f"mine={(ROOT / PACK).resolve()}"]
    packs = [p if "=" in p else f"{Path(p).stem}={Path(p).resolve()}" for p in args.packs] or ours
    if args.corpus:
        packs += of_the_corpus()
    cmd = [java, *JAVA_FLAGS, "--sun-misc-unsafe-memory-access=allow", "-Xss16m", "-cp", os.pathsep.join(str(j) for j in jars), str(src), str(out), *packs]
    print(f"mcgen: running {src.relative_to(ROOT)} against {jars[0].name}, for {len(packs)} packs", flush=True)
    if subprocess.run(cmd, cwd=work).returncode != 0:
        die("worldgen_packs failed: see above")
    if args.emit:
        dest = ROOT / "tests" / "unit" / "data"
        for name in ("jar", "mine"):
            shutil.copyfile(out / f"{name}.bin", dest / f"worldgen_packs_{name}.bin")
            print(f"mcgen: tests/unit/data/worldgen_packs_{name}.bin: {(out / f'{name}.bin').stat().st_size} bytes")


def register(sub) -> None:
    q = sub.add_parser("worldgen_packs", help="RUN the extractor of what vanilla makes of worlds out of data packs -> .cache/mc/<version>/worldgen/packs/*.bin")
    q.add_argument("packs", nargs="*", help=f"a folder, a zip or a .json of paths, or <name>=<that> (default: {PACK}, and the jar's own files)")
    q.add_argument("--corpus", action="store_true", help="...and those of .cache/packs that have world generation")
    q.add_argument("--emit", action="store_true", help="copy the scripts of the default two into tests/unit/data/worldgen_packs_*.bin")
    q.set_defaults(fn=cmd_worldgen_packs)
