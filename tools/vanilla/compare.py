#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record probes on the vanilla server and on ours at the same time, and diff.

    tools/vanilla/compare.py command_probe component_probe     # both probes, whole
    tools/vanilla/compare.py command_probe -k give -k nbt      # only the parts named so
    tools/vanilla/compare.py component_probe -k potion -v      # -v: the diff in full
    tools/vanilla/compare.py container_probe --noise           # ...and each server against itself

The probes that record a scripted session (command_probe.py, component_probe.py, container_probe.py,
inventory_probe.py, entity_probe.py, swing_probe.py, records_probe.py) take a server that runs already, and its
console. This starts both servers at once, records each probe on both side by side, and stops
both at the end, whatever happened - and leaves the vanilla server of the next run starting behind
it (below). block_probe.py starts its two servers itself; it is run here
on both at once too, before the others (vanilla's port is the same). So is terrain_probe.py, whose
vanilla runs in a world of terrain and whose other side is no server but the generator.

A probe waits for no clock. It freezes the game of the server it records and lets it take the
ticks its script asks for, as fast as the server goes (tools/vanilla/pace.py: `/tick`, which both
servers have): a recording is the same script at the same ticks on either, and takes seconds.

  * The vanilla server is the reference of AGENTS.md: run from .cache/vanilla-server with the
    cached jar, on localhost, and only where its EULA has been accepted (by the person at the
    machine: this script looks, and never writes). It is stopped when the probes are done.
    It runs in a world of this script's own (`--world compare-probe-<stamp>`), made anew every
    time and removed when its server is gone: nothing an earlier recording built, dropped or blew
    up is in the way. An operator a recording that broke off left in its ops.json is taken out again.
  * A vanilla server is ten seconds in starting and four in stopping, and a part of a probe is
    recorded in six. So a run does not wait for its server to stop, and leaves the next run's
    behind: a server in a new world of its own, on a port of its own (`--port`: server.properties
    is not touched), that nobody has joined. The next run takes it as it stands. It is held by a
    process of this script (`--hold`), which stops it when nobody took it for twenty minutes or
    when the run that took it is gone, and removes its world. `--stop` stops what is left now;
    `--no-spare` leaves nothing behind.
  * Ours runs on a free port, in a world of its own that is removed afterwards.
  * `--pack DIR` (repeatable): both servers have that data pack - a folder with a pack.mcmeta, or a
    .zip - from their first start on: it lies in `datapacks/` of the world before there is one, and
    a new world switches on what it finds there. For what packs hold that is read once, ahead of the
    world (a `/reload` does not touch it: docs/conventions/data-packs.md). Such a run takes no server
    that stands ready and leaves none.
  * The bots get names made of the time, because vanilla keeps what a player it has seen held.
  * `-k word` is handed to the probes that know it (command_probe's and block_probe's sections,
    component_probe's cases, records_probe's parts): they record only the parts whose names hold one of the words.
  * `--keep dir` leaves the recordings and the servers' logs there.
  * `--noise`: all of it twice - servers and worlds as new the second time as the first, the
    bots of the same names - and the two recordings of each server are diffed as well. What
    differs between two runs of one server is the probe's noise - where a tracker's update
    interval or a random tick fell - and no difference between the servers.
  * `--tick-rate N`: how many times a second a server whose game stands still loops - reads
    packets, ticks its players, reads its console (default 200). That is how soon it answers, and
    most of what a recording takes; the game's own ticks are not waited for at all.

Exits with 1 if a probe's diff does.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(HERE))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import host  # noqa: E402
import mcproto as mc  # noqa: E402
SERVER_DIR = ROOT / ".cache" / "vanilla-server"
JAVA = host.java("/usr/lib/jvm/java-25-openjdk/bin/java")


def game_mode_options() -> list[str]:
    """What the reference server's properties say of game modes, for ours: the mode a newcomer is in
    and whether it is forced decide what /gamemode and /defaultgamemode do."""
    props = dict(line.split("=", 1) for line in (SERVER_DIR / "server.properties").read_text().splitlines()
                 if "=" in line and not line.startswith("#"))
    return [f"--{key}={props[key]}" for key in ("gamemode", "force-gamemode") if key in props]


def vanilla_port() -> int:
    """The port of the reference server (the probes that start it themselves use it; a session's
    server has one of its own), after checking that it may be run and is not exposed."""
    eula = SERVER_DIR / "eula.txt"
    if not eula.exists() or "eula=true" not in eula.read_text():
        raise SystemExit(f"{eula} is missing or not accepted: that is the user's to do (AGENTS.md)")
    props = dict(line.split("=", 1) for line in (SERVER_DIR / "server.properties").read_text().splitlines()
                 if "=" in line and not line.startswith("#"))
    if props.get("server-ip") != "127.0.0.1" or props.get("online-mode") != "false":
        raise SystemExit("server.properties must keep server-ip=127.0.0.1 and online-mode=false")
    return int(props["server-port"])


class Server:
    """A server whose stdin is a FIFO: the probes type on its console by writing to that path.
    (Where there are no FIFOs - host.RELAY - its stdin is a pipe of this process, and the path is
    the address of the relay that types on it.)"""

    def __init__(self, what: str, cmd: list[str], cwd: Path, ready: str, work: Path):
        self.what, self.ready = what, ready
        self.console = work / f"{what}.console"
        self.log_path = work / f"{what}.log"
        if host.RELAY:
            self.proc = subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.PIPE, stdout=open(self.log_path, "w"), stderr=subprocess.STDOUT)
            self.relay = host.ConsoleRelay(self.proc.stdin)
            self.console = self.relay.address
            return
        os.mkfifo(self.console)
        self.fd = os.open(self.console, os.O_RDWR)      # held open: a writer that leaves is no end of file
        self.proc = subprocess.Popen(cmd, cwd=cwd, stdin=self.fd, stdout=open(self.log_path, "w"), stderr=subprocess.STDOUT)

    def wait_ready(self, timeout: float) -> None:
        end = time.time() + timeout
        while self.ready not in self.log_path.read_text(errors="replace"):
            if self.proc.poll() is not None or time.time() > end:
                raise SystemExit(f"the {self.what} server did not start:\n" + self.log_path.read_text(errors="replace")[-2000:])
            time.sleep(0.1)

    def type(self, line: str) -> None:
        if host.RELAY:
            self.relay.write(line.encode() + b"\n")
            return
        os.write(self.fd, line.encode() + b"\n")

    def stop(self, gently: str | None) -> int | None:
        if self.proc.poll() is None:
            if gently:
                self.type(gently)
            elif host.RELAY:
                self.type("stop")               # (plat.ask_stop, through the relay that owns the pipe)
            else:
                self.proc.terminate()
            try:
                self.proc.wait(timeout=60)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        if host.RELAY:
            self.relay.close()
        else:
            os.close(self.fd)
        return self.proc.returncode


