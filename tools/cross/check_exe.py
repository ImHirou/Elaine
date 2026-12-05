#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a Windows executable must not have in it, looked for in its machine code.

    tools/cross/check_exe.py build/windows-cross/elaine.exe [more.exe ...]

One thing so far: a 32-byte value moved with the *aligned* instruction (vmovdqa, vmovaps, vmovapd on
a ymm register) in the server's own code. On Win64 the stack is aligned to 16 bytes and GCC moves
such values to it as if it were 32 (PR target/54412): an access violation whenever the stack stands
at 16 mod 32. CMakeLists.txt has the assembler write every such move unaligned
(-Wa,-muse-unaligned-vector-move, when compiling and when linking - LTO makes the code at the link);
this is what notices if that flag stops reaching the assembler. Functions that are not C++ are left
alone: OpenSSL's and libdeflate's assembly aligns its own stack.

Exits with 1 if one is found. A cross build is checked by this before its executables are handed on.
"""
from __future__ import annotations

import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ALIGNED = re.compile(r"\bvmov(dqa|aps|apd)(32|64)?\s.*%ymm")
FUNCTION = re.compile(r"^[0-9a-f]+ <(.+)>:$")


def objdump() -> str:
    for name in ("x86_64-w64-mingw32-objdump", "objdump"):
        found = shutil.which(name) or shutil.which(name, path=str(ROOT / ".cache" / "cross" / "toolchain" / "usr" / "bin"))
        if found:
            return found
    raise SystemExit("no objdump (binutils of the cross-compiler, or the system's)")


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    bad = 0
    for exe in sys.argv[1:]:
        text = subprocess.run([objdump(), "-d", "--no-show-raw-insn", exe], capture_output=True, text=True, check=True).stdout
        function, found = "", {}
        for line in text.splitlines():
            if m := FUNCTION.match(line):
                function = m[1]
            elif function.startswith("_Z") and ALIGNED.search(line):   # (a C++ name: ours, or the standard library's)
                found[function] = found.get(function, 0) + 1
        if found:
            bad = 1
            print(f"{exe}: {sum(found.values())} aligned 32-byte moves in {len(found)} C++ functions (PR target/54412), e.g.")
            for name in sorted(found, key=found.get, reverse=True)[:5]:
                print(f"    {found[name]:4}  {name}")
        else:
            print(f"{exe}: no aligned 32-byte moves in C++ code")
    return bad


if __name__ == "__main__":
    sys.exit(main())
