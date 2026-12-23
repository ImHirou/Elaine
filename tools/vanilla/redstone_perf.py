#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a tick of redstone costs: the same contraptions on the vanilla server and on ours, timed by `/tick sprint`.

    tools/vanilla/redstone_perf.py vanilla out.json [--rows 230]          # the vanilla server (.cache/vanilla-server)
    tools/vanilla/redstone_perf.py ours build/release/elaine out.json     # ours (--perf DIR: sampled by `perf` meanwhile)
    tools/vanilla/redstone_perf.py table vanilla.json ours.json           # the two, side by side (markdown)

A case is built by the console's commands - the same lines on both servers - in the three chunks by three around a
bot that stands there (it is what keeps the chunks ticking, on both; and it is told every block that changes, which
is part of what a tick costs, on both). Then `/tick sprint` runs ticks back to back and says how many a second it
made: a case's cost is a thousand over that, less the same of the empty world. The bot counts the blocks it was
told have changed while the case ran: a contraption that does not do the same on both servers shows there.

The cases run by themselves once they are built: clocks of two observers that look at each other, which turn every
two ticks.

  clocks    the observer pairs alone - what the other cases' rows are driven by
  dust      a row: a pair, and fifteen pieces of dust behind each of its observers - on and off every two ticks,
            and going off is where vanilla's dust asks most (each piece steps down by what its neighbour still shows)
  pistons   a row: a pair, a sticky piston behind each observer and a stone before the piston
  hoppers   pairs of hoppers that point at each other and pass a stack of 64 back and forth
  idle      4096 empty hoppers in a block of 16 x 16 x 16: nothing to take, nothing to give, asked every tick

