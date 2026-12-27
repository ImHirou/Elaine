#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server keep of what players did, and what does it tell them of it? Statistics, advancements, the recipe book, the
scoreboard with its teams, who may join: recorded on vanilla and on ours, and diffed.

    records_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=part,...]
    records_probe.py diff <vanilla.json> <ours.json> [-v]
    records_probe.py --selftest                          # the test client's decoders and its model, without a server
    tools/vanilla/compare.py records_probe [-k part ...] # both servers at once, and the diff

`record` joins two bots (tests/integration/mcproto.py, offline mode, creative), makes the first an operator and plays the modules of
tools/vanilla/record_steps/ to them, each at a place of its own; the game stands still but for the ticks a step asks for (pace.py).
What a step compares is what the clients have made of what they were sent - their model, not the bytes -, and what they were answered.
`-k` takes a part, a piece of its name, or a module.

What a run has of its own is replaced before it is written: the bots' names and UUIDs by <A>, <B> and the label of whoever joined later,
any other UUID by <uuid>, a time of day in milliseconds by <time>. What a number means only on its server - an entity's id, the number a
recipe's display goes by - is for a step to leave out.

Players and a scoreboard are kept by a server that is stopped: so the names are new every run (compare.py), and before and behind each
module every objective and team is taken away (`Probe.clean`).

A module that breaks off does not take the others with it, nor what it had recorded by then: a row of the part "clients" says so, with the
error and where in the module it was, and counts as a difference. Nothing is waited for without an end: a packet for so many answers to a
ping (Client.wait), a mark of the lockstep's for thirty seconds, a whole module for LIMIT. When the server answers nothing any more, what
there is by then is the recording.
What a client could make nothing of - a layout that does not fit, a score of an objective it was never told of - is a row of the part
"clients", and nothing on a vanilla server: there it is the test client that is wrong.
"""
from __future__ import annotations

import contextlib
import io
import json
import math
import re
import signal
import socket
import struct
import sys
import tempfile
import threading
import time
import traceback
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
import record_steps  # noqa: E402
from entity_probe import PATIENCE  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402

FLOOR = -60         # where one stands on the grass of a flat world
# A player's own ticks go on while the game stands, one a loop. Its first give it what a newcomer is given - the advancements of
# `tick` and `inventory_changed` -, and every twentieth asks for `location` (ServerPlayer.tick): so many loops, and it is quiet.
SETTLED = 25
WAIT = 30.0         # seconds a server that has let one in may say nothing (pace.PATIENCE)
LIMIT = 240         # ...and that a module may take: none is near it


class Overrun(Exception):
    """A module has had its time. (Not a TimeoutError: that is a quiet socket, which a bot takes for the end of what there is to read.)"""


class Player(mc.Client):
    """A client of the lockstep's: what is its model's goes there, a teleport and a keep-alive are answered, and all the rest is in
    `log` as (packet, its bytes in hex). (pace.py wants a bot with a client; this is both.)"""

    def __init__(self, port: int, name: str):
        super().__init__("127.0.0.1", port, timeout=PATIENCE)
        self.name = name
        self.c = self
        self.ends_ticks = False             # (tick_end: the lockstep says when)
        self.pos = [0.0, 0.0, 0.0]
        self.rot = (0.0, 0.0)
        self.log: list[tuple[str, str]] = []
        self.wrong: list[str] = []          # what the model could make nothing of
        self._passed_over: set[str] = set()
        self.put_out = None                 # the reason it was disconnected with
        self.told_of: dict[str, dict] = {}  # of each registry what it was told an entry is, where that was more than its name

    def begin(self, lock: Lockstep) -> None:
        """Join, and be there: in step with the server, the view's chunks taken, the client loaded, its first ticks behind it."""
        self.login(self.name)
        end = time.time() + PATIENCE
        while True:                         # (tolerant of whatever else a server sends while configuring)
            assert time.time() < end, f"{self.name} was not let into the game within {PATIENCE:.0f} s"
            got, r = self.recv()
            if got == "select_known_packs":
                packs = [(r.str(), r.str(), r.str()) for _ in range(r.varint())]
                self.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + mc.varint(0) + b"\x01" + b"\x7f" +
                          mc.varint(1) + b"\x00\x01" + mc.varint(0))
                self.send("custom_payload", mc.mc_str("minecraft:brand") + mc.mc_str("vanilla"))
                self.send("select_known_packs", mc.varint(len(packs)) + b"".join(mc.mc_str(s) for pack in packs for s in pack))
            elif got == "update_tags":      # (what it knows of them from the start: a reload tells it anew)
                self.tags = mc.read_tags(r)
            elif got == "registry_data":
                key, entries, self.told_of[key] = mc._read_registry(r)
                self.registries[key] = entries
            elif got == "finish_configuration":
                break
            elif got == "keep_alive":
                self.send("keep_alive", r.take(8))
            elif got == "disconnect":
                raise ConnectionRefusedError(json.dumps(r.nbt()))
        self.send("finish_configuration")
        self.state = "play"
        got, r = self.recv_any()
        assert got == "login", got
        self.joined = mc.parse_login(r)     # (what a login says of the server and of the level: CommonPlayerSpawnInfo)
        self.entity_id, self.dimension = self.joined["entity_id"], self.joined["dimension"]
        self.sock.settimeout(WAIT)
        lock.join(self)
        lock.chunks(self)
        self.send("player_loaded")
        lock.sync()
        for _ in range(SETTLED):
            lock.mark()

    def tick_end(self) -> None:
        self.send("client_tick_end")

    def take(self, name: str, r: mc.Reader) -> bool:
        at = r.i
        try:
            if name == "keep_alive":
                self.send("keep_alive", r.take(8))
                return True
            if name == "player_position":
                self._put(r)
                return True
            if name == "disconnect":
                self.put_out = r.nbt()
                return True
            if super().take(name, r):
                return True
        except (AssertionError, LookupError, ValueError, TypeError, AttributeError, struct.error) as e:
            if name in mc.RECORD_PACKETS:
                self.wrong.append(f"{name}: {type(e).__name__}: {e}")
            elif name in self._passed_over:     # (what the model holds of the world is no part of this probe's: said once)
                return True
            self._passed_over.add(name)
            print(f"!! {self.name} can make nothing of this {name} ({r.d[at:].hex()[:400]}):")
            traceback.print_exc(file=sys.stdout)
            if name == "chunk_batch_finished":  # (the next batch comes when this one is answered)
                self._batch = None
                self.send("chunk_batch_received", struct.pack(">f", self.chunks_per_tick))
            return True
        self.log.append((name, r.d[at:].hex()))
        return False

    def _put(self, r: mc.Reader) -> None:
        """handleMovePlayer: bits X, Y, Z, Y_ROT, X_ROT say which values are offsets from where the client is; what it confirms is
        where that puts it."""
        number, x, y, z = r.varint(), r.f64(), r.f64(), r.f64()
        r.take(24)
        yaw, pitch, flags = r.f32(), r.f32(), r.i32()
        self.pos = [v + old if flags >> i & 1 else v for i, (v, old) in enumerate(zip((x, y, z), self.pos))]
        self.rot = (yaw + self.rot[0] if flags & 8 else yaw, pitch + self.rot[1] if flags & 16 else pitch)
        self.send("accept_teleportation", mc.varint(number) + struct.pack(">dddff", *self.pos, *self.rot))

    def pump(self, seconds: float = 0.0) -> int:
        """Take in everything that arrives within `seconds`. (What recv() was given and kept for later is in `log` already.)"""
        self._backlog.clear()
        n = 0
        end = time.time() + seconds
        try:
            while (left := end - time.time()) > 0:
                self.sock.settimeout(max(left, 0.001))
                try:
                    name, r = self.recv_any()
                except (socket.timeout, TimeoutError):
                    break
                n += 1
                self.take(name, r)
        finally:
            self.sock.settimeout(WAIT)
        return n


