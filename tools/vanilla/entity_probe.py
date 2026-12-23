#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server tell one player about another? Record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py entity_probe            # both servers, both recordings, the diff
    tools/vanilla/compare.py entity_probe -k steps   # only that part: "seen" (below), "steps", "frames", "maps", "paintings",
                                                     # "cushions", "stands"
    entity_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    entity_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode): A watches, B acts - joins,
walks, turns, sneaks, sprints, jumps, stands, walks out of sight and back, sprints in a tank of
water the console builds around it - and so swims - changes its options, leaves. Every play packet either of them receives is logged per step, entity packets with their
bytes. `diff` lines two recordings up step by step, entity ids and the two bots' packets only.

That is the part "seen". In the part "steps" B walks before A over one block after another, sneaks, flies, watches, goes up
a step, wades, swims and is held by a cobweb, and what is recorded is every sound A is sent, move by move - and that B is
sent none. Nothing of it is left to chance but the pitch of what is drawn (a stroke, a splash, a chime): the two servers
hear the same in every line, and the diff exits with 1 where they do not.

The parts "frames", "maps", "paintings", "cushions" and "stands" - what hangs on a block, and an armor stand: put there, handled, taken down - are placed_steps.py's, compared
as "steps" is.

The reference is the vanilla server, run under the rules in AGENTS.md - compare.py starts it and
ours, and gives `record` the console of each: the probe keeps both in step by it (pace.py), so a
recording is the same script at the same ticks on either.
    # server.properties: server-ip=127.0.0.1, online-mode=false, white-list=false, gamemode=creative,
    #                    level-type=minecraft\\:flat, view-distance=2, a port of its own

Reading the diff:
  * Use names vanilla has not seen: it saves players, and one that returns starts on the ground,
    turned the way it left.
  * Updates go out every other tick, so which of two packets an update catches depends on when the
    tick fell: a step that differs by one merged or split move is the same behaviour.
  * Vanilla puts the two bots at random places around the spawn point: coordinates differ.
  * A vanilla flat world has animals in it; only packets about the two bots are compared.
