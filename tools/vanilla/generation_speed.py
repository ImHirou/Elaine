#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a new chunk costs: the vanilla server beside ours, the same seed and the same places, by turns.

    tools/vanilla/generation_speed.py --exe build/release/elaine                     # the ordinary overworld
    tools/vanilla/generation_speed.py --exe ... --pack .cache/packs/terralith/pack.bin   # with a data pack
    ... --rounds 3 --warm 3 --out FILE.json --only vanilla|ours --exe A --exe B      # (several servers of ours: each has its turn)

Twenty players who stand together at the spawn are teleported at once to a place nobody has been at, seven chunks apart: their views (view-distance 2,
which is what the reference server's server.properties has, and that file stays as it is) lie side by side and are 35 x 28 = 980 chunks. That is how a
server is asked for chunks by those who play on it, and the one way that both take alike: /forceload waits for one chunk before it asks for the
next on vanilla (ServerLevel.setChunkForced: "this.getChunk"), and would keep one core busy.

  * A round lasts from the teleport until everybody has been sent every chunk of its view and the server does no more than it did before. (Compiling and
    collecting garbage are not waited for; what they took is in the processor time, and said apart.)
  * Processor time is the whole process', less what it takes standing still for as long (measured before the round, the players there).
  * The players are spectators, who make chunks as others do. (Of anybody else who was teleported vanilla asks in its next tick whether it stands in a wall -
    LivingEntity.baseTick, Entity.isInWall -, and its game waits there for that one chunk, player by player: less than one processor of eight was at work.)
  * The game is frozen (/tick freeze): no mob moves, no random tick falls. Saving is off in a round, on both (/save-off: no chunk is written and none is put away);
    behind it the players go home, saving is on, and the round's chunks leave for the disk before the next begins.
  * What was made is counted afterwards in the worlds' files, the chunks that are whole. More are than the players see: vanilla
    makes 9 x 9 about a player whose view is 2 (tickets of level 31 on 5 x 5), ours 11 x 11 (kLoadMargin). The table has the price by either count.
  * The JVM is warmed by `--warm` rounds at places of their own, which are printed like the others: whether it still gets quicker is there to be seen.
  * That both made the same land is looked at: the heightmaps of the chunks the clients were sent.

Vanilla runs as docs/vanilla-reference.md says: from .cache/vanilla-server, on localhost, on a port and in a world of its own, where the EULA has been accepted.
Nothing else ought to run beside this; what did is in the column `others`, in processors.
"""
from __future__ import annotations

import argparse
import json
import os
import select
import shutil
import signal
import socket
import statistics
import struct
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compare import JAVA, ROOT, SERVER_DIR, Server, vanilla_port  # noqa: E402
import host  # noqa: E402
import mcproto as mc  # noqa: E402
from entity_probe import Bot  # noqa: E402
from terrain_probe import region_chunks, write_world  # noqa: E402

SEED = 20261123
ACROSS, DOWN, APART = 5, 4, 7
WARM = [(-6000, 3000), (4000, -7000), (-3000, -4000), (9000, 6000), (-9500, 8000), (1500, 5000)]    # chunks: where the first player of a block stands
TIMED = [(7000, 1000), (-5000, -9000), (2000, 12000), (-12000, -2000), (12000, -10000)]
TICK = os.sysconf("SC_CLK_TCK")
CORES = os.cpu_count()
NOT_WAITED_FOR = ("compiling", "garbage")


def kind_of(thread: str) -> str:
    if thread.startswith(("C1 Comp", "C2 Comp")):
        return "compiling"
    if thread.startswith(("GC Thread", "G1 ", "VM Thread")):
        return "garbage"
    if thread.startswith(("Worker-Main", "work-")):
        return "workers"
    if thread.startswith(("Server thread", "tick-")):
        return "game"
    return "rest"


def ticks_of(stat: str) -> int:
    fields = stat.rsplit(")", 1)[1].split()
    return int(fields[11]) + int(fields[12])


class Used:
    """The processor seconds of a process, whole and by kind of thread (a thread that ended keeps what it had when last looked at)."""

    def __init__(self, pid: int):
        self.pid, self.last = pid, {}

    def now(self) -> dict:
        for tid in os.listdir(f"/proc/{self.pid}/task"):
            try:
                stat = Path(f"/proc/{self.pid}/task/{tid}/stat").read_text()
            except OSError:
                continue
            self.last[tid] = (kind_of(stat[stat.index("(") + 1:stat.rindex(")")]), ticks_of(stat) / TICK)
        out = {"all": ticks_of(Path(f"/proc/{self.pid}/stat").read_text()) / TICK}
        for kind, seconds in self.last.values():
            out[kind] = out.get(kind, 0.0) + seconds
        return out


def machine() -> float:
    """Processor seconds of everything on this machine that was not idle."""
    v = [int(x) for x in Path("/proc/stat").read_text().split("\n", 1)[0].split()[1:9]]
    return (sum(v) - v[3] - v[4]) / TICK


def frequency() -> float:
    got = [int(p.read_text()) for p in Path("/sys/devices/system/cpu").glob("cpu[0-9]*/cpufreq/scaling_cur_freq")]
    return sum(got) / len(got) / 1e6 if got else 0.0


class Crowd:
    """The players: one thread that reads all there is, answers what a client has to, and keeps the heightmaps of what it was sent."""

    def __init__(self, port: int, names: list[str]):
        self.bots: list[Bot] = []
        self.chunks: dict[tuple[int, int], int] = {}
        self.whole: dict[tuple[int, int], bytes] | None = None     # (the chunks as they were sent, for who asks for them: same_land.py)
        self.wrong = None
        self.going = True
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()
        for name in names:
            bot = Bot(port, name)
            bot.join()
            bot.c.send("player_loaded")
            bot.c.sock.setblocking(False)
            self.bots.append(bot)

    def run(self) -> None:
        spoke = time.time()
        try:
            while self.going:
                bots = list(self.bots)
                if time.time() - spoke > 1.0:   # (as a client does in every tick: vanilla puts out who says nothing for thirty seconds, and the keep-alives stand still while its game waits for a chunk)
                    spoke = time.time()
                    for bot in bots:
                        bot.c.send("client_tick_end")
                if not bots:
                    time.sleep(0.05)
                    continue
                ready = select.select([b.c.sock for b in bots], [], [], 0.05)[0]
                for bot in bots:
                    if bot.c.sock in ready:
                        self.read(bot)
        except Exception as e:  # (said by whoever waits for the crowd)
            self.wrong = repr(e)

    def read(self, bot: Bot) -> None:
        c = bot.c
        while True:
            try:
                got, r = c.recv_any()
            except (BlockingIOError, socket.timeout):
                return
            if got == "level_chunk_with_light":
                sent = bytes(r.d[r.i:]) if self.whole is not None else b""
                at = r.i32(), r.i32()
                if self.whole is not None:
                    self.whole[at] = sent
                self.chunks[at] = hash(tuple(sorted((r.varint(), tuple(r.long_array())) for _ in range(r.varint()))))
            elif got == "player_position":
                tid = r.varint()
                x, y, z = r.f64(), r.f64(), r.f64()
                r.take(24)
                c.send("accept_teleportation", mc.varint(tid) + struct.pack(">dddff", x, y, z, r.f32(), r.f32()))
            elif got == "keep_alive":
                c.send("keep_alive", r.take(8))
            elif got == "chunk_batch_finished":
                c.send("chunk_batch_received", struct.pack(">f", 64.0))
            elif got == "disconnect":
                raise RuntimeError(f"{bot.name} was put out: {r.take(r.remaining())!r}")

    def close(self) -> None:
        self.going = False
        self.thread.join()
        for bot in self.bots:
            bot.c.close()


def seen_from(corner: tuple[int, int]) -> set[tuple[int, int]]:
    """The chunks that the players of a block see (ChunkTrackingView.isWithinDistance, view 2: 7 x 7 about each)."""
    return {(x, z) for x in range(corner[0] - 3, corner[0] + (ACROSS - 1) * APART + 4) for z in range(corner[1] - 3, corner[1] + (DOWN - 1) * APART + 4)}


class Side:
    def __init__(self, what: str, server: Server, port: int, world: Path):
        self.what, self.server, self.port, self.world = what, server, port, world
        self.used = Used(server.proc.pid)
        self.heights: dict[tuple[int, int], int] = {}
        self.rounds: list[dict] = []

    def come(self) -> None:
        self.server.wait_ready(120)
        stamp = format(int(time.time()) % 36 ** 5, "x")[-5:]
        self.crowd = Crowd(self.port, [f"G{i:02d}{stamp}" for i in range(ACROSS * DOWN)])
        self.server.type("tick freeze")
        self.server.type("gamemode spectator @a")
        self.go_home()

    def rate(self, seconds: float) -> dict:
        a, t = self.used.now(), time.time()
        time.sleep(seconds)
        b, took = self.used.now(), time.time() - t
        return {k: (b[k] - a.get(k, 0.0)) / took for k in b}

    def quiet(self, most: float = 40.0) -> dict:
        """Until it does nothing but tick (what is compiled is waited for here as well); what that takes, in processors."""
        end = time.time() + most
        last = self.rate(1.0)
        while time.time() < end:
            now = self.rate(1.0)
            if now["all"] < 0.6 and abs(now["all"] - last["all"]) < 0.08:
                return now
            last = now
        print(f"({self.what} was not quiet: {last['all']:.2f} processors)")
        return last

    def go_home(self) -> None:
        for bot in self.crowd.bots:
            self.server.type(f"tp {bot.name} 8 250 8")
        self.server.type("save-on")
        time.sleep(1.5)
        self.quiet()
        self.server.type("save-off")

    def round(self, corner: tuple[int, int], warm: bool) -> dict:
        load = os.getloadavg()[0]
        still = self.rate(2.0)
        want = seen_from(corner)
        self.crowd.chunks.clear()
        lines = [f"tp {bot.name} {(corner[0] + i % ACROSS * APART) * 16 + 8} 250 {(corner[1] + i // ACROSS * APART) * 16 + 8}" for i, bot in enumerate(self.crowd.bots)]
        first, all_first, own_first, t0 = self.used.now(), machine(), time.process_time(), time.time()
        self.server.type("\n".join(lines))
        work = lambda u: u["all"] - sum(u.get(k, 0.0) for k in NOT_WAITED_FOR)
        idle = work(still)
        before, tb, last, ended, clock = first, t0, first, t0, []
        all_last, own_last, sent = all_first, own_first, None
        while True:
            time.sleep(0.1)
            now, t = self.used.now(), time.time()
            if sent is None and want <= self.crowd.chunks.keys():
                sent = t - t0
            if (work(now) - work(before)) / (t - tb) > idle + 0.25:
                ended, last, all_last, own_last = t, now, machine(), time.process_time()
                clock.append(frequency())
            before, tb = now, t
            if self.crowd.wrong or self.server.proc.poll() is not None:
                raise SystemExit(f"{self.what}: {self.crowd.wrong or 'the server ended'}\n" + self.server.log_path.read_text(errors="replace")[-1500:])
            if sent is not None and t - ended > 1.5:
                break
            if t - t0 > 240:
                raise SystemExit(f"{self.what}: {len(want & self.crowd.chunks.keys())} of {len(want)} chunks after four minutes")
        wall = ended - t0
        cpu = {k: last[k] - first.get(k, 0.0) - still.get(k, 0.0) * wall for k in last}
        self.heights |= {at: self.crowd.chunks[at] for at in want}
        out = {"what": self.what, "corner": corner, "warm": warm, "wall": wall, "sent": sent, "cpu": cpu, "still": still["all"], "load": load,
               "others": (all_last - all_first - (own_last - own_first)) / wall - (last["all"] - first["all"]) / wall, "players": (own_last - own_first) / wall,
               "ghz": statistics.mean(clock) if clock else 0.0, "seen": len(want)}
        self.rounds.append(out)
        self.go_home()
        return out

    def end(self) -> None:
        self.server.type("save-on")
        self.crowd.close()
        self.code = self.server.stop("stop")
        made = whole_chunks(self.world, self.what == "vanilla")
        for r in self.rounds:
            x, z = r["corner"]
            near = [at for at in made if x - 40 < at[0] < x + 70 and z - 40 < at[1] < z + 70]
            r["made"] = len(near)
            r["seen_made"] = len(seen_from(r["corner"]) & set(near))


def whole_chunks(world: Path, vanilla: bool) -> set[tuple[int, int]]:
    """The chunks of the overworld that lie whole on the disk."""
    out = set()
    if vanilla:
        for region in (world / "dimensions" / "minecraft" / "overworld" / "region").glob("*.mca"):
            out |= {(int(t["xPos"]), int(t["zPos"])) for t in region_chunks(region) if t["Status"] == "minecraft:full"}
        return out
    for region in world.rglob("r.*"):   # (world/region.hpp: 1024 entries of 16 bytes behind 16; the overworld's lie beside no other level's here, for nobody left it)
        data = region.read_bytes()
        name = region.name.split(".")
        if data[:5] != b"MCRGN" or len(name) < 3:
            continue
        out |= {(int(name[1]) * 32 + i % 32, int(name[2]) * 32 + i // 32) for i in range(1024) if struct.unpack_from("<I", data, 16 + 16 * i)[0]}
    return out


def start_vanilla(seed: int, packs: list[Path], work: Path, heap: str) -> Side:
    vanilla_port()                      # (is it accepted, and on localhost alone?)
    port = free_port()
    world = SERVER_DIR / f"generation-speed-{format(time.time_ns() // 1000000 % 36 ** 6, 'x')}"
    write_world(world, seed, pack=None, structures=True, packs=packs)
    jar = ROOT / ".cache" / "mc" / mc.META["version"] / "server.jar"
    return Side("vanilla", Server("vanilla", [JAVA, *host.java_flags(), "-Xms1g", f"-Xmx{heap}", "-jar", str(jar), "--nogui", "--world", world.name, "--port", str(port)],
                                  SERVER_DIR, "Done (", work), port, world)


def start_ours(exe: str, n: int, seed: int, packs: list[Path], work: Path) -> Side:
    port, what = free_port(), "ours" if n == 0 else f"ours-{n + 1}"
    world = work / what
    for i, pack in enumerate(packs):
        (world / "datapacks").mkdir(parents=True, exist_ok=True)
        shutil.copy2(pack, world / "datapacks" / f"given-{i}.zip")
    return Side(what, Server(what, [str(Path(exe).resolve()), "--server-ip=127.0.0.1", f"--server-port={port}", "--online-mode=false", "--white-list=false", "--view-distance=2",
                                    "--simulation-distance=10", "--max-players=20", f"--ops-file={work / (what + '-ops.json')}", f"--level-name={world}", f"--level-seed={seed}",
                                    "--difficulty=peaceful", "--gamemode=creative"], work, "listening on", work), port, world)


def free_port() -> int:
    with socket.socket() as free:
        free.bind(("127.0.0.1", 0))
        return free.getsockname()[1]


def line_of(r: dict) -> str:
    c = r["cpu"]
    return (f"{r['what']:8} {'warming' if r['warm'] else 'timed':7} {str(r['corner']):16} {r['wall']:6.2f} s  {r['seen'] / r['wall']:6.1f} chunks/s  "
            f"{1000 * c['all'] / r['seen']:6.1f} ms/chunk  (compiling {1000 * c.get('compiling', 0) / r['seen']:.1f}, garbage {1000 * c.get('garbage', 0) / r['seen']:.1f}, "
            f"workers {1000 * c.get('workers', 0) / r['seen']:.1f}, game {1000 * c.get('game', 0) / r['seen']:.1f})  {c['all'] / r['wall']:.1f} of {CORES} processors; "
            f"still {r['still']:.2f}, players {r['players']:.2f}, others {r['others']:.2f}, {r['ghz']:.2f} GHz, load {r['load']:.1f}")


def table(sides: list[Side]) -> None:
    print("\n(by chunks seen / by chunks made whole)")
    for s in sides:
        timed = [r for r in s.rounds if not r["warm"]]
        if not timed:
            continue
        said = lambda f, form: f"{statistics.median(map(f, timed)):{form}} ({min(map(f, timed)):{form}} - {max(map(f, timed)):{form}})"
        for count in ("seen", "made"):
            print(f"{s.what:8} {count:5} {str(sorted({r[count] for r in timed})):18} ms/chunk {said(lambda r: 1000 * r['cpu']['all'] / r[count], '.1f')}   "
                  f"without compiling and garbage {said(lambda r: 1000 * (r['cpu']['all'] - sum(r['cpu'].get(k, 0) for k in NOT_WAITED_FOR)) / r[count], '.1f')}   "
                  f"chunks/s {said(lambda r: r[count] / r['wall'], '.1f')}   processors {said(lambda r: r['cpu']['all'] / r['wall'], '.1f')}")
        if any(r["seen_made"] != r["seen"] for r in s.rounds):
            print(f"{s.what}: NOT every chunk that was seen is whole on the disk: {[(r['seen_made'], r['seen']) for r in s.rounds]}")
    if len(sides) > 1:
        for s in sides[1:]:
            both = sides[0].heights.keys() & s.heights.keys()
            print(f"the heightmaps of {sum(sides[0].heights[at] == s.heights[at] for at in both)} of {len(both)} chunks are the same in {sides[0].what} and {s.what}")


def keep(sides: list[Side], out: Path | None) -> None:
    if out:
        out.write_text(json.dumps({s.what: s.rounds for s in sides}, indent=1))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--exe", action="append", default=[], help="a server of ours (repeatable)")
    ap.add_argument("--pack", action="append", default=[], type=Path, help="a data pack, an archive (repeatable, the lowest first)")
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--warm", type=int, default=3, help="rounds of vanilla's ahead of the timed ones (ours has one)")
    ap.add_argument("--seed", type=int, default=SEED)
    ap.add_argument("--heap", default="4g")
    ap.add_argument("--only", choices=("vanilla", "ours"))
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()
    if args.rounds > len(TIMED) or args.warm > len(WARM):
        ap.error(f"{len(TIMED)} rounds and {len(WARM)} to warm up are all the places there are")
    if any(not p.is_file() for p in args.pack):
        ap.error("--pack takes archives")
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("stopped"))   # (so that the servers go too)
    work = Path(tempfile.mkdtemp(prefix="generation-speed-"))
    sides: list[Side] = []
    try:
        if args.only != "ours":
            packs = []
            for i, pack in enumerate(args.pack):    # (whatever the archive is called: a server looks for .zip)
                packs.append(work / f"given-{i}.zip")
                shutil.copy2(pack, packs[-1])
            sides.append(start_vanilla(args.seed, packs, work, args.heap))
            sides[-1].come()
            for corner in WARM[:args.warm]:
                print(line_of(sides[-1].round(corner, True)), flush=True)
        if args.only != "vanilla":
            for n, exe in enumerate(args.exe or [str(ROOT / "build" / "release" / "elaine")]):
                sides.append(start_ours(exe, n, args.seed, args.pack, work))
                sides[-1].come()
                print(line_of(sides[-1].round(WARM[0], True)), flush=True)
        for i, corner in enumerate(TIMED[:args.rounds]):
            for side in (sides if i % 2 == 0 else sides[::-1]):
                print(line_of(side.round(corner, False)), flush=True)
                keep(sides, args.out)
        for side in sides:
            side.end()
        keep(sides, args.out)
        table(sides)
    finally:
        for side in sides:
            if side.server.proc.poll() is None:
                side.server.proc.kill()
                side.server.proc.wait()
            if side.what == "vanilla":
                shutil.rmtree(side.world, ignore_errors=True)
        shutil.rmtree(work, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