_UUID = re.compile(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}|\b[0-9a-f]{32}\b")
_TIMES = range(1_500_000_000_000, 4_000_000_000_000)        # what is an Instant, in milliseconds


def plain(v, names: dict[str, str]):
    """A value as it is written and compared: what JSON has, a number of a tag with its kind ("1b"), and nothing of the run's own.
    `names`: what each bot's name stands as."""
    if v is None or isinstance(v, bool):
        return v
    if isinstance(v, str):
        for name in sorted(names, key=len, reverse=True):
            v = v.replace(name, names[name])
        return _UUID.sub(lambda m: _whose(m.group().replace("-", ""), names), v)
    if isinstance(v, mc.IntArray) and len(v) == 4:
        return _whose(struct.pack(">4i", *v).hex(), names)
    if isinstance(v, (mc.Byte, mc.Short, mc.Long, mc.Float, mc.Double, mc.ByteArray, mc.IntArray, mc.LongArray)):
        return mc.snbt(v)
    if isinstance(v, (bytes, bytearray)):
        return bytes(v).hex()
    if isinstance(v, int):
        return "<time>" if v in _TIMES else int(v)
    if isinstance(v, float):
        return v if math.isfinite(v) else str(v)
    if isinstance(v, dict):
        return {" | ".join(str(plain(x, names)) for x in k) if isinstance(k, tuple) else str(plain(k, names)): plain(x, names) for k, x in v.items()}
    if isinstance(v, (set, frozenset)):
        return sorted((plain(x, names) for x in v), key=lambda x: json.dumps(x, sort_keys=True))
    if isinstance(v, (list, tuple)):
        return [plain(x, names) for x in v]
    raise TypeError(f"no step holds a {type(v).__name__}: {v!r}")


def _whose(uuid: str, names: dict[str, str]) -> str:
    return next((f"<uuid of {label}>" for name, label in names.items() if mc.offline_uuid(name) == uuid), "<uuid>")


def of_console(component) -> bool:
    """What an operator is told of a line of the console's: "[Server: ...]"."""
    return isinstance(component, dict) and component.get("translate") == "chat.type.admin" and "Server" in json.dumps(component.get("with", [None])[0])