# ----------------------------------------------------------------------------- the vanilla server of a session
#
# One server a session, each in a world nobody has been in. What one process starts another uses:
# a server is held by a process that outlives the run that started it, and what is known of it lies
# in SPARE_DIR - <stamp>.json (pids, port, world), .console (the FIFO that is its stdin), .log, and
# .claim once a run has taken it (that run's pid; made with O_EXCL, so two runs at once take two).
# Where consoles are relays (host.RELAY) there is no .console: the relay's address is in the .json,
# as "console" - and a server is only taken by a run that reaches consoles the way it was started.
# On Windows a pid is given out again within seconds, so a process is named by its pid and when it
# was started ("born", "holder_born", and the second word of a .claim).

SPARE_DIR = SERVER_DIR / "compare-spare"
SPARE_IDLE = 20 * 60.0                          # seconds a server waits to be taken
PROBE_WORLD = "compare-probe"                   # vanilla's world for a session is PROBE_WORLD-<stamp>


def alive(pid: int, born: int | None = None) -> bool:
    return plat.alive(pid, born)


def pack_path(name: str) -> Path:
    """What `--pack` names: a data pack, by its folder or its archive."""
    path = Path(name).resolve()
    if not (path / "pack.mcmeta").is_file() and not (path.is_file() and path.suffix == ".zip"):
        raise argparse.ArgumentTypeError(f"{name} is no data pack: neither a folder with a pack.mcmeta nor a .zip")
    return path


def lay_packs(world: Path, packs: list[Path]) -> None:
    """The packs into the folder of a world that is not there yet."""
    for pack in packs:
        to = world / "datapacks" / pack.name
        if to.exists():
            raise SystemExit(f"two packs are called {pack.name}")
        to.parent.mkdir(parents=True, exist_ok=True)
        (shutil.copytree if pack.is_dir() else shutil.copy2)(pack, to)