"""
from __future__ import annotations

import json
import math
import socket
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from mcproto import varint  # noqa: E402

ENTITY = {"bundle_delimiter", "add_entity", "set_entity_data", "update_attributes", "set_equipment", "move_entity_pos",
          "move_entity_pos_rot", "move_entity_rot", "rotate_head", "entity_position_sync", "remove_entities",
          "set_entity_motion", "entity_event", "animate", "player_info_update", "player_info_remove", "teleport_entity",
          "swing_animation", "set_passengers", "hurt_animation", "damage_event"}


# How long a server may say nothing before a bot gives up on it: a vanilla server among thirty others, and builds, has let somebody who joined wait for
# more than ten seconds. A probe that ends never waits it out.
PATIENCE = 90.0


class Bot:
    def __init__(self, port: int, name: str):
        self.name = name
        self.c = mc.Client("127.0.0.1", port, timeout=PATIENCE)
        self.c.ends_ticks = False               # (tick_end: when, is a step's to say, or the lockstep's - pace.py)
        self.pos = None
        self.rot = (0.0, 0.0)
        self.entity_id = None
        self.seen: list[tuple[str, str]] = []   # what pump() has read so far
        self.lock = None                        # the Lockstep it keeps step by, once it has joined

    def begin(self, lock: Lockstep) -> None:
        """Join, and be there: in step with the server, the view's chunks taken, the client loaded."""
        self.join()
        lock.join(self)
        lock.chunks(self)
        self.c.send("player_loaded")
        lock.sync()

    def join(self) -> None:
        c = self.c
        c.login(self.name)
        while True:  # tolerant of whatever else a server sends while configuring
            got, r = c.recv()
            if got == "select_known_packs":
                packs = [(r.str(), r.str(), r.str()) for _ in range(r.varint())]
                c.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + varint(0) + b"\x01" + b"\x7f" +
                       varint(1) + b"\x00\x01" + varint(0))
                c.send("custom_payload", mc.mc_str("minecraft:brand") + mc.mc_str("vanilla"))
                c.send("select_known_packs", varint(len(packs)) + b"".join(mc.mc_str(a) + mc.mc_str(b) + mc.mc_str(v) for a, b, v in packs))
            elif got == "finish_configuration":
                break
            elif got == "keep_alive":
                c.send("keep_alive", r.take(8))
            elif got == "disconnect":
                raise RuntimeError("refused while configuring: " + r.take(r.remaining()).hex())
        c.send("finish_configuration")
        c.state = "play"
        got, r = c.recv_any()
        assert got == "login", got
        self.entity_id = r.i32()

    def pump(self, seconds: float) -> list[tuple[str, str]]:
        """Everything that arrives within `seconds`, raw; answers what a client must answer."""
        c = self.c
        out = []
        end = time.time() + seconds
        while True:
            left = end - time.time()
            if left <= 0:
                break
            c.sock.settimeout(max(left, 0.001))
            try:
                got, r = c.recv_any()
            except (socket.timeout, TimeoutError):
                break
            data = r.d[r.i:]
            if got == "player_position":
                tid = r.varint()
                x, y, z = r.f64(), r.f64(), r.f64()
                r.take(24)
                yaw, pitch = r.f32(), r.f32()
                # Relative: bits X, Y, Z, Y_ROT, X_ROT say which values are offsets from where the
                # client is. What it confirms is where that puts it - a server takes the echo as a move.
                flags = r.i32()
                old, rot = getattr(self, "pos", None) or [0.0, 0.0, 0.0], getattr(self, "rot", (0.0, 0.0))
                x, y, z = (v + o if flags >> i & 1 else v for i, (v, o) in enumerate(zip((x, y, z), old)))
                yaw, pitch = yaw + rot[0] if flags & 8 else yaw, pitch + rot[1] if flags & 16 else pitch
                self.pos = [x, y, z]
                self.rot = (yaw, pitch)
                c.send("accept_teleportation", varint(tid) + struct.pack(">dddff", x, y, z, yaw, pitch))
            elif got == "keep_alive":
                c.send("keep_alive", data)
            elif got == "chunk_batch_finished":
                c.send("chunk_batch_received", struct.pack(">f", 20.0))
            elif got == "disconnect":
                raise RuntimeError(f"{self.name} was disconnected: {data.hex()}")
            out.append((got, data.hex() if got in ENTITY else ""))
        c.sock.settimeout(PATIENCE)
        self.seen += out
        return out

    def tick_end(self) -> None:
        self.c.send("client_tick_end")

    def move(self, dx=0.0, dy=0.0, dz=0.0, ground=True) -> None:
        self.pos[0] += dx
        self.pos[1] += dy
        self.pos[2] += dz
        self.c.send("move_player_pos", struct.pack(">dddB", *self.pos, 1 if ground else 0))

    def move_rot(self, dx, dz, yaw, pitch, ground=True) -> None:
        self.pos[0] += dx
        self.pos[2] += dz
        self.rot = (yaw, pitch)
        self.c.send("move_player_pos_rot", struct.pack(">dddffB", *self.pos, yaw, pitch, 1 if ground else 0))

    def look(self, yaw, pitch, ground=True) -> None:
        self.rot = (yaw, pitch)
        self.c.send("move_player_rot", struct.pack(">ffB", yaw, pitch, 1 if ground else 0))