class Probe:
    """What a module of record_steps has in its hands."""

    def __init__(self, port: int, name_a: str, name_b: str, console: str, only: frozenset):
        self.port, self.only = port, only
        self.lock = Lockstep(console_of(console))
        self.names = {name_a: "<A>", name_b: "<B>"}     # what each stands as in a recording
        self._thirds: dict[str, str] = {}               # label -> name
        self._here: list[Player] = []                   # who has joined later, and not gone
        self._kept: dict[str, list] = {}                # part -> the steps of the module that is played
        self.origin = (0, FLOOR, 0)
        self.a, self.b = Player(port, name_a), Player(port, name_b)
        self.a.begin(self.lock)
        self.console("gamerule minecraft:spawn_mobs false")
        self.console(f"op {name_a}")                    # (after it joined: asked to op a name it has not seen, vanilla asks Mojang)
        self.b.begin(self.lock)

    # -- the game
    def console(self, line: str) -> None:
        """A line on the server's console, which has been carried out when this returns. (Its answer is in no client's sight: an
        operator is told of it, and said() leaves that out.)"""
        self.lock.console(line)
        self.lock.mark()
        self.lock.mark()

    def run(self, ticks: int) -> None:
        """What was sent is acted on, and the game goes that many ticks on."""
        self.lock.step(ticks)

    def sync(self) -> None:
        self.lock.sync()

    # -- the clients
    def said(self, client: Player, command: str) -> list:
        """The client sends this command (without its slash); what it was told until it had been carried out."""
        mark = len(client.chat)
        client.send("chat_command", mc.mc_str(command))
        told: list = []
        for _ in range(5):                              # (what goes to another dimension is answered some loops later)
            self.lock.sync()
            answered, told = bool(told), [m for m in client.said(mark) if not of_console(m)]
            if answered:
                break
        return plain(told, self.names)

    def third(self, name: str) -> Player:
        """One more client, that joins now, at the world's spawn: `name` is what it stands as in the recording. The same name again,
        when it has gone, is the same player come back. One who is not let in: ConnectionRefusedError, with what it was told."""
        if name not in self._thirds:
            first = next(iter(self.names))
            letter = "cdefghijklmnopqrstuvwxyz"[len(self._thirds)]
            self._thirds[name] = first[:2] + letter + first[3:]     # (as compare.py makes them: "P0c1x2y3")
            self.names[self._thirds[name]] = f"<{name}>"
        client = Player(self.port, self._thirds[name])
        client.order = []
        try:
            client.begin(self.lock)
        except BaseException:
            self.lock.leave(client)
            client.close()
            raise
        self._here.append(client)
        return client

    def gone(self, client: Player) -> None:
        """It leaves, and the server has seen it go."""
        self.lock.leave(client)
        if client in self._here:
            self._here.remove(client)
        client.close()
        for _ in range(10):         # (its connection is seen to be shut, it is taken out, and on this server the hub writes its file)
            self.lock.sync()

    # -- the place
    def at(self, dx: int, dy: int, dz: int) -> tuple[int, int, int]:
        """A place of this module's own: the grass lies under dy = 0. Both clients stand two blocks west of (0, 0, 0) as it begins, and
        see thirty blocks each way."""
        return (self.origin[0] + dx, self.origin[1] + dy, self.origin[2] + dz)

    def w(self, dx: int, dy: int, dz: int) -> str:
        return "%d %d %d" % self.at(dx, dy, dz)

    def clean(self) -> None:
        """Every objective and every team there is, taken away on the console. (What teams there are every client is told, of the
        objectives only those that are shown: the operator asks for them.)"""
        def hovers(v):      # Objective.getFormattedDisplayName: its name is what one reads with the mouse over it
            if isinstance(v, dict):
                if isinstance(hover := v.get("hover_event"), dict) and hover.get("action") == "show_text":
                    yield hover.get("value")
            for x in v.values() if isinstance(v, dict) else v if isinstance(v, list) else ():
                yield from hovers(x)
        mark = len(self.a.chat)
        self.said(self.a, "scoreboard objectives list")
        found = {h.get("text", "") if isinstance(h, dict) else str(h) for m in self.a.said(mark) if not of_console(m) for h in hovers(m)}
        for name in sorted(found | set(self.a.objectives)):
            if re.fullmatch(r"[0-9A-Za-z_.+-]+", name):     # (a title may have words of its own under the mouse)
                self.console(f"scoreboard objectives remove {name}")
        for name in sorted(self.a.teams):
            self.console(f"team remove {name}")

    def steps(self, part: str) -> list:
        """The list a part's steps are put into, `(name, {what: value})` each: what is in it is recorded even if the module breaks off
        before it returns. (For a module of several parts: what one of a single part, or one that keeps a dict of them, had at hand is
        found without.)"""
        return self._kept.setdefault(part, [])

    # -- between the modules
    def answers(self) -> bool:
        """Is the server still there, for both clients? (After a module that broke off: whatever the lockstep was in is over.)"""
        for client in self.lock.bots:
            client.watch.rate = client.watch.pong = client.watch.sprint = None
            client.watch.driving = False
        try:
            self.lock.sync()
        except (Exception, SystemExit):     # noqa: BLE001
            return False
        return self.a in self.lock.bots and self.b in self.lock.bots

    def begin(self, module: str) -> None:
        self._kept = {}
        both = (self.a, self.b)
        for client in both:
            self.console(f"gamemode creative {client.name}")
        self.lock.place(both, f"records {module} {self.a.name}{self.b.name}")
        self.origin = (math.floor(self.a.pos[0]) + 2, FLOOR, math.floor(self.a.pos[2]))
        for _ in range(SETTLED):
            self.lock.mark()
        self.clean()

    def end(self) -> dict:
        """What came of the module besides its steps: what its clients could make nothing of."""
        for client in list(self._here):
            self.gone(client)
        self.clean()
        wrong = {}
        for client in (self.a, self.b):
            wrong[self.names[client.name]] = list(client.wrong)
            client.wrong.clear()
        return wrong

    def close(self) -> None:
        for name in self.names:
            self.lock.console(f"deop {name}")
        self.console("gamerule minecraft:spawn_mobs true")
        self.lock.close()
        for client in (self.a, self.b):
            client.close()


def wanted(words: list[str]) -> frozenset:
    """The parts that -k asked for: by a piece of their names, or by their module's."""
    if not words:
        return frozenset()
    found = {part for module in record_steps.modules() for part in module.PARTS
             if any(word in part or word == module.__name__.rpartition(".")[2] for word in words)}
    if not found:
        raise SystemExit(f"no part {', '.join(words)}: there are {', '.join(sorted(p for m in record_steps.modules() for p in m.PARTS))}")
    return frozenset(found)


def _at_hand(e: BaseException, module) -> tuple[list[str], dict[str, list]]:
    """Of a module that broke off: the lines of it that it was in, the outermost first, and the steps it had by then - a dict of its
    parts, or the list of its only one, among what those functions had in their hands."""
    lines = [f"{Path(at.filename).name}:{at.lineno}: {at.line}" for at in traceback.extract_tb(e.__traceback__) if at.filename == module.__file__]
    found: dict[str, list] = {}

    def is_steps(v) -> bool:
        return isinstance(v, list) and bool(v) and all(isinstance(row, tuple) and len(row) == 2 and isinstance(row[0], str) and isinstance(row[1], dict) for row in v)
    for frame, _ in traceback.walk_tb(e.__traceback__):
        if frame.f_code.co_filename != module.__file__:
            continue
        for v in frame.f_locals.values():
            if isinstance(v, dict) and v and all(part in module.PARTS and isinstance(rows, list) for part, rows in v.items()):
                found.update((part, rows) for part, rows in v.items() if is_steps(rows))
            elif is_steps(v) and len(module.PARTS) == 1:
                found.setdefault(next(iter(module.PARTS)), v)
    return lines, found


