#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Do a vanilla server and ours make the same land - as far as two vanilla servers do?

    tools/vanilla/same_land.py make OUT.pickle --exe build/release/elaine [--pack ARCHIVE] [--place 7000:1000]
    tools/vanilla/same_land.py diff OUT.pickle

What a chunk's features find hangs on which of its neighbours had theirs before it, and that order is a server's own (feature_probe.py): two vanilla
servers on one seed do not make the same world either. So `make` has the same 980 chunks (generation_speed.py's block of players) made by several vanilla
servers, each asked for them in another order (WORLDS), and by ours, and keeps what the clients were sent. `diff` says of each pair which heightmaps, blocks and
biomes differ, where in the chunk and in what; of every block how many each world has in all; and how each world fares against what the others of vanilla's agree on.
Ours is as good as another vanilla's when it fares as those do. (That each feature is vanilla's to the block, in vanilla's own order, is feature_probe.py's to say.)
"""
from __future__ import annotations

import argparse
import itertools
import pickle
import random
import shutil
import signal
import sys
import tempfile
import time
from collections import Counter
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generation_speed as speed  # noqa: E402
import mcproto as mc  # noqa: E402
from terrain_probe import States  # noqa: E402

MAPS = {1: "WORLD_SURFACE", 4: "MOTION_BLOCKING", 5: "MOTION_BLOCKING_NO_LEAVES"}      # Heightmap.Types' ids


def by_rows(side: speed.Side, corner: tuple[int, int]) -> None:
    """The block's chunks, one row after another: /forceload, which waits for each chunk before it asks for the next (ServerLevel.setChunkForced)."""
    seen = speed.seen_from(corner)
    x0, x1 = min(x for x, _ in seen), max(x for x, _ in seen)
    for z, x in itertools.product(range(min(z for _, z in seen), max(z for _, z in seen) + 1), range(x0, x1 + 1, 7)):
        said = side.server.log_path.read_text(errors="replace").count("to be force loaded")
        side.server.type(f"forceload add {x * 16} {z * 16} {min(x + 6, x1) * 16} {z * 16}")  # (seven chunks a tick: a tick of a minute is the watchdog's)
        end = time.time() + 120
        while side.server.log_path.read_text(errors="replace").count("to be force loaded") == said:
            if time.time() > end or side.server.proc.poll() is not None:
                raise SystemExit(f"row {z} was not made in two minutes")
            time.sleep(0.05)


# How each world is made: in which order its server is asked for the chunks.
WORLDS = {
    "vanilla": lambda side, corner: None,
    "shuffled": lambda side, corner: random.Random(1).shuffle(side.crowd.bots),         # vanilla, each player at another's place
    "aside": lambda side, corner: side.round((corner[0] + 3, corner[1] + 3), True),     # vanilla, the players three chunks aside at first: other chunks are the middle of a view
    "rows": by_rows,                                                                    # vanilla, one chunk after another
    "ours": lambda side, corner: None,
}


def make(args) -> None:
    corner = tuple(int(v) for v in args.place.split(":"))
    work = Path(tempfile.mkdtemp(prefix="same-land-"))
    file = Path(args.out)
    side = None
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("stopped"))
    try:
        packs = []
        for i, pack in enumerate(args.pack):
            packs.append(work / f"given-{i}.zip")
            shutil.copy2(pack, packs[-1])
        for what in args.worlds.split(","):     # (one server at a time: a JVM is memory)
            at = work / what
            at.mkdir()
            side = speed.start_ours(args.exe, 0, args.seed, args.pack, at) if what == "ours" else speed.start_vanilla(args.seed, packs, at, "2g")
            side.come()
            WORLDS[what](side, corner)
            side.crowd.whole = {}
            side.round(corner, False)
            want = speed.seen_from(corner)
            made = {at: side.crowd.whole[at] for at in want}
            side.crowd.whole = None
            side.end()
            print(f"{what}: of {len(want)} chunks seen {side.rounds[-1]['seen_made']} are whole on the disk, of {side.rounds[-1]['made']} in all", flush=True)
            if side.what == "vanilla":
                shutil.rmtree(side.world, ignore_errors=True)
            file.write_bytes(pickle.dumps((pickle.loads(file.read_bytes()) if file.exists() else {}) | {what: made}))    # (added to those that are there)
    finally:
        if side:
            if side.server.proc.poll() is None:
                side.server.proc.kill()
                side.server.proc.wait()
            if side.what == "vanilla":
                shutil.rmtree(side.world, ignore_errors=True)
        shutil.rmtree(work, ignore_errors=True)