PLACED = ("frames", "maps", "paintings", "cushions", "stands")    # (placed_steps.py)


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: frozenset = frozenset()) -> None:
    """The game stands still all the while (pace.py): what is recorded is players, who tick in a
    frozen game as in any - once a loop of the server, which is what a "tick" is here."""
    steps: list[dict] = []
    heard: list = []
    ids: dict = {}
    lock = Lockstep(console_of(console))
    a = Bot(port, name_a)
    a.begin(lock)
    spot = "entity " + name_a + name_b
    lock.place((a,), spot)
    if not only or any(word in "seen" for word in only):
        b = Bot(port, name_b)
        record_seen(lock, a, b, spot, steps)
        ids = {"A": a.entity_id, "B": b.entity_id}
    if not only or any(word in "steps" for word in only):
        b = Bot(port, name_b)
        b.begin(lock)
        lock.place((b,), spot)
        heard = record_steps(lock, a, b)
        lock.leave(b)
        b.c.close()
    if not only or any(word in part for word in only for part in PLACED):
        from placed_steps import Acting, record_placed  # (which knows this file)
        watcher, actor = Acting(port, name_a[:-1] + "w"), Acting(port, name_b[:-1] + "v")
        for bot in (watcher, actor):
            bot.begin(lock)
            lock.place((bot,), "placed " + name_a + name_b)
        heard += record_placed(lock, watcher, actor, only or PLACED)
        for bot in (watcher, actor):
            lock.leave(bot)
            bot.c.close()
    lock.close()
    with open(out_path, "w") as f:
        json.dump({"ids": ids, "steps": steps, "heard": heard}, f, indent=1)
    a.c.close()
    if placed := sys.modules.get("placed_steps"):
        assert not placed.IDLE, f"where nothing happened and something should have, or the other way about: {placed.IDLE}"
    print(f"wrote {out_path}: {len(steps)} steps of what is seen ({ids}), {len(heard)} of what is heard")


def record_seen(lock: Lockstep, a: Bot, b: Bot, spot: str, steps: list) -> None:
    """What A is told of B, and B of itself."""

    def step(name: str, actions, ticks: int = 1, settle: int = 5, bots=()):
        """Run actions(i) once a tick, then log what A (and `bots`) received meanwhile and in
        `settle` ticks more."""
        mark_a, mark_b = len(a.seen), len(b.seen)
        for i in range(ticks):
            actions(i)
            lock.mark()
        lock.sync()
        for _ in range(settle):
            lock.mark()
        got_a = a.seen[mark_a:]
        steps.append({"step": name, "A": got_a, "B": b.seen[mark_b:] if bots else []})
        print(f"{name}: A got {len(got_a)} packets, {sum(1 for n, _ in got_a if n in ENTITY)} about entities")

    def join_b(_):
        b.begin(lock)
        lock.place((b,), spot)

    def tick(fn):  # one client tick of B: what it does, then client_tick_end
        def run(i):
            fn(i)
            b.tick_end()
        return run

    def options(i):
        if i == 0:
            b.c.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + varint(0) + b"\x01" + b"\x7e" + varint(0) +
                     b"\x00\x01" + varint(0))

    step("B joins", join_b, settle=20, bots=[b])
    step("B walks +x, 0.25 a tick, 8 ticks", tick(lambda i: b.move(dx=0.25)), ticks=8, bots=[b])
    step("B turns only, 6 ticks", tick(lambda i: b.look(10.0 * (i + 1), 5.0 * (i + 1))), ticks=6, bots=[b])
    step("B walks and turns, 6 ticks", tick(lambda i: b.move_rot(0.0, 0.25, 90.0 + 15.0 * i, -20.0)), ticks=6, bots=[b])
    step("B idle, 4 ticks", tick(lambda i: None), ticks=4, bots=[b])
    step("B shift down", tick(lambda i: b.c.send("player_input", bytes([0x20])) if i == 0 else None), ticks=4, bots=[b])
    step("B shift up", tick(lambda i: b.c.send("player_input", bytes([0x00])) if i == 0 else None), ticks=4, bots=[b])
    step("B sprint start", tick(lambda i: b.c.send("player_command", varint(b.entity_id) + varint(1) + varint(0)) if i == 0 else None), ticks=4, bots=[b])
    step("B sprint stop", tick(lambda i: b.c.send("player_command", varint(b.entity_id) + varint(2) + varint(0)) if i == 0 else None), ticks=4, bots=[b])
    step("B leaves the ground", tick(lambda i: b.move(dy=0.5, ground=False)), ticks=2, bots=[b])
    step("B lands", tick(lambda i: b.move(dy=-0.5, ground=(i == 1))), ticks=2, bots=[b])
    step("B stands still, 3.5 s", tick(lambda i: None), ticks=70, bots=[b])
    step("B steps 9 blocks at once (too far for a delta)", tick(lambda i: b.move(dx=9.0)), ticks=1, bots=[b])
    step("B walks away, 4 a tick, 12 ticks", tick(lambda i: b.move(dx=4.0)), ticks=12, bots=[b])
    step("B walks back, 4 a tick, 15 ticks", tick(lambda i: b.move(dx=-4.0)), ticks=15, bots=[b])
    # In water: one that sprints with its eyes under it swims - a flag and a pose, the server's to
    # say. Twelve blocks from A, in a tank of glass the console builds around where B stands.
    def tank(inside: str | None) -> None:
        x, y, z = (math.floor(v) for v in b.pos)
        if inside:
            lock.console(f"fill {x - 2} {y - 1} {z - 2} {x + 2} {y + 3} {z + 2} minecraft:glass\n"
                         f"fill {x - 1} {y} {z - 1} {x + 1} {y + 2} {z + 1} {inside}")
        else:
            lock.console(f"fill {x - 2} {y} {z - 2} {x + 2} {y + 3} {z + 2} minecraft:air\n"
                         f"fill {x - 2} {y - 1} {z - 2} {x + 2} {y - 1} {z + 2} minecraft:grass_block")

    def sprinting(on: bool) -> None:
        b.c.send("player_command", varint(b.entity_id) + varint(1 if on else 2) + varint(0))

    step("B walks 12 blocks off", tick(lambda i: b.move(dz=4.0)), ticks=3, bots=[b])
    step("the console builds a tank of water around B", tick(lambda i: tank("minecraft:water") if i == 0 else None), ticks=4, bots=[b])
    step("B sprints under water: it swims", tick(lambda i: sprinting(True) if i == 0 else None), ticks=6, bots=[b])
    step("B stops sprinting: it stands", tick(lambda i: sprinting(False) if i == 0 else None), ticks=6, bots=[b])
    step("B sprints again, and the water goes: it swims, then only sprints", ticks=8, bots=[b],
         actions=tick(lambda i: sprinting(True) if i == 0 else tank("minecraft:air") if i == 4 else None))
    step("B stops, and the tank goes", tick(lambda i: (sprinting(False), tank(None)) if i == 0 else None), ticks=4, bots=[b])
    step("B walks back", tick(lambda i: b.move(dz=-4.0)), ticks=3, bots=[b])
    step("A turns", lambda i: (a.look(45.0, 0.0), a.tick_end()), ticks=2, bots=[b])
    step("B changes options: cape off, left-handed", tick(options), ticks=4, bots=[b])
    step("B disconnects", lambda i: (lock.leave(b), b.c.close()), ticks=1, settle=20)


