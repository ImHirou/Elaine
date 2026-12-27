#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a server costs that nobody is on: memory, threads and the processor's time, with all three dimensions and with fewer.

    tools/idle_cost.py build/release/elaine [--seconds 60] [--players 24] [--terrain] [--workers 0] [--asleep] [--dimensions 3,5,16]

Each row is a server of its own over a new world, looked at when it has been up for ten seconds and again after --seconds more:

    dimensions     which it runs (dimensions.nether, dimensions.end)
    MB, own MB     what of it is in memory, and of that what is no file's: its own, whoever else runs the same program
    threads
    ms a minute    what all its threads together ran on a processor, a minute
    wakeups        how often one of them was woken, a second

A server ticks all the while (pause-when-empty-seconds=0); with --asleep it is let stand after a second, and is looked at once it
does. With --dimensions the rows are of so many each: the three, and flat ones of a data pack behind them. Linux only: the numbers are /proc's. A machine that does nothing else says the same twice to about a twentieth."""
import argparse
import glob
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

ROWS = (("all three", {}), ("no nether", {"dimensions.nether": "false"}), ("no end", {"dimensions.end": "false"}),
        ("the overworld alone", {"dimensions.nether": "false", "dimensions.end": "false"}))


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def status(pid: int) -> dict:
    out = {}
    with open(f"/proc/{pid}/status") as f:
        for line in f:
            key, _, value = line.partition(":")
            out[key] = value.split()[0] if value.split() else ""
    return out


def ran(pid: int) -> tuple:
    """Nanoseconds on a processor, and how often a thread went to sleep by itself: of all its threads."""
    ns = sleeps = 0
    for task in glob.glob(f"/proc/{pid}/task/*"):
        with open(f"{task}/schedstat") as f:
            ns += int(f.read().split()[0])
        with open(f"{task}/status") as f:
            sleeps += next(int(line.split()[1]) for line in f if line.startswith("voluntary_ctxt_switches"))
    return ns, sleeps


def more_dimensions(world: str, count: int) -> None:
    """A pack that brings them, each of four layers of stone."""
    root = f"{world}/datapacks/more"
    os.makedirs(f"{root}/data/more/dimension")
    with open(f"{root}/pack.mcmeta", "w") as f:
        json.dump({"pack": {"description": "more", "min_format": 121, "max_format": 121}}, f)
    for i in range(count):
        with open(f"{root}/data/more/dimension/d{i:02}.json", "w") as f:
            json.dump({"type": "minecraft:overworld", "generator": {"type": "minecraft:flat", "settings": {
                "layers": [{"height": 4, "block": "minecraft:stone"}], "biome": "minecraft:plains", "structure_overrides": []}}}, f)


def look(exe: str, options: dict, args, more: int = 0) -> tuple:
    home = tempfile.mkdtemp(prefix="idle-")
    if more:
        more_dimensions(f"{home}/world", more)
    keys = {"config": f"{home}/server.properties", "ops-file": f"{home}/ops.json", "level-name": f"{home}/world",
            "level-type": "minecraft:normal" if args.terrain else "minecraft:flat", "level-seed": 1,
            "generate-nether-and-end": "true" if args.terrain else "false", "server-ip": "127.0.0.1", "server-port": free_port(),
            "online-mode": "false", "max-players": args.players, "worker-threads": args.workers,
            "profile-server": "http://127.0.0.1:9", "pause-when-empty-seconds": 1 if args.asleep else 0, **options}
    log = open(f"{home}/log", "w+")
    server = subprocess.Popen([exe] + [f"--{k}={v}" for k, v in keys.items()], stdin=subprocess.PIPE, stdout=log, stderr=log)
    try:
        time.sleep(10 if not args.terrain else 20)
        if server.poll() is not None:
            log.seek(0)
            sys.exit(f"the server ended: {log.read()}")
        before, t0 = ran(server.pid), time.monotonic()
        time.sleep(args.seconds)
        after, took = ran(server.pid), time.monotonic() - t0
        s = status(server.pid)
    finally:
        server.send_signal(signal.SIGTERM)
        code = server.wait(timeout=60)
        shutil.rmtree(home, ignore_errors=True)
    if code != 0:
        sys.exit(f"the server left with {code}")
    return (int(s["VmRSS"]) / 1024, int(s["RssAnon"]) / 1024, int(s["Threads"]), (after[0] - before[0]) / 1e6 * 60 / took,
            (after[1] - before[1]) / took)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("exe")
    p.add_argument("--seconds", type=float, default=60, help="how long each is looked at")
    p.add_argument("--players", type=int, default=24, help="max-players")
    p.add_argument("--workers", type=int, default=0, help="worker-threads (0: the server's own choice)")
    p.add_argument("--terrain", action="store_true", help="worlds of terrain in place of flat ones over nothing")
    p.add_argument("--asleep", action="store_true", help="servers that stand, as they do when nobody has been on for a while")
    p.add_argument("--dimensions", default="", metavar="N,N", help="so many dimensions each, three at the least: those of a data pack beside them")
    args = p.parse_args()
    exe = os.path.abspath(args.exe)
    print(f"{'dimensions':<20} {'MB':>7} {'own MB':>7} {'threads':>8} {'ms a minute':>12} {'wakeups a second':>17}")
    rows = [(f"{n}", {}, int(n) - 3) for n in args.dimensions.split(",")] if args.dimensions else [(*row, 0) for row in ROWS]
    for name, options, more in rows:
        mb, own, threads, ms, wakes = look(exe, options, args, more)
        print(f"{name:<20} {mb:7.1f} {own:7.1f} {threads:8d} {ms:12.1f} {wakes:17.1f}", flush=True)


if __name__ == "__main__":
    main()