The vanilla server runs in a world of this script's own (`redstone-perf`, made anew and removed), on localhost, and
only where its EULA has been accepted: this script looks, and never writes (AGENTS.md).
"""
from __future__ import annotations

import argparse
import json
import queue
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()
import mcproto as mc  # noqa: E402
from entity_probe import Bot  # noqa: E402
from mcproto import varint  # noqa: E402
from world_probe import PORT, SERVER_DIR, Vanilla  # noqa: E402

WORLD = "redstone-perf"
X0, Z0 = 160, 160           # the corner of the three chunks by three the cases are built in
Y0 = -56                    # the lowest layer (the ground of a flat world is at -61)
ROWS_A_LAYER = 23           # a row every second block of z
SPRINT = re.compile(r"Sprint completed with (\d+) ticks per second")


class Counter(Bot):
    """The bot: stands there, answers, and counts the blocks it is told have changed."""

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.changes = 0
        self.alive = True

    def run(self) -> None:
        c = self.c
        while self.alive:
            c.sock.settimeout(0.05)
            try:
                got, r = c.recv_any()
            except (socket.timeout, TimeoutError):
                continue
            except Exception:
                return
            data = r.d[r.i:]
            if got == "player_position":
                tid = r.varint()
                x, y, z = r.f64(), r.f64(), r.f64()
                r.take(24)
                yaw, pitch = r.f32(), r.f32()
                c.send("accept_teleportation", varint(tid) + struct.pack(">dddff", x, y, z, yaw, pitch))
            elif got == "keep_alive":
                c.send("keep_alive", data)
            elif got == "chunk_batch_finished":
                c.send("chunk_batch_received", struct.pack(">f", 20.0))
            elif got == "block_update":
                self.changes += 1
            elif got == "section_blocks_update":
                self.changes += len(mc.parse_section_blocks_update(r))


class Ours:
    """Our server, with what the vanilla one's wrapper has: cmd, lines, stop."""

    def __init__(self, exe: str, log_path: Path):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.tmp = Path(tempfile.mkdtemp(prefix="redstone-perf-"))
        self.log = open(log_path, "w")
        self.proc = subprocess.Popen([exe, "--server-ip=127.0.0.1", f"--server-port={self.port}", "--online-mode=false", "--white-list=false", "--view-distance=2",
                                      "--simulation-distance=2", "--config=/nonexistent", "--level-name=", "--level-type=minecraft:flat",
                                      f"--ops-file={self.tmp / 'ops.json'}"],
                                     text=True, bufsize=1, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.lines: queue.Queue[str] = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        for line in self.proc.stdout:
            self.log.write(line)
            self.lines.put(line.rstrip("\n"))
        self.lines.put("<<EOF>>")

    def cmd(self, *lines: str) -> None:
        self.proc.stdin.write("".join(line + "\n" for line in lines))
        self.proc.stdin.flush()

    def stop(self) -> None:
        plat.ask_stop(self.proc)
        self.proc.wait(timeout=30)
        self.log.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


def wait(server, rx: re.Pattern, timeout: float) -> re.Match:
    end = time.time() + timeout
    last: list[str] = []
    while True:
        try:
            line = server.lines.get(timeout=max(0.01, end - time.time()))
        except queue.Empty:
            raise SystemExit(f"the server did not say /{rx.pattern}/ within {timeout} s; last lines: {last[-5:]}")
        if line == "<<EOF>>":
            raise SystemExit(f"the server stopped while waiting for /{rx.pattern}/; last lines: {last[-8:]}")
        last.append(line)
        m = rx.search(line)
        if m:
            return m


# ----------------------------------------------------------------------------- the cases

def _rows(rows: int):
    """(y, z) of each row: a layer of stone every third block of height, the rows on it two blocks apart."""
    for i in range(rows):
        yield Y0 + 3 * (i // ROWS_A_LAYER), Z0 + 1 + 2 * (i % ROWS_A_LAYER)


def _floors(rows: int) -> list[str]:
    layers = (rows + ROWS_A_LAYER - 1) // ROWS_A_LAYER
    return [f"fill {X0} {Y0 + 3 * k - 1} {Z0} {X0 + 47} {Y0 + 3 * k - 1} {Z0 + 47} minecraft:stone" for k in range(layers)]


def _pair(y: int, z: int) -> list[str]:
    """Two observers that look at each other: the second one's coming is what the first one sees first."""
    return [f"setblock {X0 + 23} {y} {z} minecraft:observer[facing=east]", f"setblock {X0 + 24} {y} {z} minecraft:observer[facing=west]"]


def clocks(rows: int) -> tuple[list[str], dict]:
    lines = _floors(rows)
    for y, z in _rows(rows):
        lines += _pair(y, z)
    return lines, {"observers": 2 * rows}


def dust(rows: int) -> tuple[list[str], dict]:
    lines = _floors(rows)
    for y, z in _rows(rows):
        lines += [f"fill {X0 + 8} {y} {z} {X0 + 22} {y} {z} minecraft:redstone_wire",
                  f"fill {X0 + 25} {y} {z} {X0 + 39} {y} {z} minecraft:redstone_wire"]
        lines += _pair(y, z)
    return lines, {"observers": 2 * rows, "dust": 30 * rows}


def pistons(rows: int) -> tuple[list[str], dict]:
    lines = _floors(rows)
    for y, z in _rows(rows):
        lines += [f"setblock {X0 + 21} {y} {z} minecraft:stone", f"setblock {X0 + 22} {y} {z} minecraft:sticky_piston[facing=west]",
                  f"setblock {X0 + 26} {y} {z} minecraft:stone", f"setblock {X0 + 25} {y} {z} minecraft:sticky_piston[facing=east]"]
        lines += _pair(y, z)
    return lines, {"observers": 2 * rows, "pistons": 2 * rows}


def hoppers(rows: int) -> tuple[list[str], dict]:
    lines = _floors(rows)
    pairs = 0
    for y, z in _rows(rows):
        for k in range(4):
            x = X0 + 8 + 8 * k
            lines += [f"setblock {x + 1} {y} {z} minecraft:hopper[facing=west]",
                      f'setblock {x} {y} {z} minecraft:hopper[facing=east]{{Items:[{{Slot:0b,id:"minecraft:stone",count:64}}]}}']
            pairs += 1
    return lines, {"hoppers": 2 * pairs}


def idle(rows: int) -> tuple[list[str], dict]:
    return [f"fill {X0 + 16} {Y0} {Z0 + 16} {X0 + 31} {Y0 + 15} {Z0 + 31} minecraft:hopper"], {"hoppers": 4096}


CASES = [("clocks", clocks), ("dust", dust), ("pistons", pistons), ("hoppers", hoppers), ("idle", idle)]


def clear(rows: int) -> list[str]:
    top = max(Y0 + 3 * ((rows + ROWS_A_LAYER - 1) // ROWS_A_LAYER), Y0 + 16)
    lines = [f"fill {X0} {y} {Z0} {X0 + 47} {min(y + 7, top)} {Z0 + 47} minecraft:air" for y in range(Y0 - 1, top + 1, 8)]
    return lines + ["kill @e[type=minecraft:item]"]


# ----------------------------------------------------------------------------- the run

def measure(server, port: int, rows: int, ticks: int, only: set | None, profile=None) -> dict:
    """`profile(case)`: starts whatever samples the server while the case is timed, and returns its process."""
    bot = Counter(port, "RedPerf")
    results: dict = {"rows": rows, "ticks": ticks, "version": mc.META["version"], "cases": {}}

    def sprint(n: int) -> float:
        server.cmd(f"tick sprint {n}")
        tps = int(wait(server, SPRINT, 900).group(1))
        return 1000.0 / max(tps, 1)

    try:
        bot.join()
        threading.Thread(target=bot.run, daemon=True).start()
        bot.c.send("player_loaded")
        server.cmd(f"tp RedPerf {X0 + 24}.5 -60 {Z0 + 24}.5")
        time.sleep(3.0)             # (its chunks come)
        sprint(400)                 # (a JIT has seen a tick)
        nothing = min(sprint(1000), sprint(1000))
        results["idle_ms_per_tick"] = nothing
        print(f"nothing: {nothing:.4f} ms per tick")
        for name, build in CASES:
            if only and name not in only:
                continue
            lines, units = build(rows)
            for at in range(0, len(lines), 400):
                server.cmd(*lines[at:at + 400])
                sprint(1)           # (the lines are run, a tick at a time, before the next are read)
            sprint(200)
            time.sleep(0.5)
            before = bot.changes
            sampler = profile(name) if profile else None
            took = [sprint(ticks), sprint(ticks)]
            if sampler:
                sampler.send_signal(2)      # (SIGINT: perf writes what it has)
                sampler.wait(timeout=60)
            time.sleep(1.5)         # (what the bot is still being told)
            changed = bot.changes - before
            for at in (clear(rows),):
                server.cmd(*at)
            sprint(40)
            ms = min(took)
            results["cases"][name] = {"ms_per_tick": ms, "over_idle_ms": ms - nothing, "runs": took, "units": units,
                                      "changes_per_tick": changed / (2 * ticks)}
            print(f"{name}: {ms:.4f} ms per tick ({ms - nothing:.4f} over nothing), {units}, "
                  f"{changed / (2 * ticks):.1f} blocks changed a tick")
        results["idle_after_ms_per_tick"] = sprint(1000)
    finally:
        bot.alive = False
    return results


def run_vanilla(out: str, rows: int, ticks: int, only: set | None) -> None:
    world = SERVER_DIR / WORLD
    if world.exists():
        if not (world / "level.dat").exists():
            raise SystemExit(f"{world} is not a world: it is not this script's to remove")
        shutil.rmtree(world)
    v = Vanilla(WORLD, Path(out).with_suffix(".server.log"))
    try:
        wait(v, re.compile(r"Done \("), 180)
        v.cmd("gamerule minecraft:spawn_mobs false")
        wait(v, re.compile(r"Game rule \S*spawn_mobs is now set to"), 20)
        results = measure(v, PORT, rows, ticks, only)
    finally:
        v.stop()
        if (world / "level.dat").exists():
            shutil.rmtree(world, ignore_errors=True)
    Path(out).write_text(json.dumps(results, indent=1))
    print(f"wrote {out}")


def run_ours(exe: str, out: str, rows: int, ticks: int, only: set | None, perf_dir: str | None) -> None:
    s = Ours(exe, Path(out).with_suffix(".server.log"))

    def profile(case: str):
        # `perf report -i <dir>/<case>.data --comm tick --no-children --sort symbol`
        return subprocess.Popen(["perf", "record", "-F", "4000", "-p", str(s.proc.pid), "-o", str(Path(perf_dir) / f"{case}.data")],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    try:
        wait(s, re.compile(r"listening on"), 30)
        results = measure(s, s.port, rows, ticks, only, profile if perf_dir else None)
    finally:
        s.stop()
    Path(out).write_text(json.dumps(results, indent=1))
    print(f"wrote {out}")


def table(path_vanilla: str, path_ours: str) -> None:
    v, o = json.loads(Path(path_vanilla).read_text()), json.loads(Path(path_ours).read_text())
    print(f"| case | what runs | vanilla {v['version']}, ms a tick | ours, ms a tick | times |")
    print("|---|---|---|---|---|")
    print(f"| nothing | an empty flat world, one player | {v['idle_ms_per_tick']:.3f} | {o['idle_ms_per_tick']:.4f} | |")
    for name, _ in CASES:
        if name not in v["cases"] or name not in o["cases"]:
            continue
        a, b = v["cases"][name], o["cases"][name]
        units = ", ".join(f"{n} {what}" for what, n in a["units"].items())
        ratio = a["over_idle_ms"] / b["over_idle_ms"] if b["over_idle_ms"] > 0 else float("inf")
        print(f"| {name} | {units}; {a['changes_per_tick']:.0f} / {b['changes_per_tick']:.0f} blocks change a tick | "
              f"{a['over_idle_ms']:.3f} | {b['over_idle_ms']:.4f} | {ratio:.0f}x |")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("what", choices=["vanilla", "ours", "table"])
    ap.add_argument("args", nargs="+")
    ap.add_argument("--rows", type=int, default=230)
    ap.add_argument("--ticks", type=int, default=400)
    ap.add_argument("-k", action="append", help="only the cases named so")
    ap.add_argument("--perf", metavar="DIR", help="ours: `perf record` of the server while a case is timed, a file a case")
    a = ap.parse_args()
    only = set(a.k) if a.k else None
    if a.what == "vanilla":
        run_vanilla(a.args[0], a.rows, a.ticks, only)
    elif a.what == "ours":
        run_ours(a.args[0], a.args[1], a.rows, a.ticks, only, a.perf)
    else:
        table(a.args[0], a.args[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