# ----------------------------------------------------------------------------- what is heard of one that walks

DRAWN = {"entity.player.swim", "entity.player.splash", "entity.player.splash.high_speed", "block.amethyst_block.chime"}   # (their pitch)


def _listen(bot: Bot) -> list:
    """Every sound that the bot is sent from here on: (the id, the source, the place, the volume, the pitch)."""
    heard: list = []
    inner = bot.c.recv_any

    def recv_any():
        name, r = inner()
        if name == "sound":
            s = mc.Reader(r.d[r.i:])
            holder = s.varint()
            heard.append((holder - 1 if holder else (s.str(), s.bool()), s.varint(), (s.i32() / 8, s.i32() / 8, s.i32() / 8), s.f32(), s.f32()))
        return name, r

    bot.c.recv_any = recv_any
    return heard


def record_steps(lock: Lockstep, a: Bot, b: Bot) -> list:
    """[(what B did, what A heard of it)] - of each move [its number, the sound, the source, where from (from where A stands),
    the volume, the pitch], or how many B heard itself, if any.

    B moves, and is read, and ticks: a loop or two of a server, or three, and which it is hangs on when a packet comes in. So
    everything here is what that does not change. On the flat a player's own travel (LivingEntity.travel, on the server) goes nowhere; up a step
    it comes down in the loop that read the move; and what water leaves of a velocity is waited for. Of what does hang on
    it - a jump, a ladder, where that travel goes on by itself in every loop - only what is the same however many there were."""
    report = json.loads((Path(__file__).resolve().parents[2] / ".cache" / "mc" / mc.META["version"] / "reports" / "registries.json").read_text())
    sound_name = {v["protocol_id"]: k.split(":", 1)[1] for k, v in report["minecraft:sound_event"]["entries"].items()}
    x0, y0, z0 = (math.floor(v) for v in a.pos)
    z = z0 + 4                                          # the lane B walks: seventeen blocks, five wide, four from A
    WALKS = 0.28125                                     # (six tenths of it are 0.16875 exactly: a step in six moves)
    hears, own = _listen(a), _listen(b)
    out: list = []

    def type_in(*lines: str) -> None:
        for line in lines:
            lock.console(line)
        lock.sync()

    def lane(ground: str = "grass_block", on: str = "air") -> None:
        type_in(f"fill {x0 - 8} {y0} {z - 2} {x0 + 8} {y0 + 12} {z + 2} minecraft:air",
                f"fill {x0 - 8} {y0 - 3} {z - 2} {x0 + 8} {y0 - 2} {z + 2} minecraft:dirt",
                f"fill {x0 - 8} {y0 - 1} {z - 2} {x0 + 8} {y0 - 1} {z + 2} minecraft:{ground}",
                *([f"fill {x0 - 8} {y0} {z - 2} {x0 + 8} {y0} {z + 2} minecraft:{on}"] if on != "air" else []))

    def stand(x: float, up: float = 0.0, loops: int = 6) -> None:
        """B is put there, and has stood - or sunk - for so many loops at the least."""
        lock.console(f"tp {b.name} {x0 + x} {y0 + up} {z + 0.5}")
        lock.sync()
        for _ in range(loops):
            lock.mark()

    def row(sound, source, at, volume, pitch) -> list:
        name = sound_name[sound] if isinstance(sound, int) else str(sound)
        return [name, source, [v - o for v, o in zip(at, (x0, y0, z0))], volume, 0.5 <= pitch <= 1.7 if name in DRAWN else pitch]

    def go(moves: int, by: tuple = (WALKS, 0.0, 0.0), ground: bool = True, until: bool = False) -> list:
        """So many moves - `until`: or as far as the first that is heard - and what A heard of each."""
        got = []
        for n in range(1, moves + 1):
            mark = len(hears)
            b.move(*by, ground=ground)
            lock.sync()
            got += [[n, *row(*heard)] for heard in hears[mark:]]
            if until and got:
                break
        return got

    def note(name: str, got: list) -> None:
        if own:
            got = got + [["B hears of itself", len(own)]]
            own.clear()
        out.append((name, got))
        print(f"{name}: {len(got)}")

    # ---- the block, its volume and its pitch; over an edge, the one it comes from
    lane()
    stand(-7.5)
    note("over grass", go(30))
    lane()
    blocks = ("stone", "oak_planks", "gold_block", "white_wool", "gravel", "sand", "glass", "netherrack")
    type_in(*(f"fill {x0 - 8 + 2 * i} {y0 - 1} {z - 2} {x0 - 7 + 2 * i} {y0 - 1} {z + 2} minecraft:{block}" for i, block in enumerate(blocks)))
    stand(-7.5)
    note("over " + ", ".join(blocks), go(56))
    # ---- what lies on it
    for ground, on, up in (("stone", "white_carpet", 0.0625), ("dirt", "moss_carpet", 0.0625), ("stone", "snow[layers=1]", 0.0),
                           ("gold_block", "snow[layers=2]", 0.125), ("grass_block", "leaf_litter", 0.0), ("grass_block", "pink_petals", 0.0),
                           ("grass_block", "short_grass", 0.0)):
        lane(ground, on)
        stand(-7.5, up)
        note(f"over {on} on {ground}", go(12))
    # ---- who is not heard, and walks on from where it had walked to
    lane()
    stand(-7.5)
    b.c.send("player_input", bytes([0x20]))
    lock.sync()
    note("sneaking", go(9))
    b.c.send("player_input", bytes([0x00]))
    lock.sync()
    note("up again", go(9))
    b.c.send("player_abilities", b"\x02")
    lock.sync()
    note("flying", go(9, ground=False))
    b.c.send("player_abilities", b"\x00")
    lock.sync()
    stand(-7.5)
    note("down again", go(9))
    type_in(f"gamemode spectator {b.name}")
    note("watching", go(9))
    type_in(f"gamemode creative {b.name}")
    b.c.send("player_abilities", b"\x00")
    stand(-7.5)
    note("walking again", go(9))
    # ---- up a step, along it
    lane()
    type_in(f"fill {x0} {y0} {z - 2} {x0 + 8} {y0} {z + 2} minecraft:stone_slab")
    stand(-1.46875)                                     # (four moves short of its edge: the next step is the fifth's)
    note("to a slab", go(4))
    note("up on to it", go(1, (WALKS, 0.5, 0.0)))
    note("along it", go(12))
    # ---- held by a cobweb, a quarter of the way counts
    lane("stone", "cobweb")
    stand(-7.5)
    note("in cobwebs", go(48))
    # ---- in water, which stands where it is put, like all of this: into it and along the bottom, off the bottom, and swimming
    # down and ahead
    lane()
    type_in(f"fill {x0 - 4} {y0} {z - 1} {x0 + 8} {y0} {z + 1} minecraft:water")
    stand(-5.5)
    note("into water, and along its bottom", go(24))
    lane()
    type_in(f"fill {x0 - 6} {y0 - 3} {z - 1} {x0 + 7} {y0 - 1} {z + 1} minecraft:water")
    stand(-5.5, -2.5, loops=100)                        # (it sinks no faster than 0.025, and is that to the last bit by then)
    note("off its bottom", go(18, ground=False))
    stand(-5.5, -2.5)
    b.look(0.0, 45.0, ground=False)
    b.c.send("player_command", varint(b.entity_id) + varint(1) + varint(0))    # START_SPRINTING: with its eyes under water it swims
    lock.sync()
    for _ in range(100):
        lock.mark()
    note("swimming", go(18, ground=False))
    b.c.send("player_command", varint(b.entity_id) + varint(2) + varint(0))
    b.look(0.0, 0.0, ground=False)
    # ---- amethyst: the first chime (what a second is, and how loud, hangs on the loops between them)
    lane("amethyst_block")
    stand(-7.5, loops=30)
    note("on amethyst, to the first step", go(8, until=True))
    # ---- from here on its own travel goes on in every loop. A jump, with one step due on the way: it is heard before its client is
    # down, and where the ground is.
    lane()
    stand(-7.5)
    go(8, until=True)
    go(3)
    got, vy, up = [], 0.42, 0.0
    while up + vy > 0.0:
        got += go(1, (0.1, vy, 0.0), ground=False)
        up, vy = up + vy, (vy - 0.08) * 0.98
    lands = go(1, (0.1, -up, 0.0))
    note("a jump, heard before it lands", [[what[1], what[2], what[3][1], *what[4:]] for what in got])
    note("a jump, heard as it lands", lands)
    # A ladder: forty moves up are 2.8 of a way, and every loop slides down by 0.09 more: many more steps than its client takes.
    type_in(f"fill {x0 + 4} {y0} {z} {x0 + 4} {y0 + 11} {z} minecraft:stone", f"fill {x0 + 3} {y0} {z} {x0 + 3} {y0 + 11} {z} minecraft:ladder[facing=west]")
    stand(3.4)
    got = go(40, (0.0, 0.1176, 0.0), ground=False)
    note("up a ladder", [[len(got) >= 5]] + sorted({json.dumps([what[1], what[2], *what[4:]]) for what in got}))
    type_in(f"fill {x0 - 8} {y0} {z - 2} {x0 + 8} {y0 + 12} {z + 2} minecraft:air", f"fill {x0 - 8} {y0 - 1} {z - 2} {x0 + 8} {y0 - 1} {z + 2} minecraft:grass_block")
    return out