def _limited(seconds: int, what):
    """what(), and Overrun if it takes longer. (Where there is no such signal - Windows -, as long as it takes.)"""
    if not hasattr(signal, "setitimer"):
        return what()

    def over(*_) -> None:
        raise Overrun(f"not through after {seconds} s")
    before = signal.signal(signal.SIGALRM, over)
    signal.setitimer(signal.ITIMER_REAL, seconds, 10.0)     # (again and again: a module may catch what it did not expect)
    try:
        return what()
    finally:
        signal.setitimer(signal.ITIMER_REAL, 0)
        signal.signal(signal.SIGALRM, before)


def play(p: Probe, modules: list, limit: int = LIMIT) -> dict[str, list]:
    """The modules one after another: {part: [[name, facts], ...]}, with what there was of one that broke off."""
    parts: dict[str, list] = {}

    def keep(part: str, name: str, facts: dict) -> None:
        rows = parts.setdefault(part, [])
        while name in {row[0] for row in rows}:     # (a module's mistake, and no reason to lose the rest of it)
            print(f"!! {part} has two steps {name!r}")
            name += " (again)"
        rows.append([name, plain(facts, p.names)])

    def broken(word: str, e: BaseException, lines: list[str]) -> None:
        traceback.print_exception(e, file=sys.stdout)
        keep("clients", f"{word} {BROKEN}", {"with": f"{type(e).__name__}: {e}", "at": lines})

    def steps_of(module) -> dict:
        p.begin(module.__name__.rpartition(".")[2])
        found = module.record(p)
        assert found.keys() <= module.PARTS, f"no parts of this module's: {found.keys() - module.PARTS}"
        return found

    answers = True
    for module in modules:
        word = module.__name__.rpartition(".")[2]
        if not answers:
            keep("clients", f"{word} {BROKEN}", {"with": "not played: the server answers no more"})
            continue
        t0 = time.time()
        count = 0
        whole = True
        try:
            found = _limited(limit, lambda module=module: steps_of(module))
        except (Exception, SystemExit) as e:        # noqa: BLE001 (whatever a module trips over; the lockstep gives up with a SystemExit)
            whole = False
            lines, found = _at_hand(e, module)
            found = found | {part: rows for part, rows in p._kept.items() if rows}
            broken(word, e, lines)
        for part, rows in found.items():
            if p.only and part not in p.only:
                continue
            for name, facts in rows:
                try:
                    keep(part, name, facts)
                    count += 1
                except TypeError as e:              # (a value that no recording holds)
                    broken(f"{word}, {name}:", e, [])
        answers = whole and p.a in p.lock.bots and p.b in p.lock.bots or p.answers()
        if answers:
            try:
                keep("clients", f"{word}: what the clients could make nothing of", _limited(limit, p.end))
            except (Exception, SystemExit) as e:    # noqa: BLE001
                broken(f"{word}, tidied up behind,", e, [])
                answers = p.answers()
        print(f"{word}: {count} steps in {time.time() - t0:.1f} s" + ("" if whole else ", and then it broke off"), flush=True)
    return parts


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: frozenset) -> None:
    parts: dict[str, list] = {"clients": []}
    p = None
    try:
        p = Probe(port, name_a, name_b, console, only)
        parts = play(p, [module for module in record_steps.modules() if not only or only & module.PARTS])
    except (Exception, SystemExit) as e:            # noqa: BLE001 (the two did not get in: that is what was found, then)
        traceback.print_exc(file=sys.stdout)
        parts["clients"].append([f"the beginning {BROKEN}", {"with": plain(f"{type(e).__name__}: {e}", {name_a: "<A>", name_b: "<B>"})}])
    with open(out_path, "w") as f:
        json.dump({"parts": parts}, f, indent=1)
    print(f"wrote {out_path}: {sum(len(rows) for rows in parts.values())} steps")
    if p:
        try:
            p.close()
        except (Exception, SystemExit) as e:        # noqa: BLE001
            print(f"not as it was found: {e}")


# ---------------------------------------------------------------------------------------------- diff

MISSING = "(not there)"
BROKEN = "breaks off"


def _shown(x: str, y: str, whole: bool) -> tuple[str, str]:
    """Two long values: from a little before where they part."""
    if whole or max(len(x), len(y)) <= 300:
        return x, y
    at = next((i for i, (l, r) in enumerate(zip(x, y)) if l != r), min(len(x), len(y)))
    start = max(0, at - 80)
    return tuple(("..." if start else "") + s[start:start + 300] + ("..." if len(s) > start + 300 else "") for s in (x, y))


