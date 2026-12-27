#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""who_includes.py <header> <file>... - of the files those that reach a header of src/, by themselves or through one that they include:
which are compiled with it as a precompiled header (CMakeLists.txt, MC_PCH). Asked once, when a build directory is configured: a file
that comes to include it later is compiled without, which is slower and no different."""
import os
import re
import sys

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)


def includes(path: str) -> list[str]:
    with open(path, encoding="utf-8") as f:
        found = INCLUDE.findall(f.read())
    near = os.path.dirname(path)
    return [p for name in found for p in (os.path.join(near, name), os.path.join("src", name)) if os.path.isfile(p)]


def main() -> int:
    header, files = os.path.normpath(os.path.join("src", sys.argv[1])), sys.argv[2:]
    reaches: dict[str, bool] = {header: True}

    def look(path: str) -> bool:
        path = os.path.normpath(path)
        if path not in reaches:
            reaches[path] = False       # (two headers that include each other: whoever asks first finds it)
            reaches[path] = any([look(p) for p in includes(path)])
        return reaches[path]

    print("\n".join(f for f in files if look(f)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