def hold(stamp: str, port: int, packs: list[Path]) -> int:
    """A vanilla server from its start to its end, and what it leaves removed: the process behind `--hold`."""
    SPARE_DIR.mkdir(exist_ok=True)
    console, log, state, claim = (SPARE_DIR / f"{stamp}.{kind}" for kind in ("console", "log", "json", "claim"))
    world = SERVER_DIR / f"{PROBE_WORLD}-{stamp}"
    if world.exists() or state.exists():
        raise SystemExit(f"{world} or {state} is there already")
    lay_packs(world, packs)
    if not host.RELAY:
        os.mkfifo(console)
        fd = os.open(console, os.O_RDWR)        # held open: a writer that leaves is no end of file
    jar = ROOT / ".cache" / "mc" / mc.META["version"] / "server.jar"
    started = time.time()
    # A server that waits is memory: 0.7 GB and growing as the JVM starts by itself, 0.5 GB and no
    # more with a heap it cannot grow past and the collector that keeps nothing aside (2026-11-30).
    proc = subprocess.Popen([JAVA, *host.java_flags(), "-Xmx1G", "-XX:+UseSerialGC", "-jar", str(jar), "--nogui", "--world", world.name,
                             "--port", str(port)],
                            cwd=SERVER_DIR, stdin=subprocess.PIPE if host.RELAY else fd, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    about = {"stamp": stamp, "holder": os.getpid(), "pid": proc.pid, "port": port, "started": started,
             "packs": [str(pack) for pack in packs]}
    if host.RELAY:
        relay = host.ConsoleRelay(proc.stdin)
        about.update(console=relay.address, born=plat.born(proc.pid), holder_born=plat.born(os.getpid()))
    tmp = state.with_suffix(".tmp")
    tmp.write_text(json.dumps(about))
    tmp.replace(state)
    told = None
    try:
        while proc.poll() is None:
            time.sleep(0.5)
            if told is not None:
                if time.time() - told > 60:
                    proc.kill()
                continue
            try:
                taker = claim.read_text().split()
                taken_by, taker_born = int(taker[0]), (int(taker[1]) if len(taker) > 1 else None)
            except (OSError, ValueError, IndexError):   # (not taken; or taken this instant, the pid not written yet)
                taken_by = None
            if (not claim.exists() and time.time() - started > SPARE_IDLE) or (taken_by is not None and not alive(taken_by, taker_born)):
                unfreeze_and_stop = b"tick unfreeze\ntick rate 20\nstop\n"     # (frozen is how a probe that broke off leaves it)
                if host.RELAY:
                    relay.write(unfreeze_and_stop)
                else:
                    os.write(fd, unfreeze_and_stop)
                told = time.time()
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        if host.RELAY:
            relay.close()
        else:
            os.close(fd)
        shutil.rmtree(world, ignore_errors=True)
        for path in (console, log, state, claim, SPARE_DIR / f"{stamp}.holder"):
            if plat.WINDOWS and path.exists():
                plat.remove(path)               # (the server that has just ended lets go of its log a moment later)
            else:
                path.unlink(missing_ok=True)
    return 0


def held() -> list[dict]:
    """The servers that are held now, the oldest first. What a holder that was killed left is removed."""
    out = []
    for state in sorted(SPARE_DIR.glob("*.json")) if SPARE_DIR.is_dir() else []:
        try:
            it = json.loads(state.read_text())
        except (OSError, ValueError):
            continue
        if alive(it["holder"], it.get("holder_born")):
            out.append(it)
            continue
        if plat.WINDOWS:                        # (the pid and when it was started: this server and no other)
            plat.kill(it["pid"], it.get("born"))
        elif alive(it["pid"]):                  # (a pid may be another's by now: only what says it is this server)
            try:
                if f"{PROBE_WORLD}-{it['stamp']}".encode() in Path(f"/proc/{it['pid']}/cmdline").read_bytes():
                    os.kill(it["pid"], 15)
                    for _ in range(600):
                        if not alive(it["pid"]):
                            break
                        time.sleep(0.1)
            except OSError:
                pass
        shutil.rmtree(SERVER_DIR / f"{PROBE_WORLD}-{it['stamp']}", ignore_errors=True)
        for kind in ("console", "log", "json", "claim", "holder"):
            (SPARE_DIR / f"{it['stamp']}.{kind}").unlink(missing_ok=True)
    return sorted(out, key=lambda it: it["started"])


def start_held(packs: list[Path]) -> str:
    """Start a server and its holder, apart from this process. Returns its stamp."""
    stamp = format(time.time_ns() // 1000 % 36 ** 8, "x")
    with socket.socket() as free:
        free.bind(("127.0.0.1", 0))
        port = free.getsockname()[1]
    SPARE_DIR.mkdir(exist_ok=True)
    subprocess.Popen([sys.executable, str(Path(__file__).resolve()), "--hold", stamp, str(port),
                      *(f"--pack={pack}" for pack in packs)], **plat.detached(),
                     stdin=subprocess.DEVNULL, stdout=open(SPARE_DIR / f"{stamp}.holder", "w"), stderr=subprocess.STDOUT)
    return stamp


class Vanilla:
    """The vanilla server this run has taken: one that stood ready, or a new one - which one with packs always is."""

    def __init__(self, packs: list[Path]):
        taken = None
        for it in held():
            if ("console" in it) != host.RELAY:  # (started by a run that reaches consoles the other way)
                continue
            if packs or it.get("packs"):
                continue
            taken = self.take(it["stamp"])
            if taken:
                break
        self.waited = taken is not None         # (it was there before this run: said in the report of the start)
        while taken is None:
            stamp = start_held(packs)
            end = time.time() + 20
            while not (SPARE_DIR / f"{stamp}.json").exists():
                if time.time() > end:
                    raise SystemExit("the vanilla server's holder did not start:\n" + (SPARE_DIR / f"{stamp}.holder").read_text()[-2000:])
                time.sleep(0.05)
            taken = self.take(stamp)
        self.stamp, self.pid, self.port, self.born = taken["stamp"], taken["pid"], taken["port"], taken.get("born")
        self.console = SPARE_DIR / f"{self.stamp}.console"
        self.log_path = SPARE_DIR / f"{self.stamp}.log"
        if host.RELAY:
            self.console = taken["console"]
            self.writer = host.console_writer(self.console)
        else:
            self.fd = os.open(self.console, os.O_RDWR)

    @staticmethod
    def take(stamp: str) -> dict | None:
        try:
            fd = os.open(SPARE_DIR / f"{stamp}.claim", os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o644)
        except FileExistsError:
            return None
        os.write(fd, (f"{os.getpid()} {plat.born(os.getpid())}" if plat.WINDOWS else str(os.getpid())).encode())
        os.close(fd)
        try:
            return json.loads((SPARE_DIR / f"{stamp}.json").read_text())
        except (OSError, ValueError):           # (it ended between the look and the taking)
            return None

    def log(self) -> str:
        try:
            return self.log_path.read_text(errors="replace")
        except OSError:
            return ""

    def wait_ready(self, timeout: float) -> None:
        end = time.time() + timeout
        while "Done (" not in (log := self.log()):
            if not alive(self.pid, self.born) or time.time() > end:
                raise SystemExit("the vanilla server did not start:\n" + log[-2000:])
            time.sleep(0.1)

    def type(self, line: str) -> None:
        if host.RELAY:
            self.writer.write_line(line)
            return
        os.write(self.fd, line.encode() + b"\n")

    def release(self, work: Path) -> None:
        """Told to stop, and not waited for: its holder sees it out and removes its world."""
        (work / "vanilla.log").write_text(self.log())
        if alive(self.pid, self.born):
            self.type("tick unfreeze")          # (a probe leaves it so; this is for one that broke off)
            self.type("tick rate 20")
            self.type("stop")
        if host.RELAY:
            self.writer.close()
        else:
            os.close(self.fd)


def stop_held() -> int:
    """`--stop`: every server that is held and not in use is told to stop, and waited for."""
    waiting = []
    for it in held():
        if Vanilla.take(it["stamp"]):
            if "console" in it:                 # (a relay's address: host.RELAY, when it was started)
                writer = host.console_writer(it["console"])
                writer.write(b"stop\n")
                writer.close()
            else:
                fd = os.open(SPARE_DIR / f"{it['stamp']}.console", os.O_RDWR)
                os.write(fd, b"stop\n")
                os.close(fd)
            waiting.append(it)
        else:
            print(f"the server on port {it['port']} is in use (or stopping): left alone")
    end = time.time() + 90
    while any(alive(it["holder"], it.get("holder_born")) for it in waiting) and time.time() < end:
        time.sleep(0.1)
    left = [it for it in waiting if alive(it["holder"], it.get("holder_born"))]
    print(f"stopped {len(waiting) - len(left)} vanilla server(s)" + (f"; {len(left)} still stopping" if left else ""))
    return int(bool(left))


# Probes that start the two servers themselves - `vanilla <out> <names>`, `ours <exe> <out> <names>` - in
# worlds of their own and with rules of their own: run here both at once, before the shared servers are up
# (vanilla's port is the same).
SELF_STARTING = {"block_probe", "terrain_probe", "end_probe", "gone_probe"}
# ...and one whose second recording is made from the first: `vanilla <out> --ported=<exe>`, then
# `ours <exe> <out> <vanilla's recording>` - vanilla's world, and the order it was made in.
IN_TURN = {"feature_probe", "structure_probe"}


def report(probe: str, recordings: dict, work: Path, verbose: bool, took: float, kind: str = "") -> int:
    """The diff of a probe's two recordings: what differs, a little of how, and its last line."""
    diff = subprocess.run([sys.executable, str(HERE / f"{probe}.py"), "diff", str(recordings["vanilla"]), str(recordings["ours"])]
                          + (["-v"] if verbose else []), capture_output=True, text=True)
    lines = (diff.stdout + diff.stderr).splitlines()
    (work / f"{probe}{'.' + kind if kind else ''}.diff").write_text("\n".join(lines) + "\n")
    if not kind:
        print(f"==== {probe}: recorded on both in {took:.0f} s")
    if verbose:
        print("\n".join(lines))
    else:
        shown = 0
        for i, line in enumerate(lines):
            if "DIFFERENT" in line and shown < 40:
                print("\n".join(ln[:400] for ln in lines[i:i + 5]))
                shown += 1
        print(lines[-1] if lines else "(no output)")
    return int(diff.returncode != 0)


def recorded(probe: str, runs: dict, work: Path) -> bool:
    failed = [what for what, run in runs.items() if run.returncode != 0]
    for what in failed:
        print(f"{probe} on {what} FAILED:\n" + (work / f"{probe}.{what}.out").read_text()[-1500:])
    return not failed


def both_at_once(record) -> dict:
    """record(what) on "vanilla" and "ours" side by side; what each run returned."""
    runs = {}
    threads = [threading.Thread(target=lambda what=what: runs.__setitem__(what, record(what))) for what in ("vanilla", "ours")]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    return runs


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("probes", nargs="*", help="command_probe, component_probe, container_probe, ..., block_probe, terrain_probe, feature_probe")
    ap.add_argument("-k", action="append", default=[], metavar="WORD", help="only the parts of a probe named so (repeatable)")
    ap.add_argument("-v", action="store_true", help="print the diffs in full")
    ap.add_argument("--exe", default=str(plat.exe(ROOT / "build" / "release" / "elaine")))
    ap.add_argument("--keep", metavar="DIR", help="leave the recordings and logs in this directory")
    ap.add_argument("--tick-rate", type=float, default=200.0, metavar="N",
                    help="loops a second of a server whose game stands still: how soon it reads what a probe sends (pace.py)")
    ap.add_argument("--noise", action="store_true",
                    help="record every probe twice on each server, and diff the two of a server as well: what differs there is no difference")
    ap.add_argument("--no-spare", action="store_true", help="do not leave a vanilla server starting for the next run")
    ap.add_argument("--pack", action="append", default=[], type=pack_path, metavar="DIR",
                    help="a data pack that lies in the world of both servers before they start (repeatable)")
    ap.add_argument("--stop", action="store_true", help="stop the vanilla server an earlier run left for the next, and do nothing else")
    ap.add_argument("--hold", nargs=2, metavar=("STAMP", "PORT"), help=argparse.SUPPRESS)   # (the process that holds a server)
    args = ap.parse_args()
    if args.hold:
        vanilla_port()
        return hold(args.hold[0], int(args.hold[1]), args.pack)
    if args.stop:
        return stop_held()
    if not args.probes:
        ap.error("which probes?")
    if not 1.0 <= args.tick_rate <= 10000.0:
        ap.error("--tick-rate is vanilla's /tick rate: 1 to 10000")
    for probe in args.probes:
        if not (HERE / f"{probe}.py").exists():
            raise SystemExit(f"no probe {probe}")
        if args.pack and probe in (SELF_STARTING | IN_TURN) - {"terrain_probe"}:
            raise SystemExit(f"{probe} makes its worlds itself: --pack is for the probes that record a session")
    port = vanilla_port()
    work = Path(args.keep) if args.keep else Path(tempfile.mkdtemp(prefix="compare-"))
    t0 = time.time()
    env = dict(os.environ, MC_PROBE_TICK_RATE=f"{args.tick_rate:g}")
    stamp = format(int(time.time()) % 36 ** 5, "x")[-5:]
    status = 0
    try:
        first = record_all(args, work, port, env, stamp)
        # The same once more, from servers and worlds as new as the first had: whatever the two
        # recordings of one server differ by is the probe's noise.
        again = record_all(args, work / "again", port, env, stamp) if args.noise else None
        for probe in args.probes:
            recordings, took = first[probe]
            if recordings is None or (again and again[probe][0] is None):
                status = 1
                continue
            if again:
                for what in ("vanilla", "ours"):
                    print(f"==== {probe}: {what} against itself")
                    report(probe, {"vanilla": recordings[what], "ours": again[probe][0][what]}, work, args.v, took, f"{what}-twice")
            status |= report(probe, recordings, work, args.v, took)
    finally:
        if not args.keep:
            shutil.rmtree(work, ignore_errors=True)
        print(f"done in {time.time() - t0:.0f} s" + (f"; kept in {work}" if args.keep else ""))
    return status


def record_all(args, work: Path, port: int, env: dict, stamp: str) -> dict:
    """Every probe once on both servers: probe -> (its two recordings, or None; the seconds it took)."""
    work.mkdir(parents=True, exist_ok=True)
    for stale in work.glob("*.console"):
        stale.unlink()
    out = {}
    only = [f"--only={','.join(args.k)}"] if args.k else []
    for n, probe in enumerate(p for p in args.probes if p in SELF_STARTING):
        names = [f"Q{n}a{stamp}", f"Q{n}b{stamp}", *(f"--pack={pack}" for pack in args.pack)]
        recordings = {"vanilla": work / f"{probe}.vanilla.json", "ours": work / f"{probe}.ours.json"}
        mode = {"vanilla": ["vanilla"], "ours": ["ours", args.exe]}
        t1 = time.time()
        runs = both_at_once(lambda what: subprocess.run(
            [sys.executable, str(HERE / f"{probe}.py"), *mode[what], str(recordings[what]), *names, *only],
            stdout=open(work / f"{probe}.{what}.out", "w"), stderr=subprocess.STDOUT, env=env))
        out[probe] = (recordings if recorded(probe, runs, work) else None, time.time() - t1)
    for probe in (p for p in args.probes if p in IN_TURN):
        recordings = {"vanilla": work / f"{probe}.vanilla.json", "ours": work / f"{probe}.ours.bin"}
        mode = {"vanilla": ["vanilla", str(recordings["vanilla"]), f"--ported={args.exe}", *only],
                "ours": ["ours", args.exe, str(recordings["ours"]), str(recordings["vanilla"])]}
        t1 = time.time()
        runs = {}
        for what in ("vanilla", "ours"):
            runs[what] = subprocess.run([sys.executable, str(HERE / f"{probe}.py"), *mode[what]],
                                        stdout=open(work / f"{probe}.{what}.out", "w"), stderr=subprocess.STDOUT, env=env)
            if runs[what].returncode != 0:
                break
        out[probe] = (recordings if recorded(probe, runs, work) else None, time.time() - t1)
    session = [p for p in args.probes if p not in SELF_STARTING and p not in IN_TURN]
    if session:
        out.update(run_session(session, args, work, port, env, stamp))
    return out


PROBE_NAME = re.compile(r"[PQ]\d[a-z][0-9a-z]{5}C?")   # a bot of this script (records_probe.py names those who join later c, d, e ...)


def seen_once(port: int, name: str) -> None:
    """Joins under that name and leaves: the server knows from then on whose it is."""
    c = mc.Client("127.0.0.1", port)
    try:
        c.login(name)
        c.configure()
        while c.recv()[0] != "login":       # (PlayerList.placeNewPlayer: the name is in the cache before this is sent)
            pass
    finally:
        c.close()


def run_session(probes: list[str], args, work: Path, port: int, env: dict, stamp: str) -> dict:
    """The probes that record a session on a server that runs: both servers up at once, each probe
    recorded on the two side by side, both stopped at the end. Vanilla in a world of its own, new
    every time: what an earlier recording built or dropped is in nobody's way - the server an
    earlier run left ready, if one did, and the next run's is left behind. Returns, per probe, its
    two recordings (or None) and the seconds they took."""
    with socket.socket() as free:       # a port nothing listens on: reactors bind with SO_REUSEPORT
        free.bind(("127.0.0.1", 0))
        our_port = free.getsockname()[1]
    world = work / "world"
    shutil.rmtree(world, ignore_errors=True)
    lay_packs(world, args.pack)
    t0 = time.time()
    vanilla = Vanilla(args.pack)
    ours = Server("ours", [args.exe, "--server-ip=127.0.0.1", f"--server-port={our_port}", "--online-mode=false", "--white-list=false", "--spawn-mobs=false", "--respawn-radius=0", "--view-distance=2",
                           "--max-players=20", f"--ops-file={work / 'ops.json'}", f"--level-name={world}", "--random-tick-speed=0",
                           "--level-type=minecraft:flat", "--generate-structures=false", "--difficulty=peaceful",
                           *game_mode_options()],
                  work, "listening on", work)
    out = {}
    try:
        ours.wait_ready(30)
        vanilla.wait_ready(600)         # (a minute on an idle machine; more than three among builds and other servers)
        # A recording that broke off left its operator behind, and so did whatever else played on this server: vanilla keeps ops.json for good.
        # All of them go, whoever they were, for with one operator the world's spawn is protected from everybody who is none (server.properties
        # has spawn-protection=16; DedicatedServer.isUnderSpawnProtection: "getPlayerList().getOps().isEmpty()") - and that is where block_probe builds.
        # Each joins once for it: a name that usercache.json (a thousand of them) has forgotten is looked up in lower case
        # (CachedUserNameToIdResolver.get), which is somebody else where nobody is asked who they are, and `deop` finds no operator.
        ops = SERVER_DIR / "ops.json"
        for entry in json.loads(ops.read_text()) if ops.exists() else []:
            if re.fullmatch(r"\w{1,16}", entry.get("name", "")):
                seen_once(vanilla.port, entry["name"])
                vanilla.type(f"deop {entry['name']}")
        # ...or, of record_steps/access.py, its whitelist on (server.properties says so then) and somebody banned.
        vanilla.type("whitelist off")
        bans = SERVER_DIR / "banned-players.json"
        for entry in json.loads(bans.read_text()) if bans.exists() else []:
            if PROBE_NAME.fullmatch(entry.get("name", "")):
                vanilla.type(f"pardon {entry['name']}")
        # Whoever joins stands on the block of the world's spawn, as with ours (--respawn-radius=0), and not somewhere about it.
        vanilla.type("setworldspawn 8 -60 8")
        vanilla.type("gamerule minecraft:respawn_radius 0")
        # ...and no tick is drawn, as with ours (--random-tick-speed=0): grass under a block turned to dirt on one side alone.
        vanilla.type("gamerule minecraft:random_tick_speed 0")
        print(f"both servers are up after {time.time() - t0:.0f} s" + (" (vanilla stood ready)" if vanilla.waited else ""))
        servers = {"vanilla": (vanilla, vanilla.port), "ours": (ours, our_port)}
        for n, probe in enumerate(probes):
            names = [f"P{n}a{stamp}", f"P{n}b{stamp}"]
            only = [f"--only={','.join(args.k)}"] if args.k else []
            recordings = {what: work / f"{probe}.{what}.json" for what in servers}
            t1 = time.time()
            runs = both_at_once(lambda what: subprocess.run(
                [sys.executable, str(HERE / f"{probe}.py"), "record", str(servers[what][1]), str(recordings[what]), *names,
                 str(servers[what][0].console), *only],
                stdout=open(work / f"{probe}.{what}.out", "w"), stderr=subprocess.STDOUT, env=env))
            out[probe] = (recordings if recorded(probe, runs, work) else None, time.time() - t1)
    finally:
        code = ours.stop(None)
        vanilla.release(work)
        if not args.no_spare and not args.pack:
            start_held([])
        if code not in (0, None):
            print(f"our server exited with {code}:\n" + ours.log_path.read_text()[-1500:])
            out = {probe: (None, 0.0) for probe in probes}
    for probe in probes:
        out.setdefault(probe, (None, 0.0))
    return out


if __name__ == "__main__":
    sys.exit(main())