def compare(ref: dict, ours: dict, whole: bool = False) -> tuple[int, int, list[str]]:
    """Two recordings: how many steps there are, how many differ, and what is to be read of it."""
    steps = different = 0
    out = []
    # (First what broke off: why the steps of a part are missing.)
    for part in sorted(list(ref["parts"]) + [part for part in ours["parts"] if part not in ref["parts"]], key=lambda part: part != "clients"):
        left, right = dict(ref["parts"].get(part, [])), dict(ours["parts"].get(part, []))
        for name in list(left) + [name for name in right if name not in left]:
            steps += 1
            if part == "clients" and name.endswith(BROKEN):         # (on both, too: then nothing was compared)
                different += 1
                out += [f"== {part}: {name}: DIFFERENT", f" < {left.get(name, "(played through)")}", f" > {right.get(name, "(played through)")}"]
                continue
            if name not in left or name not in right:
                different += 1
                out.append(f"== {part}: {name}: DIFFERENT (only {'vanilla' if name in left else 'ours'} has this step)")
                continue
            x, y = left[name], right[name]
            keys = [key for key in list(x) + [key for key in y if key not in x] if x.get(key, MISSING) != y.get(key, MISSING)]
            out.append(f"== {part}: {name}: " + (f"DIFFERENT ({len(keys)} of {len(x.keys() | y.keys())})" if keys else "same"))
            different += bool(keys)
            for key in keys:
                a, b = _shown(*(json.dumps(v[key], sort_keys=True, ensure_ascii=False) if key in v else MISSING for v in (x, y)), whole)
                out += [f" < {key}: {a}", f" > {key}: {b}"]
    return steps, different, out


def diff(path_ref: str, path_ours: str, whole: bool) -> int:
    steps, different, out = compare(json.load(open(path_ref)), json.load(open(path_ours)), whole)
    print(f"################ what is kept of what players did (<: {path_ref}, >: {path_ours})")
    print("\n".join(out))
    print(f"{steps} steps, {different} differ")
    return different


# ---------------------------------------------------------------------------------------------- the client, without a server