def paletted(r: mc.Reader, count: int, direct_from: int) -> np.ndarray:
    bits = r.u8()
    if bits == 0:
        return np.full(count, r.varint(), np.int32)
    palette = np.array([r.varint() for _ in range(r.varint())], np.int32) if bits < direct_from else None
    per = 64 // bits
    longs = np.frombuffer(r.take(8 * ((count + per - 1) // per)), ">u8")
    values = ((longs[:, None] >> (np.arange(per, dtype=np.uint64) * np.uint64(bits))) & np.uint64((1 << bits) - 1)).reshape(-1)[:count].astype(np.int64)
    return palette[values] if palette is not None else values.astype(np.int32)


def read(raw: bytes) -> tuple[dict, np.ndarray, np.ndarray]:
    """The heightmaps, the states [y, z, x] and the biomes of a chunk."""
    r = mc.Reader(raw)
    r.take(8)
    maps = {}
    for _ in range(r.varint()):
        kind = r.varint()
        maps[kind] = tuple(r.long_array())
    data = mc.Reader(r.byte_array())
    blocks, biomes = [], []
    while data.i < len(data.d):
        data.take(4)
        blocks.append(paletted(data, 4096, 9))
        biomes.append(paletted(data, 4096, 9))
    return maps, np.concatenate(blocks).reshape(-1, 16, 16), np.concatenate(biomes)


def heights(longs: tuple, sections: int) -> np.ndarray:
    bits = (sections * 16).bit_length()
    per = 64 // bits
    return np.array([longs[i // per] >> i % per * bits & (1 << bits) - 1 for i in range(256)])


def diff(args) -> None:
    states = {}
    for (name, _), i in States().ids.items():
        states[i] = name.removeprefix("minecraft:")
    names = sorted(set(states.values()))
    number = {name: i for i, name in enumerate(names)}
    of_state = np.zeros(max(states) + 1, np.int32)
    for i, name in states.items():
        of_state[i] = number[name]
    given = pickle.loads(Path(args.out).read_bytes())
    given = {what: given[what] for what in WORLDS if what in given}      # (ours the last)
    got = {what: {at: read(raw) for at, raw in chunks.items()} for what, chunks in given.items()}
    whats = list(got)
    places = sorted(got[whats[0]])
    edge = np.minimum(np.minimum(np.arange(16), 15 - np.arange(16))[None, :], np.minimum(np.arange(16), 15 - np.arange(16))[:, None])
    for a, b in itertools.combinations(range(len(whats)), 2):
        A, B = got[whats[a]], got[whats[b]]
        print(f"\n== {whats[a]} / {whats[b]}, {len(places)} chunks")
        for kind, name in MAPS.items():
            same = [at for at in places if A[at][0].get(kind) == B[at][0].get(kind)]
            columns, by = Counter(), Counter()
            for at in places:
                if A[at][0][kind] == B[at][0][kind]:
                    continue
                d = np.abs(heights(A[at][0][kind], len(A[at][1]) // 16) - heights(B[at][0][kind], len(B[at][1]) // 16))
                columns[int((d > 0).sum())] += 1
                by.update(int(v) for v in d[d > 0])
            few = sum(n for c, n in columns.items() if c <= 8)
            print(f"  {name}: same in {len(same)}; of the others {few} differ in 8 columns or fewer, the most is {max(columns, default=0)}; "
                  f"columns {sum(c * n for c, n in columns.items())}, by one block {by[1]}, by 2 - 5 {sum(n for v, n in by.items() if 2 <= v <= 5)}, by more {sum(n for v, n in by.items() if v > 5)}")
        # (A biome's number is its place in the registry that its own server sent: the same land is a number for a number.)
        met = {(x, y) for at in places for x, y in np.unique(np.stack([A[at][2], B[at][2]], 1), axis=0).tolist()}
        alike = len({x for x, _ in met}) == len(met) == len({y for _, y in met})
        print(f"  biomes: {'the same everywhere' if alike else 'NOT the same'} ({len(met)} pairs of numbers)")
        rings, pairs, chunks, blocks = Counter(), Counter(), 0, []
        for at in places:
            d = A[at][1] != B[at][1]
            n = int(d.sum())
            blocks.append(n)
            if not n:
                continue
            chunks += 1
            ring = np.broadcast_to(edge, d.shape)[d]
            rings.update(ring.tolist())
            na, nb = of_state[A[at][1][d]], of_state[B[at][1][d]]
            pairs.update(zip(na.tolist(), nb.tolist()))
        print(f"  blocks: {len(places) - chunks} chunks the same; {sum(blocks)} blocks differ, median a chunk {int(np.median(blocks))}, most {max(blocks)}")
        total = sum(rings.values()) or 1
        print("  how far from the chunk's edge (0 = at it), share of what differs / share of all columns: " +
              ", ".join(f"{k}: {100 * rings[k] / total:.0f}/{100 * (edge == k).sum() / 256:.0f}" for k in range(8)))
        print("  " + "; ".join(f"{names[x]} -> {names[y]} {n}" for (x, y), n in pairs.most_common(args.top)))
    totals = {}
    for what in whats:
        count = np.zeros(len(names), np.int64)
        for at in places:
            count += np.bincount(of_state[got[what][at][1].reshape(-1)], minlength=len(names))
        totals[what] = count
    theirs, o = np.array([totals[w] for w in whats if w != "ours"]), totals["ours"]
    low, high = theirs.min(0), theirs.max(0)
    print(f"\n== how many of each block there are in all: {', '.join(whats)} (those furthest outside of vanilla's worlds first)")
    far = np.maximum(np.maximum(low - o, o - high), 0) / np.sqrt(np.maximum(theirs.mean(0), 1))
    for i in np.argsort(-far)[:args.top]:
        if far[i] > 0:
            print(f"  {names[i]:32}" + "".join(f" {totals[w][i]:9}" for w in whats))
    for group in ("_leaves", "_log", "_ore", "mushroom"):
        print(f"  *{group:31}" + "".join(f" {sum(int(totals[w][i]) for i, n in enumerate(names) if n.endswith(group)):9}" for w in whats))
    never = [names[i] for i in range(len(names)) if (low[i] > 0 and o[i] == 0) or (high[i] == 0 and o[i] > 0)]
    print(f"  in all of vanilla's and not in ours, or in ours alone: {', '.join(never) or 'none'}")
    # Each world against what all the others of vanilla's agree on: what is so whatever the order was. The same is asked of each of vanilla's own.
    print("\n== where all of vanilla's worlds agree but the one that is asked: in how many blocks (and chunks) that one is otherwise")
    for asked in whats:
        others = [w for w in whats if w not in (asked, "ours")]
        if len(others) < 2:
            continue
        agree, wrong_in, pairs = 0, [], Counter()
        for at in places:
            first = got[others[0]][at][1]
            same = np.logical_and.reduce([got[w][at][1] == first for w in others[1:]])
            wrong = same & (got[asked][at][1] != first)
            agree += int(same.sum())
            wrong_in.append((int(wrong.sum()), at))
            pairs.update(zip(of_state[first[wrong]].tolist(), of_state[got[asked][at][1][wrong]].tolist()))
        print(f"  {asked}, against {len(others)}: {sum(n for n, _ in wrong_in)} of {agree} blocks, in {sum(1 for n, _ in wrong_in if n)} chunks; the most: " +
              ", ".join(f"{at} {n}" for n, at in sorted(wrong_in, reverse=True)[:5]))
        print("    " + "; ".join(f"{names[x]} -> {names[y]} {n}" for (x, y), n in pairs.most_common(12)))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("what", choices=("make", "diff"))
    ap.add_argument("out")
    ap.add_argument("--exe")
    ap.add_argument("--worlds", default=",".join(WORLDS), help="which of them, and in which order they are made")
    ap.add_argument("--pack", action="append", default=[], type=Path)
    ap.add_argument("--place", default="7000:1000")
    ap.add_argument("--seed", type=int, default=speed.SEED)
    ap.add_argument("--top", type=int, default=25)
    args = ap.parse_args()
    if args.what == "make" and not args.exe and "ours" in args.worlds:
        ap.error("--exe: which server of ours")
    (make if args.what == "make" else diff)(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
