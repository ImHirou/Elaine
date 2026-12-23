#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The numbers on the site's home page (site/index.html), taken on our server and on vanilla the same way.

    tools/vanilla/site_numbers.py build/release/elaine [--runs 3] [--only ours|vanilla] [--json out.json]

A run starts each server three times, in a world of its own made for the run (one seed, structures on):

  first start  a world nobody has run: from the process's start until a player who keeps trying is in
               the world (the play state's `login`). Vanilla's world is written by hand (terrain_probe's
               write_world) with its spawn in level.dat; ours is an empty directory, so ours also looks
               for a spawn, generating the chunks it looks in.
  terrain      that player waits for the view at the spawn (untimed), then the console takes it to
               land nobody has been to (chunk 2000, 2000): from the command until every chunk of a view
               of 10 (mc.view_chunks) has come - generated with features and structures, lit, sent.
  RAM, player  VmRSS when it has, and VmHWM.
  start        the same world again: until a player is in it.
  idle RAM     the same world a third time, nobody joining: VmRSS ten seconds after it answers a status ping.

Both servers as they come: vanilla `java -jar server.jar --nogui` with no heap flags (the JVM's
defaults), ours without settings; both with view and simulation distances of 10 and a peaceful world
(ours makes no monsters yet). Vanilla reads .cache/vanilla-server/server.properties, which the probes
keep at a view of 2: while it starts, the file says 10 - it is put back as it was once the server has
read and rewritten it. The servers take turns (ours, vanilla; then vanilla, ours), and medians are printed.
The home page shows `start` and `idle RAM`, with the date, the commit and the machine they were taken on.
"""
from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import statistics
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
import mcproto as mc  # noqa: E402
from entity_probe import Bot  # noqa: E402
from terrain_probe import SEED, write_world  # noqa: E402
from world_probe import JAVA, SERVER_DIR, VERSION, fresh_name  # noqa: E402

VANILLA_PORT = 25611   # ports no probe uses: a probe of another session may be running beside this
OUR_PORT = 25612
VIEW = 10
FAR = (2000, 2000)     # a chunk far from any spawn: nobody has been there
WORLD = "site-numbers"
PATIENCE = 300.0


def rss_mb(pid: int) -> tuple[float, float]:
    """VmRSS and VmHWM, in MiB."""
    got = {}
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        key, _, value = line.partition(":")
        if key in ("VmRSS", "VmHWM"):
            got[key] = int(value.split()[0]) / 1024
    return got["VmRSS"], got["VmHWM"]


class Server:
    """One start of one server: its process, its console, its log."""

    def __init__(self, argv: list[str], cwd: Path, log_path: Path):
        self.t0 = time.monotonic()
        self.log = open(log_path, "w")
        self.proc = subprocess.Popen(argv, cwd=cwd, text=True, bufsize=1, stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.lines: list[str] = []
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        for line in self.proc.stdout:
            self.log.write(line)
            self.log.flush()
            self.lines.append(line)

    def saw(self, text: str) -> bool:
        return any(text in line for line in self.lines)

    def cmd(self, line: str) -> None:
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def alive(self) -> None:
        if self.proc.poll() is not None:
            raise SystemExit(f"the server exited with {self.proc.returncode}:\n" + "".join(self.lines[-30:]))

    def stop(self, by_console: bool) -> None:
        if self.proc.poll() is None:
            if by_console:
                self.cmd("stop")
            else:
                plat.ask_stop(self.proc)
            try:
                self.proc.wait(timeout=120)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.log.close()


def join_when_up(server: Server, port: int, name: str) -> tuple[Bot, float]:
    """A player who keeps trying from the moment the process started: the bot, and when it was in."""
    end = time.monotonic() + PATIENCE
    while True:
        server.alive()
        if time.monotonic() > end:
            raise SystemExit(f"nobody could join on port {port} in {PATIENCE:.0f} s")
        try:
            bot = Bot(port, name)
        except OSError:
            time.sleep(0.01)
            continue
        bot.c.sock.settimeout(PATIENCE)   # vanilla takes the connection while it loads, and answers after
        try:
            bot.join()
            return bot, time.monotonic() - server.t0
        except (OSError, RuntimeError, AssertionError):
            bot.c.sock.close()
            time.sleep(0.05)


def answers_status(port: int) -> bool:
    """Vanilla answers a status ping only once it is done (it has no status before); ours once it listens."""
    try:
        c = mc.Client("127.0.0.1", port, timeout=2)
    except OSError:
        return False
    try:
        c.handshake(1, port=port)
        c.send("status_request")
        c.expect("status_response")
        return True
    except Exception:  # noqa: BLE001 - closed, refused, timed out: not up yet
        return False
    finally:
        c.sock.close()


def signed(v: int) -> int:
    return struct.unpack(">i", struct.pack(">I", v & 0xFFFFFFFF))[0]


class View:
    """The chunks a bot holds, and the centre it was last told; answers what a client must answer."""

    def __init__(self, bot: Bot):
        self.bot = bot
        self.chunks: set[tuple[int, int]] = set()
        self.centre: tuple[int, int] | None = None

    def pump(self) -> None:
        c = self.bot.c
        c.sock.settimeout(PATIENCE)
        got, r = c.recv_any()
        if got == "level_chunk_with_light":
            self.chunks.add((r.i32(), r.i32()))
        elif got == "forget_level_chunk":
            packed = r.u64()
            self.chunks.discard((signed(packed), signed(packed >> 32)))
        elif got == "set_chunk_cache_center":
            self.centre = (signed(r.varint()), signed(r.varint()))
        elif got == "chunk_batch_finished":
            c.send("chunk_batch_received", struct.pack(">f", 64.0))   # as fast as a server will send
        elif got == "keep_alive":
            c.send("keep_alive", r.take(8))
        elif got == "player_position":
            tid = r.varint()
            x, y, z = r.f64(), r.f64(), r.f64()
            r.take(24)
            yaw, pitch = r.f32(), r.f32()
            c.send("accept_teleportation", mc.varint(tid) + struct.pack(">dddff", x, y, z, yaw, pitch))
        elif got == "disconnect":
            raise SystemExit(f"{self.bot.name} was disconnected: {r.take(r.remaining()).hex()}")

    def until_whole(self, centre: tuple[int, int] | None = None) -> int:
        """Until the view around `centre` (None: the centre the server says) has come; its size."""
        while True:
            at = centre or self.centre
            if at is not None:
                want = mc.view_chunks(*at, VIEW)
                if want <= self.chunks:
                    return len(want)
            self.pump()


class Ours:
    name = "ours"

    def __init__(self, exe: Path):
        self.exe = exe
        self.tmp = Path(tempfile.mkdtemp(prefix="site-numbers-"))

    def fresh(self) -> None:
        shutil.rmtree(self.tmp / "world", ignore_errors=True)

    def start(self, log: str) -> Server:
        return Server([str(self.exe), "--server-ip=127.0.0.1", f"--server-port={OUR_PORT}", "--online-mode=false", "--white-list=false",
                       "--config=/nonexistent", f"--level-name={self.tmp / 'world'}", f"--level-seed={SEED}",
                       f"--ops-file={self.tmp / 'ops.json'}", "--difficulty=peaceful"],
                      self.tmp, self.tmp / log)

    def stop(self, s: Server) -> None:
        s.stop(by_console=False)
        if s.proc.returncode != 0:
            raise SystemExit(f"our server exited with {s.proc.returncode}:\n" + "".join(s.lines[-30:]))

    def done(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)


class Vanilla:
    name = "vanilla"

    def __init__(self):
        eula = SERVER_DIR / "eula.txt"
        if not eula.exists() or "eula=true" not in eula.read_text():
            raise SystemExit(f"{eula} is missing or not accepted: that is the user's to do (AGENTS.md)")
        self.props = SERVER_DIR / "server.properties"
        self.kept = self.props.read_bytes()
        text = self.kept.decode()
        for must in ("server-ip=127.0.0.1", "online-mode=false"):
            if must not in text:
                raise SystemExit(f"server.properties must have {must}")
        lines = [line for line in text.splitlines() if not line.startswith(("view-distance=", "simulation-distance="))]
        self.ours = ("\n".join(lines + [f"view-distance={VIEW}", f"simulation-distance={VIEW}"]) + "\n").encode()
        self.jar = ROOT / ".cache" / "mc" / VERSION / "server.jar"
        self.world = SERVER_DIR / WORLD
        self.logs = Path(tempfile.mkdtemp(prefix="site-numbers-vanilla-"))

    def fresh(self) -> None:
        shutil.rmtree(self.world, ignore_errors=True)
        write_world(self.world, SEED, pack=None, structures=True)

    def start(self, log: str) -> Server:
        self.props.write_bytes(self.ours)
        try:
            s = Server([JAVA, "-jar", str(self.jar), "--nogui", "--world", WORLD, "--port", str(VANILLA_PORT)],
                       SERVER_DIR, self.logs / log)
            # DedicatedServerSettings reads the file and writes it back before the server starts.
            end = time.monotonic() + 60
            while not s.saw("Starting minecraft server version"):
                s.alive()
                if time.monotonic() > end:
                    raise SystemExit("vanilla did not start:\n" + "".join(s.lines[-30:]))
                time.sleep(0.01)
        finally:
            self.props.write_bytes(self.kept)
        return s

    def stop(self, s: Server) -> None:
        s.stop(by_console=True)

    def done(self) -> None:
        self.props.write_bytes(self.kept)
        shutil.rmtree(self.world, ignore_errors=True)
        shutil.rmtree(self.logs, ignore_errors=True)


def one_run(side, port: int) -> dict:
    out = {}
    side.fresh()

    s = side.start("first.log")
    try:
        bot, out["first_start_s"] = join_when_up(s, port, fresh_name("Sn"))
        view = View(bot)
        view.until_whole()
        t = time.monotonic()
        s.cmd(f"tp {bot.name} {FAR[0] * 16 + 8} 300 {FAR[1] * 16 + 8}")
        out["view_chunks"] = view.until_whole(FAR)
        out["terrain_s"] = time.monotonic() - t
        out["player_rss_mb"], out["player_hwm_mb"] = rss_mb(s.proc.pid)
        bot.c.sock.close()
    finally:
        side.stop(s)

    s = side.start("restart.log")
    try:
        bot, out["start_s"] = join_when_up(s, port, fresh_name("Sn"))
        bot.c.sock.close()
    finally:
        side.stop(s)

    s = side.start("idle.log")
    try:
        end = time.monotonic() + PATIENCE
        while not answers_status(port):
            s.alive()
            if time.monotonic() > end:
                raise SystemExit("the server did not answer a status ping")
            time.sleep(0.02)
        time.sleep(10)
        out["idle_rss_mb"], _ = rss_mb(s.proc.pid)
    finally:
        side.stop(s)
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("exe", help="our server, a release build")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--only", choices=("ours", "vanilla"))
    ap.add_argument("--json", help="every number, to this file")
    a = ap.parse_args()

    sides = []
    if a.only != "vanilla":
        sides.append((Ours(Path(a.exe).resolve()), OUR_PORT))
    if a.only != "ours":
        sides.append((Vanilla(), VANILLA_PORT))
    java = subprocess.run([JAVA, "-version"], capture_output=True, text=True).stderr.splitlines()[0]
    cpu = next((line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
                if line.startswith("model name")), "?")
    print(f"{cpu}, {os.cpu_count()} threads, Linux {platform.release()}, {java}; seed {SEED}")
    results: dict[str, list[dict]] = {side.name: [] for side, _ in sides}
    try:
        for run in range(a.runs):
            for side, port in (sides if run % 2 == 0 else sides[::-1]):
                got = one_run(side, port)
                results[side.name].append(got)
                print(f"run {run + 1} {side.name:8}" + "".join(f"  {k} {v:.2f}" for k, v in got.items()), flush=True)
    finally:
        for side, _ in sides:
            side.done()
    print()
    keys = next(iter(results.values()))[0].keys() if results and next(iter(results.values())) else []
    print(f"{'median of ' + str(a.runs):22}" + "".join(f"{name:>12}" for name in results))
    for k in keys:
        print(f"{k:22}" + "".join(f"{statistics.median(r[k] for r in runs):12.2f}" for runs in results.values()))
    if a.json:
        Path(a.json).write_text(json.dumps({"cpu": cpu, "java": java, "seed": SEED, "runs": results}, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