# ----------------------------------------------------------------------------- diff

SKIP = {"player_info_update", "player_info_remove", "bundle_delimiter"}


def _varint_at(h: str) -> tuple[int, int]:
    raw = bytes.fromhex(h)
    v = shift = i = 0
    while True:
        v |= (raw[i] & 0x7F) << shift
        shift += 7
        i += 1
        if not raw[i - 1] & 0x80:
            return v, i


# What this server tells whoever merely sees an entity of its attributes: the ones a client reads
# of what it sees (entity::kShown, src/entity/attributes.hpp). Vanilla tells every viewer all of
# them; of another's attributes the rest is left out of both recordings, on purpose.
SHOWN = {mc.ATTRIBUTE[k] for k in ("kScale", "kNameTagDistance", "kBelowNameDistance", "kMaxHealth", "kBlockInteractionRange")}


def _attributes(body: str, own: bool) -> str | None:
    """update_attributes behind its entity id, with its attributes in the order of their ids (a
    vanilla server's is that of a set of objects, another every run); None: nothing left to compare."""
    r = mc.Reader(bytes.fromhex(body))
    names = {v: k[1:] for k, v in mc.ATTRIBUTE.items() if k not in ("kCount", "kOperations", "kSuppliers")
             and not k.startswith("kAdd")}
    told = {}
    for _ in range(r.varint()):
        attribute, base = r.varint(), r.f64()
        told[attribute] = (base, [(r.str(), r.f64(), r.varint()) for _ in range(r.varint())])
    r.done()
    kept = {a: v for a, v in told.items() if own or a in SHOWN}
    if not kept:
        return None
    return "; ".join(f"{names[a]} {base!r} {modifiers}" for a, (base, modifiers) in sorted(kept.items()))


