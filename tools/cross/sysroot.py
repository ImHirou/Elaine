#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The libraries a Windows build links, for a cross-compiler on Linux.

    tools/cross/sysroot.py            # .cache/cross/sysroot/ucrt64/{include,lib}
    cmake --preset windows-cross && cmake --build --preset windows-cross

They are MSYS2's own packages - the ones `install.ps1` installs with pacman on Windows - taken
from repo.msys2.org, each checked against the sha256 the repository's database gives for it, and
unpacked beside each other. Nothing of them is run here: a cross build compiles and links, and what
it makes is run on Windows (docs/conventions/platforms.md).

The compiler itself is the distribution's (Arch: mingw-w64-gcc; Debian: g++-mingw-w64-x86-64-posix).
Its C runtime decides the repository: UCRT, which MSYS2's UCRT64 packages are built for.
"""
import argparse
import hashlib
import io
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REPO = "https://repo.msys2.org/mingw/ucrt64/"
PREFIX = "mingw-w64-ucrt-x86_64-"
# What CMakeLists.txt asks for on Windows. (No liburing and no libcurl there.)
PACKAGES = ["libdeflate", "yyjson", "openssl", "gtest"]


def fetch(url: str) -> bytes:
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "mc-sysroot"}), timeout=120) as r:
        return r.read()


def unpack(archive: bytes, into: Path | None = None) -> dict[str, bytes]:
    """A .tar.zst (or .gz): written under `into`, or returned by name. bsdtar reads every kind; Python's
    tarfile reads zstd from 3.14."""
    if shutil.which("bsdtar"):
        if into is not None:
            subprocess.run(["bsdtar", "-xf", "-", "-C", str(into), "--exclude", ".*"], input=archive, check=True)
            return {}
        names = subprocess.run(["bsdtar", "-tf", "-"], input=archive, check=True, capture_output=True).stdout.decode().split("\n")
        out = {}
        for name in names:
            if name.endswith("/desc"):
                out[name] = subprocess.run(["bsdtar", "-xOf", "-", name], input=archive, check=True, capture_output=True).stdout
        return out
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        if into is not None:
            tar.extractall(into, members=[m for m in tar.getmembers() if not m.name.startswith(".")], filter="data")
            return {}
        return {m.name: tar.extractfile(m).read() for m in tar.getmembers() if m.name.endswith("/desc")}


def fields(desc: bytes) -> dict[str, list[str]]:
    out: dict[str, list[str]] = {}
    key = None
    for line in desc.decode().split("\n"):
        if line.startswith("%") and line.endswith("%"):
            key = line.strip("%")
            out[key] = []
        elif line and key:
            out[key].append(line)
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dest", type=Path, default=ROOT / ".cache" / "cross" / "sysroot")
    args = ap.parse_args()

    print(f"reading {REPO}ucrt64.db")
    wanted = {PREFIX + p for p in PACKAGES}
    found = {}
    # One bsdtar a description would be a thousand of them: the database is read as a whole.
    db = fetch(REPO + "ucrt64.db")
    if shutil.which("bsdtar"):
        text = subprocess.run(["bsdtar", "-xOf", "-", "*/desc"], input=db, check=True, capture_output=True).stdout
        descs = [b"%FILENAME%" + part for part in text.split(b"%FILENAME%")[1:]]
    else:
        descs = list(unpack(db).values())
    for desc in descs:
        f = fields(desc)
        if f.get("NAME", [""])[0] in wanted:
            found[f["NAME"][0]] = f
    missing = wanted - set(found)
    if missing:
        print(f"not in the repository: {', '.join(sorted(missing))}", file=sys.stderr)
        return 1

    args.dest.mkdir(parents=True, exist_ok=True)
    for name in sorted(found):
        f = found[name]
        file, sha = f["FILENAME"][0], f["SHA256SUM"][0]
        stamp = args.dest / f".{name}"
        if stamp.exists() and stamp.read_text() == sha:
            print(f"{name} {f['VERSION'][0]}: there")
            continue
        blob = fetch(REPO + file)
        if hashlib.sha256(blob).hexdigest() != sha:
            print(f"{file}: sha256 is not what the repository's database says", file=sys.stderr)
            return 1
        unpack(blob, args.dest)
        stamp.write_text(sha)
        print(f"{name} {f['VERSION'][0]}: {len(blob) >> 10} KiB")
    print(f"{args.dest / 'ucrt64'}: ready")
    return 0


if __name__ == "__main__":
    sys.exit(main())
