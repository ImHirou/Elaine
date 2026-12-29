#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a version of the game changed in classes: the pseudo-code (mcgen.py pseudo) of each class in the old jar against that
in the new one, as a unified diff, with the numbers of labels, jumps and lambdas taken out - they move with every line that is
added or taken away above them.

    python3 tools/mcgen/cdiff.py --old 26.3 Zombie net.minecraft.world.level.biome.Biome
    python3 tools/mcgen/cdiff.py --old 26.3 --codec ClientboundExplodePacket     # the wire codec alone (mcgen.py codec)
    python3 tools/mcgen/cdiff.py --old 26.3 OldName=NewName                      # renamed
    python3 tools/mcgen/cdiff.py --old 26.3 --names --from classes.txt           # a list, a name a line: which differ

A name is a class's whole one, or what it ends in (Zombie, levelgen.RetroGen); a nested class is Outer$Inner. A class that has moved to another package is
found by its last part. --new is mcgen's version unless said. Both jars have to be fetched (`mcgen.py --version X fetch`);
this reads them and runs javap, nothing of Mojang's.
"""
from __future__ import annotations

import argparse
import difflib
import re
import subprocess
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mcgen  # noqa: E402
import pseudo  # noqa: E402

AT_A_TIME = 60  # classes a JVM is given: starting one is most of what javap costs
PLAIN = ["-p", "-c", "-constants"]  # what mcgen.codec_summary reads


def classes_of(version: str) -> set[str]:
    with zipfile.ZipFile(mcgen.jar_for(version, False)) as jar:
        return {n[:-6].replace("/", ".") for n in jar.namelist() if n.endswith(".class")}


def find(name: str, have: set[str]) -> list[str]:
    """The classes a name may mean: itself; those that end in it (`levelgen.RetroGen`); and, for one that has moved to another
    package, those of its last part."""
    if name in have:
        return [name]
    ends = sorted(c for c in have if c.endswith("." + name))
    if ends:
        return ends
    last = name.rsplit(".", 1)[-1]
    return sorted(c for c in have if c.rsplit(".", 1)[-1] == last)


def printed(version: str, classes: list[str], codec: bool) -> dict[str, str]:
    """What javap prints of each class, many to a JVM."""
    flags, head = (PLAIN, "Compiled from ") if codec else (mcgen.JAVAP_CODE, "Classfile ")
    tool = mcgen.find_tool("javap", mcgen.version_info(version)["java_version"])
    jar = str(mcgen.jar_for(version, False))
    out: dict[str, str] = {}
    for i in range(0, len(classes), AT_A_TIME):
        batch = classes[i:i + AT_A_TIME]
        run = subprocess.run([tool, *(f"-J{f}" for f in mcgen.JAVA_FLAGS), *flags, "-cp", jar, *batch],
                             capture_output=True, text=True)
        if run.returncode != 0:
            mcgen.die(f"javap failed: {run.stderr.strip()}")
        parts = [p for p in re.split(rf"(?m)^(?={head})", run.stdout) if p]
        if len(parts) != len(batch):  # (a class that does not say what it was compiled from: one at a time)
            parts = [mcgen.javap_text(version, flags, [c]) for c in batch]
        out.update(zip(batch, parts))
    return out


def lines(version: str, text: str, codec: bool) -> list[str]:
    if codec:
        out = mcgen.codec_summary(text)
    else:
        out = pseudo.pseudo(mcgen.with_strings(text, version), None, counts=True).replace(mcgen.STRING_END, "")
    out = re.sub(r"(?m)^\s*L\d+:$", "  L:", out)
    out = re.sub(r"goto L\d+", "goto L", out)
    out = re.sub(r"(lambda\$\w+?\$)\d+", r"\1N", out)
    return out.splitlines()


def main() -> int:
    mcgen.utf8_mode()
    ap = argparse.ArgumentParser(prog="cdiff", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("classes", nargs="*", help="a class, or OldName=NewName")
    ap.add_argument("--old", required=True, help="the version before")
    ap.add_argument("--new", default=mcgen.DEFAULT_VERSION, help=f"the version after (default {mcgen.DEFAULT_VERSION})")
    ap.add_argument("--codec", action="store_true", help="the wire codec of each, not its pseudo-code")
    ap.add_argument("--names", action="store_true", help="a line a class: the same, changed, new, gone")
    ap.add_argument("--from", dest="listed", metavar="FILE", help="more classes, one a line")
    args = ap.parse_args()
    asked = list(args.classes)
    if args.listed:
        asked += [line.strip() for line in Path(args.listed).read_text().splitlines() if line.strip()]
    if not asked:
        ap.error("no class was named")

    have_old, have_new = classes_of(args.old), classes_of(args.new)
    pairs: list[tuple[str | None, str | None]] = []
    failed = 0
    for name in asked:
        was, _, is_now = name.partition("=")
        old = find(was, have_old)
        new = find(is_now, have_new) if is_now else find(old[0] if len(old) == 1 else was, have_new)
        if len(old) > 1 or len(new) > 1:
            print(f"cdiff: {name}: more than one class is called so, say which: {', '.join(sorted({*old, *new}))}", file=sys.stderr)
            failed = 1
        elif not old and not new:
            print(f"cdiff: {name}: in neither jar", file=sys.stderr)
            failed = 1
        else:
            pairs.append((old[0] if old else None, new[0] if new else None))

    texts_old = printed(args.old, sorted({o for o, n in pairs if o and n}), args.codec)
    texts_new = printed(args.new, sorted({n for o, n in pairs if o and n}), args.codec)
    for old, new in pairs:
        title = old if old == new else f"{old or '(none)'} -> {new or '(none)'}"
        if not old or not new:
            print(f"#### {title}: {'new' if new else 'gone'}")
            continue
        diff = list(difflib.unified_diff(lines(args.old, texts_old[old], args.codec),
                                         lines(args.new, texts_new[new], args.codec), lineterm="", n=2))[2:]
        if not diff:
            print(f"#### {title}: the same")
        elif args.names:
            added = sum(1 for line in diff if line.startswith("+"))
            gone = sum(1 for line in diff if line.startswith("-"))
            print(f"#### {title}: changed (+{added} -{gone})")
        else:
            print(f"#### {title}:")
            print("\n".join(diff))
    return failed


if __name__ == "__main__":
    sys.exit(main())