def _about_bots(rec: dict, who: str) -> dict[str, list]:
    ids = rec["ids"]
    out = {}
    for st in rec["steps"]:
        rows = []
        for name, h in st.get(who, []):
            if name in SKIP or not h:
                continue
            body = h[2:] if name == "remove_entities" else h  # skip the count of ids
            eid, n = _varint_at(body)
            if eid not in ids.values():
                continue
            rest = body[2 * n:]
            if name == "update_attributes":
                rest = _attributes(rest, eid == ids[who])
                if rest is None:
                    continue
            rows.append((name, ("A" if eid == ids["A"] else "B") + ":" + rest))
        out[st["step"]] = rows
    return out


def diff_heard(ref: list, ours: list) -> int:
    """What A heard of B, line by line, on the one server and on the other: how many steps differ."""
    right = {name: rows for name, rows in ours}
    different = 0
    for name, want in ref:
        got = right.get(name, [])
        print(f"== {name}: {'same' if want == got else 'DIFFERENT'} ({len(want)} / {len(got)} sounds)")
        different += want != got
        for i in range(max(len(want), len(got)) if want != got else 0):
            lhs, rhs = want[i] if i < len(want) else "", got[i] if i < len(got) else ""
            if lhs != rhs:
                print(f" < {lhs}\n > {rhs}")
    return different


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    for who in ("A", "B") if ref["steps"] else ():
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        left, right = _about_bots(ref, who), _about_bots(ours, who)
        for step in left:
            a, b = left[step], right.get(step, [])
            print(f"== {step}: {'same' if a == b else 'DIFFERENT'} ({len(a)} / {len(b)} packets)")
            if a == b:
                continue
            different += 1
            for i in range(max(len(a), len(b))):
                lhs = a[i] if i < len(a) else ("", "")
                rhs = b[i] if i < len(b) else ("", "")
                print(f"   {lhs[0]:21s}{lhs[1][:60]:60s} {' ' if lhs == rhs else '|'} {rhs[0]:21s}{rhs[1][:60]}")
    heard = 0
    if ref["heard"]:
        print(f"################ what A hears of B (left: {path_ref}, right: {path_ours})")
        heard = diff_heard(ref["heard"], ours["heard"])
        print(f"{different} steps of what is seen differ, {heard} of {len(ref['heard'])} of what is heard")
    return heard


def main() -> int:
    if len(sys.argv) >= 4 and sys.argv[1] == "record":
        if len(sys.argv) < 7:
            raise SystemExit("record <port> <out.json> <name A> <name B> <console>: the console keeps the servers in step - compare.py has one")
        only = frozenset(w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[len("--only="):].split(",") if w)
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], only)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":    # (what is seen differs by a merged move now and then: read, not judged)
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