def selftest() -> int:
    """Packets written out by hand, from the codecs of the 26.3 jar, sent to a client over a socket: what it reads of them, what it
    makes of them, what it refuses - and what it sends."""
    listener = socket.create_server(("127.0.0.1", 0))
    c = mc.Client("127.0.0.1", listener.getsockname()[1], timeout=5.0)
    server, _ = listener.accept()
    c.state = "play"
    c.entity_id = 1
    done = [0]

    def packet(name: str, body: bytes) -> bytes:
        body = mc.varint(mc.IDS["play"]["cb"][name]) + body
        return mc.varint(len(body)) + body

    def told(*packets: tuple) -> None:
        """...and all of them are read: a pong is behind them."""
        server.sendall(b"".join(packet(*p) for p in packets) + packet("pong_response", bytes(8)))
        assert c.recv()[0] == "pong_response"

    def holds(what, expected) -> None:
        assert what == expected, f"{what!r}\n  is not\n{expected!r}"
        done[0] += 1

    def refuses(name: str, body: bytes, why: str) -> None:
        try:
            c.take(name, mc.Reader(body))
        except AssertionError as e:
            assert why in str(e), f"{name} refused, but with {e}"
            done[0] += 1
            return
        raise AssertionError(f"{name} {body.hex()} was taken: {why}")

    def s(text: str) -> bytes:              # STRING_UTF8, an Identifier
        return bytes([len(text)]) + text.encode()

    def text(t: str) -> bytes:              # a component that is only a text: TAG_String, its length, its bytes
        return b"\x08\x00" + bytes([len(t)]) + t.encode()

    # ---- award_stats: two of them; custom (8) / jump (23): 3, mined (0) / stone (1): 300 = ac 02
    told(("award_stats", bytes.fromhex("02 08 17 03 00 01 ac 02")))
    holds(c.stats, {"custom/minecraft:jump": 3, "mined/minecraft:stone": 300})
    server.sendall(packet("set_health", struct.pack(">f", 20.0) + b"\x14" + struct.pack(">f", 5.0)) + packet("award_stats", bytes.fromhex("01 08 17 04"))
                   + packet("award_stats", b"\x00"))
    holds(c.ask_stats(), {"custom/minecraft:jump": 4})
    holds(c.stats["mined/minecraft:stone"], 300)
    before = (c.stats, c.advancements, c.book, c.book_settings, c.objectives, c.shown_objectives, c.scores, c.teams)
    told()
    holds(c.stat_packets[-1], {})
    refuses("award_stats", b"\x01\x09\x00\x01", "statistics of kind 9")

    # ---- update_advancements. a:c (below a:b) and a:b (a root) in the order that is not theirs, progress of one
    stone = bytes([mc.ITEM["kStone"]]) + b"\x01\x00\x00"        # ItemStackTemplate: the item, one, a patch of nothing
    root = (s("a:b") + b"\x00"                                   # no parent
            + b"\x01" + text("Title") + text("What for") + stone + b"\x01" + struct.pack(">i", 1 | 2) + s("minecraft:gui/x")   # a challenge
            + b"\x01\x02" + s("one") + s("two") + b"\x00"         # one list of two; not reported
            + struct.pack(">ff", 0.0, 1.5))
    leaf = (s("a:c") + b"\x01" + s("a:b") + b"\x01" + text("Leaf") + text("") + stone + b"\x00" + struct.pack(">i", 2 | 4)
            + b"\x02\x01" + s("one") + b"\x01" + s("two") + b"\x01" + struct.pack(">ff", 1.0, 0.5))
    when = 1_766_500_000_000
    told(("update_advancements", b"\x01\x02" + leaf + root + b"\x00\x01" + s("a:c") + b"\x02" + s("one") + b"\x01" + struct.pack(">q", when)
          + s("two") + b"\x00" + b"\x01"))
    holds(c.advancement_packets[-1], {"reset": True, "added": ["a:c", "a:b"], "removed": [], "progress": {"a:c": {"one": when, "two": None}},
                                      "show": True, "at": {"a:c": (1.0, 0.5), "a:b": (0.0, 1.5)}})
    holds(c.advancements["a:b"], {"parent": None, "requirements": [["one", "two"]], "telemetry": False, "criteria": {"one": False, "two": False},
                                  "display": {"title": "Title", "description": "What for", "icon": (mc.ITEM["kStone"], 1, {}), "frame": "challenge",
                                              "background": "minecraft:gui/x", "toast": True, "hidden": False}})
    holds((c.advancements["a:c"]["criteria"], c.advancements["a:c"]["display"]["hidden"], c.advancements["a:c"]["display"]["background"]),
          ({"one": True, "two": False}, True, None))
    holds((c.advancement_done("a:b"), c.advancement_done("a:c")), (False, False))
    both = b"\x01" + s("a:c") + b"\x02" + s("one") + b"\x01" + struct.pack(">q", when) + s("two") + b"\x01" + struct.pack(">q", when)
    told(("update_advancements", b"\x00\x00\x00" + both + b"\x01"))
    holds((c.advancement_done("a:c"), c.toasts), (True, [("advancement", "a:c")]))
    refuses("update_advancements", b"\x00\x01" + root + b"\x00\x00\x01", "already")
    refuses("update_advancements", b"\x00\x00\x00\x01" + s("a:x") + b"\x00\x01", "progress for a:x")
    refuses("update_advancements", b"\x00\x00\x01" + s("a:x") + b"\x00\x01", "told to remove a:x")
    refuses("update_advancements", b"\x00\x01" + s("a:y") + b"\x01" + s("a:x") + b"\x00\x00\x00" + bytes(8) + b"\x00\x00\x01", "Couldn't load")
    told(("update_advancements", b"\x00\x00\x02" + s("a:b") + s("a:c") + b"\x00\x01"))      # (the root first: what is below it goes with it)
    holds(c.advancements, {})
    told(("select_advancements_tab", b"\x01" + s("a:b")))
    holds(c.selected_tab, "a:b")
    told(("select_advancements_tab", b"\x00"))
    holds((c.selected_tab, c.tab_packets), (None, ["a:b", None]))

    # ---- the recipe book. Slot displays: item (4) stone; any_fuel (1); empty (0); a tag (6)...
    item = b"\x04" + bytes([mc.ITEM["kStone"]])
    is_stone = {"type": "minecraft:item", "item": mc.ITEM["kStone"]}
    shaped = b"\x01\x02\x01\x02" + item + b"\x00" + b"\x05" + stone + b"\x01"      # crafting_shaped, 2 by 1: stone, nothing; a stack; at fuel
    entry = b"\x07" + shaped + b"\x03" + b"\x03" + b"\x01\x02" + b"\x02" + bytes([mc.ITEM["kStone"]]) + b"\x00" + s("minecraft:planks") + b"\x03"
    told(("recipe_book_settings", b"\x01\x00\x00\x00\x00\x01\x01\x01"), ("recipe_book_add", b"\x01" + entry + b"\x01"))
    holds(c.book_settings, {"crafting": (True, False), "furnace": (False, False), "blast_furnace": (False, True), "smoker": (True, True)})
    holds(c.book, {7: {"recipe": {"type": "minecraft:crafting_shaped", "width": 2, "height": 1, "ingredients": [is_stone, {"type": "minecraft:empty"}],
                                  "result": {"type": "minecraft:item_stack", "item": (mc.ITEM["kStone"], 1, {})},
                                  "crafting_station": {"type": "minecraft:any_fuel"}},
                       "group": 2, "category": "minecraft:crafting_misc", "ingredients": [[mc.ITEM["kStone"]], "#minecraft:planks"],
                       "notify": True, "highlight": True}})
    furnace = b"\x02" + item + b"\x01" + item + item + b"\xc8\x01" + struct.pack(">f", 0.5)
    told(("recipe_book_add", b"\x02" + b"\x08" + furnace + b"\x00\x05\x00\x00" + entry[:-1] + b"\x00" + b"\x00"))
    holds(c.book[8], {"recipe": {"type": "minecraft:furnace", "ingredient": is_stone, "fuel": {"type": "minecraft:any_fuel"}, "result": is_stone,
                                 "crafting_station": is_stone, "duration": 200, "experience": 0.5},
                      "group": None, "category": "minecraft:furnace_blocks", "ingredients": None, "notify": False, "highlight": False})
    holds((c.book[7]["highlight"], c.book[7]["notify"], c.book_packets[-1]["replace"]), (True, False, False))     # (added again, it is highlighted still)
    refuses("recipe_book_add", b"\x01\x09\x01\x02\x02\x01" + item + item + item + b"\x00\x00\x00\x00\x00", "Invalid shaped")
    refuses("recipe_book_remove", b"\x01\x09", "recipe 9 to remove")
    told(("recipe_book_remove", b"\x01\x07"))
    holds((list(c.book), c.book_packets[-1]), ([8], {"replace": False, "added": {}, "removed": [7]}))
    told(("recipe_book_add", b"\x00\x01"))
    holds(c.book, {})
    # ...and every kind of slot display there is, in what a ghost is shown as: stonecutter, smithing, shapeless
    told(("place_ghost_recipe", b"\x05\x03" + b"\x02" + item + b"\x03" + item + bytes([mc.COMPONENT["kDamage"]]) + b"\x06\x00" + s("a:t")),
         ("place_ghost_recipe", b"\x05\x04" + b"\x07" + item + b"\x00" + b"\x09" + item + item + b"\x0a\x02" + item + b"\x00"
          + b"\x08" + item + item + b"\x01" + b"\x06\x03" + b"\x01\x02"),
         ("place_ghost_recipe", b"\x00\x00\x01" + item + b"\x08" + item + item + b"\x00" + s("a:p") + text("P") + b"\x01" + item))
    nothing = {"type": "minecraft:empty"}
    holds(c.ghosts, [
        (5, {"type": "minecraft:stonecutter", "input": {"type": "minecraft:with_any_potion", "contents": is_stone},
             "result": {"type": "minecraft:only_with_component", "contents": is_stone, "component": "kDamage"},
             "crafting_station": {"type": "minecraft:tag", "tag": "#a:t"}}),
        (5, {"type": "minecraft:smithing", "template": {"type": "minecraft:dyed", "dye": is_stone, "target": nothing},
             "base": {"type": "minecraft:with_remainder", "input": is_stone, "remainder": is_stone},
             "addition": {"type": "minecraft:composite", "contents": [is_stone, nothing]},
             "result": {"type": "minecraft:smithing_trim", "base": is_stone, "material": is_stone, "pattern": mc.load_registry("trim_pattern")[0]},
             "crafting_station": {"type": "minecraft:tag", "tag": [1, 2]}}),
        (0, {"type": "minecraft:crafting_shapeless", "ingredients": [is_stone],
             "result": {"type": "minecraft:smithing_trim", "base": is_stone, "material": is_stone, "pattern": ("a:p", "P", True)},
             "crafting_station": is_stone})])

    # ---- the scoreboard
    told(("set_objective", s("o") + b"\x00" + text("O") + b"\x01" + b"\x00"),                               # added: hearts, no format
         ("set_objective", s("q") + b"\x00" + text("Q") + b"\x00" + b"\x01\x02" + text("fixed")),
         ("set_display_objective", b"\x01" + s("o")), ("set_display_objective", b"\x0f" + s("q")), ("set_display_objective", b"\x00" + s("o")),
         ("set_score", s("Al") + s("o") + b"\x05" + b"\x01" + text("Al!") + b"\x01\x00"),
         ("set_score", s("Al") + s("q") + b"\xff\xff\xff\xff\x0f" + b"\x00" + b"\x01\x01" + b"\x0a\x08\x00\x05color\x00\x03red\x00"),
         ("set_score", s("Bo") + s("o") + b"\x01\x00\x00"))
    holds(c.objectives, {"o": {"title": "O", "render": "hearts", "format": None},
                         "q": {"title": "Q", "render": "integer", "format": {"type": "minecraft:fixed", "value": "fixed"}}})
    holds(c.shown_objectives, {"sidebar": "o", "sidebar.team.red": "q", "list": "o"})
    holds(c.scores, {("Al", "o"): {"value": 5, "display": "Al!", "format": {"type": "minecraft:blank"}},
                     ("Al", "q"): {"value": -1, "display": None, "format": {"type": "minecraft:styled", "style": {"color": "red"}}},
                     ("Bo", "o"): {"value": 1, "display": None, "format": None}})
    refuses("set_objective", s("o") + b"\x00" + text("O") + b"\x00\x00", "already exists")
    refuses("set_score", s("Al") + s("x") + b"\x05\x00\x00", "an objective this client does not have")
    told(("set_objective", s("o") + b"\x02" + text("O2") + b"\x00\x00"), ("set_display_objective", b"\x00\x00"), ("reset_score", s("Al") + b"\x01" + s("o")))
    holds((c.objectives["o"]["title"], c.shown_objectives, set(c.scores)),
          ("O2", {"sidebar": "o", "sidebar.team.red": "q"}, {("Al", "q"), ("Bo", "o")}))
    told(("set_objective", s("o") + b"\x01"), ("set_display_objective", b"\x01" + s("o")))          # (as getStopTrackingPackets has it)
    holds((c.objectives.keys(), c.shown_objectives, set(c.scores)), ({"q"}, {"sidebar.team.red": "q"}, {("Al", "q")}))
    told(("reset_score", s("Al") + b"\x00"))
    holds(c.scores, {})
    holds(c.score_packets[-1], ("reset_score", {"owner": "Al", "objective": None}))
    parameters = text("T") + text("<") + text(">") + b"\x02\x03" + b"\x01\x0c" + b"\x02"
    told(("set_player_team", s("t") + b"\x00" + parameters + b"\x02" + s("Al") + s("Bo")),
         ("set_player_team", s("u") + b"\x00" + text("U") + text("") + text("") + b"\x00\x00\x00\x01" + b"\x00"),
         ("set_player_team", s("u") + b"\x03\x01" + s("Bo")))
    holds(c.teams, {"t": {"title": "T", "prefix": "<", "suffix": ">", "color": "red", "friendly_fire": False, "see_invisibles": True,
                          "name_tags": "hideForOtherTeams", "death_messages": None, "collision": "pushOwnTeam", "members": {"Al"}},
                    "u": {"title": "U", "prefix": "", "suffix": "", "color": None, "friendly_fire": True, "see_invisibles": False,
                          "name_tags": "always", "death_messages": None, "collision": "always", "members": {"Bo"}}})
    refuses("set_player_team", s("t") + b"\x04\x01" + s("Bo"), "Cannot remove from team 't'")
    refuses("set_player_team", s("v") + b"\x03\x01" + s("Bo"), "a team v to join")
    refuses("set_player_team", s("t") + b"\x01\x00", "trailing")
    told(("set_player_team", s("u") + b"\x02" + parameters), ("set_player_team", s("u") + b"\x04\x01" + s("Bo")))
    holds((c.teams["u"]["title"], c.teams["u"]["members"], list(c.teams)), ("T", set(), ["u"]))   # (t went with the packet that was refused)

    # (What was kept of the model at the start is what it was: every packet makes it anew.)
    holds(before, ({"custom/minecraft:jump": 4, "mined/minecraft:stone": 300}, {}, {}, {}, {}, {}, {}, {}))

    # ---- what a client sends
    def sent(what, *expected: tuple) -> None:
        body = b"".join(mc.varint(len(b) + 1) + bytes([mc.IDS["play"]["sb"][name]]) + b for name, b in expected)
        what()
        got = b""
        while len(got) < len(body):
            got += server.recv(65536)
        holds(got, body)
    server.settimeout(5.0)
    asked = b"\x02" + bytes([mc.IDS["play"]["sb"]["client_command"], 1]) + b"\x09" + bytes([mc.IDS["play"]["sb"]["ping_request"]])
    got = server.recv(65536)
    holds((got[:len(asked)], len(got)), (asked, len(asked) + 8))        # (ask_stats, above: and a ping, to know when it is too late)
    sent(lambda: c.place_recipe(300, True), ("place_recipe", b"\x00\xac\x02\x01"))
    sent(lambda: c.saw_recipe(7), ("recipe_book_seen_recipe", b"\x07"))
    sent(lambda: c.set_book("smoker", True, False), ("recipe_book_change_settings", b"\x03\x01\x00"))
    sent(lambda: (c.open_tab("a:b"), c.close_advancements()), ("seen_advancements", b"\x00" + s("a:b")), ("seen_advancements", b"\x01"))

    # ---- a server that does not send what is waited for: one that answers pings and says something else, and one that says nothing
    def answering() -> None:
        rest = b""
        got = mc.Reader(rest)
        try:
            while True:
                try:
                    body = mc.Reader(got.take(got.varint()))
                except AssertionError:      # (no whole packet yet)
                    more = server.recv(65536)
                    if not more:
                        return
                    rest += more
                    got = mc.Reader(rest)
                    continue
                rest = got.d[got.i:]
                if body.varint() == mc.IDS["play"]["sb"]["ping_request"]:
                    server.sendall(packet("reset_score", s("Al") + b"\x00") + packet("set_health", bytes(9)) + packet("tab_list", text("") * 2) + packet("pong_response", body.take(8)))
        except OSError:
            return

    def gives_up(what, *why: str) -> None:
        try:
            what()
        except AssertionError as e:
            assert all(w in str(e) for w in why), e
            done[0] += 1
            return
        raise AssertionError("it was not waited for in vain")
    c.sock.settimeout(0.2)
    gives_up(c.ask_stats, "waited for award_stats", "has not answered a ping", "what came: nothing")
    c.sock.settimeout(5.0)
    server.settimeout(None)
    threading.Thread(target=answering, daemon=True).start()
    c._backlog.clear()
    gives_up(c.ask_stats, "waited for award_stats: 40 pings were answered", "'reset_score': 4", "'tab_list': 4")
    holds({name for name, _ in c._backlog} - {"pong_response"}, {"tab_list"})       # (what is the scenario's is kept for it)
    c.wait("tab_list")
    c.wait("reset_score")

    # ---- a module that breaks off, one that never ends, one that is well: what each had is recorded, the third is played
    ways = {"m1": """
def record(p):
    out = [("before", {"k": 1})]
    out.append(("in vain", p.client.wait("award_stats", rounds=2, seconds=0.0)))
    return {"m1": out}
""", "m2": """
import time
def record(p):
    p.steps("m2").append(("before", {"k": 2}))
    while True:
        time.sleep(0.01)
""", "m3": """
def record(p):
    return {"m3": [("s", {"k": 3})]}
"""}
    if not hasattr(signal, "setitimer"):    # (Windows has nothing to end it with)
        del ways["m2"]

    def module(name: str, where: str) -> types.ModuleType:
        m = types.ModuleType(name)
        m.PARTS, m.__file__ = {name}, str(Path(where) / f"{name}.py")
        Path(m.__file__).write_text(ways[name])
        exec(compile(ways[name], m.__file__, "exec"), m.__dict__)
        return m

    class Tame(Probe):
        def __init__(self):             # noqa: (no server: what play() asks of one)
            self.a, self.b, self.client = None, None, c
            self.lock, self.only, self.names = types.SimpleNamespace(bots=[None]), frozenset(), {}

        def begin(self, module: str) -> None:
            self._kept = {}

        def end(self) -> dict:
            return {}

        def answers(self) -> bool:
            return True
    with tempfile.TemporaryDirectory() as where, contextlib.redirect_stdout(io.StringIO()):
        parts = play(Tame(), [module(name, where) for name in ways], limit=1)
    holds({part: rows for part, rows in parts.items() if part != "clients"},
          {part: rows for part, rows in {"m1": [["before", {"k": 1}]], "m2": [["before", {"k": 2}]], "m3": [["s", {"k": 3}]]}.items() if part in ways})
    rows = dict(parts["clients"])
    assert "waited for award_stats" in rows["m1 breaks off"]["with"] and "in vain" in rows["m1 breaks off"]["at"][0], rows
    assert ("m2" not in ways or "Overrun" in rows["m2 breaks off"]["with"]) and "m3 breaks off" not in rows, rows
    done[0] += 1

    # ---- what a recording is made of, and how two are compared
    names = {"P0axyz": "<A>", "P0bxyz": "<B>"}
    who = bytes.fromhex(mc.offline_uuid("P0axyz"))
    holds(plain({("P0axyz", "o"): mc.Byte(1), "to P0bxyz": (when, {"b", "a"}), "u": [mc.IntArray(struct.unpack(">4i", who)), who.hex(), bytes(16).hex()],
                 "n": mc.IntArray((1, 2)), "t": True}, names),
          {"<A> | o": "1b", "to <B>": ["<time>", ["a", "b"]], "u": ["<uuid of <A>>", "<uuid of <A>>", "<uuid>"], "n": "[I;1,2]", "t": True})
    left = {"parts": {"x": [["s", {"k": 1, "l": 2}], ["t", {}]], "clients": [["m breaks off", {"with": "e"}]]}}
    holds(compare(left, {"parts": {"x": [["s", {"k": 1, "l": 3}]], "clients": [["m breaks off", {"with": "e"}]]}})[:2], (3, 3))
    holds(compare(left | {"parts": {"x": left["parts"]["x"]}}, {"parts": {"x": left["parts"]["x"]}})[:2], (2, 0))
    c.close()
    server.close()
    listener.close()
    print(f"{done[0]} checks, all as they should be")
    return 0


def main() -> int:
    if sys.argv[1:2] == ["--selftest"]:
        return selftest()
    if len(sys.argv) >= 7 and sys.argv[1] == "record":
        words = [w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[len("--only="):].split(",") if w]
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], wanted(words))
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":
        return 1 if diff(sys.argv[2], sys.argv[3], "-v" in sys.argv[4:]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
