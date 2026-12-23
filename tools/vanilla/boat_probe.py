#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server show of boats - how one is put down, who sits in it, what breaks it? Record it, on vanilla and on ours,
and diff.

    tools/vanilla/compare.py boat_probe                 # both servers, both recordings, the diff
    tools/vanilla/compare.py boat_probe -k mobs         # only that part: put, seats, chest, mobs, bubbles, hurt, dispense
    boat_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    boat_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode): A watches, B acts. The game stands still (pace.py) but for
the ticks a step asks for. How a boat goes by itself, to the bit, is physics_probe.py's (`--only '^boat_'`); here it is what is
seen of it and of who is about it.

  put       B looks at a pond and at the ground beside it, with boats in its hand: where one comes to lie, how turned; where
            there is no room - another boat, a stone, a pig -, and with its eyes in one; a survivor uses it up.
  seats     B gets in, A behind it; B rows, too far as well; each gets off. A boat with a chest has one seat.
  chest     the screen of a chest boat, who opens it when; what lies there when it is broken; a loot table.
  mobs      a pig and then another get in, a third is pushed off; one that burns goes out in a boat on water, a blaze is dry in it; a creaking, an iron golem and an armor stand do not; none where a
            player sits.
  bubbles   sixty ticks over a column that rises, and over one that pulls down, with a pig in it.
  hurt      a survivor's fist, a creative player's, fire, a cactus, lava, a blast near and far; a named one.
  dispense  a dispenser with a boat before water, over water, before stone and with nothing under it.

What is compared, step by step, of what each bot was told: what appeared and where, what happened in order (sounds, entity events,
level events, who sits where, a screen, a slot, a teleport), where each boat and mob was last said to be, with which data, and
which are gone.

Reading the diff:
  * Use names vanilla has not seen.
  * What a boat drops is thrown about by a draw: an item is its stack and no place.
  * A boat with a player in it ticks once a loop of the server, in a game that stands as well (ServerLevel.tick:
    countPlayerPassengers), and how many loops a step has is each server's own: what counts by those - how often a paddle is
    heard, what is left of a hit - is said once, or left out.
  * Of two animals in a boat, which side one looks to is by its id: a yaw of theirs is told modulo a half turn.
  * A tracker counts loops too: where somebody is is the last that was said of it in a step, if that is new. Of the two players nothing is said:
    where they stand every sixtieth loop tells.
"""
from __future__ import annotations

import json
import math
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from shot_probe import EAST, MOVES, Seen, _data, _ordered  # noqa: E402
from swing_probe import Hands, _sound_names, _stack  # noqa: E402
from mcproto import varint  # noqa: E402

LOGGED = MOVES | {"add_entity", "remove_entities", "set_entity_data", "entity_event", "sound", "level_event", "set_passengers",
                  "move_vehicle", "player_position", "open_screen", "container_set_content", "container_set_slot", "container_close",
                  "damage_event", "disconnect"}
# The entities a recording is about, by type.
KINDS = {mc.ENTITY_TYPE[k]: label for k, label in (
    ("kOakBoat", "boat"), ("kSpruceBoat", "spruce boat"), ("kBambooRaft", "raft"), ("kOakChestBoat", "chest boat"), ("kPig", "pig"), ("kCreaking", "creaking"),
    ("kIronGolem", "golem"), ("kArmorStand", "stand"), ("kBlaze", "blaze"), ("kItem", "item"), ("kPlayer", "player"))}
HEARD = ("entity.boat", "entity.generic", "block.dispenser")
BOATS = [mc.ITEM[k] for k in ("kOakBoat", "kBambooRaft", "kOakChestBoat")]
SNEAKS = 0x20       # ServerboundPlayerInputPacket: Input.FLAG_SHIFT
STILL = 'NoAI:1b,Silent:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'


class Boater(Hands):
    logged = LOGGED

    def shown(self, kind: str, back: int = 0) -> int:
        """The id of the last entity of this kind it was shown - or of the one before that: each server's own."""
        for name, h in reversed(self.log):
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(h))
                eid = r.varint()
                r.take(16)
                if r.varint() == mc.ENTITY_TYPE[kind]:
                    if back == 0:
                        return eid
                    back -= 1
        raise SystemExit(f"{self.name} was shown no {kind}")

    def interact(self, eid: int, sneaks: bool = False) -> None:
        self.c.send("interact", mc.interact(eid, secondary=sneaks))

    def close(self) -> None:
        """The screen that was opened last, by its number: each server's own count."""
        last = next(h for name, h in reversed(self.log) if name == "open_screen")
        self.c.send("container_close", varint(mc.Reader(bytes.fromhex(last)).varint()))

    def sneak(self, down: bool) -> None:
        self.c.send("player_input", bytes([SNEAKS if down else 0]))

    def row(self, x: float, y: float, z: float, yaw: float, left: bool, right: bool) -> None:
        self.c.send("move_vehicle", struct.pack(">dddff?", x, y, z, yaw, 0.0, False))
        self.c.send("paddle_boat", struct.pack(">??", left, right))


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    steps: list[dict] = []
    lock = Lockstep(console_of(console))
    section = ["setup"]     # the part of the script a step belongs to (--only): "setup" is always played
    a = Boater(port, name_a)
    a.begin(lock)
    lock.place((a,), "boat " + name_a + name_b)
    b = Boater(port, name_b)

    def wanted() -> bool:
        return not only or section[0] in only or section[0] == "setup"

    def step(name: str, actions=None, ticks: int = 6, run: int = 0) -> None:
        """`actions`: what is done at the start of which client tick - one callable for tick 0, or {tick: callable}. `run`: then
        the game takes so many ticks."""
        if not wanted():
            return
        if callable(actions):
            actions = {0: actions}
        actions = actions or {}
        mark_a, mark_b = len(a.log), len(b.log)
        for i in range(ticks):
            if i in actions:
                actions[i]()
            for bot in (a, b):
                if bot in lock.bots:
                    bot.tick_end()
            lock.mark()
        lock.sync()
        if run:
            lock.run(run)
            lock.sync()
            for _ in range(24):     # (loops enough for every tracker to have said where its entity is now)
                lock.mark()
        steps.append({"step": name, "part": section[0], "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def join_b():
        b.begin(lock)
        lock.place((b,), "boat " + name_a + name_b)

    lock.console("gamerule minecraft:spawn_mobs false")
    step("B joins", join_b, ticks=20)
    home = tuple(b.pos)

    def at(dx: float, dy: float, dz: float) -> str:
        return f"{home[0] + dx} {home[1] + dy} {home[2] + dz}"

    def cell(dx: int, dy: int, dz: int) -> str:
        return f"{math.floor(home[0]) + dx} {math.floor(home[1]) + dy} {math.floor(home[2]) + dz}"

    def fill(x0: int, y0: int, z0: int, x1: int, y1: int, z1: int, block: str) -> None:
        lock.console(f"fill {cell(x0, y0, z0)} {cell(x1, y1, z1)} minecraft:{block}")

    def summon(what: str, dx: float, dy: float, dz: float, nbt: str = "") -> None:
        lock.console(f"summon {what} {at(dx, dy, dz)} {{Tags:[\"boats\"]{',' + nbt if nbt else ''}}}")

    def clear() -> None:
        lock.console("kill @e[tag=boats]")
        for kind in ("item", "oak_boat", "bamboo_raft"):        # (what B put down has no tag)
            lock.console(f"kill @e[type={kind},x={home[0]},y={home[1]},z={home[2]},distance=..64]")

    def over(what: str, *then) -> None:
        """The end of a part: nothing of it is left, and what died is gone."""
        step(what, lambda: (clear(), *[act() for act in then]), run=24)

    # A pond east of them, two deep in the ground: its water stands 0.889 over y = -1.
    step("a pond", lambda: fill(2, -2, -3, 7, -1, 3, "water"), run=2)
    beside = lambda width, gap: 0.6875 + gap + width / 2       # noqa: E731    (how far from a boat's middle who is that wide is)

    # ---- put down
    section[0] = "put"
    step("B is creative, with boats and a raft; it looks down at the pond, east", lambda: (
        lock.console(f"gamemode creative {name_b}"), b.give(36, "kOakBoat"), b.give(37, "kBambooRaft"), b.select(0),
        lock.console(f"tp {name_a} {at(-1.5, 0, 1.5)}"),    # (with its eyes in A nobody puts a boat down)
        b.look(EAST, 24.0)), ticks=10)
    step("a boat put down", b.use)
    step("...floats", run=200)
    step("another at the same place: no room", b.use)
    step("a pig where one would lie", lambda: (clear(), summon("pig", 3.9, 0, 0, STILL)), run=1)
    step("...no room", b.use)
    step("a stone beside it", lambda: (clear(), lock.console(f"setblock {cell(3, 0, 1)} minecraft:stone")), run=21)
    step("...no room", b.use)
    step("the stone is gone; a boat about B's eyes", lambda: (
        lock.console(f"setblock {cell(3, 0, 1)} minecraft:air"), summon("oak_boat", 0, 1.4, 0, "NoGravity:1b")))
    step("...nothing is put down past it", b.use)
    step("it looks up: nothing there", lambda: (clear(), b.look(EAST, -40.0)))
    step("...", b.use)
    step("on the ground, north", {0: lambda: b.look(180.0, 45.0), 2: b.use}, run=10)
    step("a raft beside it, north-west", {0: lambda: (b.select(1), b.look(125.0, 40.0)), 2: b.use}, run=10)
    step("a survivor", lambda: (clear(), lock.console(f"gamemode survival {name_b}"), b.select(0), b.look(EAST, 24.0)), ticks=10)
    step("...uses one up", b.use)
    step("B is creative again", {0: lambda: (clear(), lock.console(f"gamemode creative {name_b}")),
                                 5: lambda: (b.give(36, None), b.give(37, None))}, ticks=10)

    # ---- who sits in it
    section[0] = "seats"
    step("a boat on the ground, turned a quarter", lambda: summon("oak_boat", 0, 0, 3.0, "Rotation:[90f,0f]"), run=30)
    step("B sneaks, and clicks it: it does not get in", {0: lambda: b.sneak(True), 2: lambda: b.interact(b.shown("kOakBoat"), True)})
    step("B gets in", {0: lambda: b.sneak(False), 2: lambda: b.interact(b.shown("kOakBoat"))}, ticks=10)
    step("A gets in behind it", lambda: a.interact(a.shown("kOakBoat")), ticks=10)
    step("B rows a third of a block west, with the left paddle", lambda: b.row(home[0] - 0.3, home[1], home[2] + 3.0, 80.0, True, False),
         ticks=30)
    step("...with both", lambda: b.row(home[0] - 0.6, home[1], home[2] + 3.0, 80.0, True, True), ticks=30)
    step("...too far: it is told where it is", lambda: b.row(home[0] - 15.0, home[1], home[2] + 3.0, 80.0, True, True))
    step("B gets off: A is in front", lambda: b.sneak(True), ticks=10, run=3)
    step("B lets go of the key; A gets off", {0: lambda: b.sneak(False), 2: lambda: a.sneak(True)}, ticks=10, run=3)
    step("both go back", lambda: (a.sneak(False), lock.console(f"tp {name_a} {at(0, 0, 0)}"), lock.console(f"tp {name_b} {at(0, 0, 0)}")),
         ticks=10)
    over("no boat is left")

    # ---- a chest in it
    section[0] = "chest"
    held = 'Items:[{Slot:0b,id:"minecraft:stone",count:3},{Slot:26b,id:"minecraft:stick",count:7}]'
    step("a boat with a chest", lambda: summon("oak_chest_boat", 0, 0, 3.0, held), run=10)
    step("B sneaks and clicks it: its screen", lambda: b.interact(b.shown("kOakChestBoat"), True), ticks=10)
    step("...closed", b.close)
    step("B gets in", lambda: (b.sneak(False), b.interact(b.shown("kOakChestBoat"))), ticks=10)
    step("A clicks it: there is no room, and it looks into it", lambda: a.interact(a.shown("kOakChestBoat")), ticks=10)
    step("the boat is gone: B is on its feet, the screen shut, and what it held lies there", lambda: (
        lock.console("kill @e[tag=boats]")), ticks=10, run=2)
    step("both go back; one with a loot table", lambda: (
        clear(), lock.console(f"tp {name_a} {at(0, 0, 0)}"), lock.console(f"tp {name_b} {at(0, 0, 0)}"),
        summon("oak_chest_boat", 0, 0, 3.0, 'CustomName:"Argo",LootTable:"minecraft:chests/village/village_plains_house",LootTableSeed:77L')),
         ticks=10, run=10)
    step("...is filled as it is opened", lambda: b.interact(b.shown("kOakChestBoat"), True), ticks=10)
    step("...closed", lambda: (b.close(), b.sneak(False)))
    over("no boat is left")

    # ---- who gets in by itself
    section[0] = "mobs"
    step("a boat on the ground, and one on the pond", lambda: (
        summon("oak_boat", -5, 0, 0, "Rotation:[90f,0f]"), summon("oak_boat", 5.0, -0.4, 0)), run=60)
    step("a pig a quarter of a block off its side", lambda: summon("pig", -5, 0, beside(0.9, 0.25), STILL), run=4)
    step("one within a fifth: it gets in", lambda: summon("pig", -5, 0, -beside(0.9, 0.125), STILL), run=2)
    step("another: both lie across it", lambda: summon("pig", -5 - beside(0.9, 0.125), 0, 0, STILL), run=2)
    step("a third has no room", lambda: summon("pig", -5 + beside(0.9, 0.125), 0, 0, STILL), run=6)
    step("beside the one on the pond a pig that burns, and beside another a blaze; and a blaze in the water", lambda: (
        summon("pig", 5.0, -0.4767, beside(0.9, 0.125), STILL + ",Fire:400s"), summon("spruce_boat", 5.0, -0.4767, -2.0),
        summon("blaze", 5.0 + beside(0.6, 0.125), -0.4767, -2.0, "NoAI:1b,Silent:1b"),
        summon("blaze", 2.5, -0.4767, 2.5, "NoAI:1b,Silent:1b")), run=3)
    step("...ten ticks on", run=10)
    # (#cannot_be_pushed_onto_boats is what swims, and a creaking.)
    step("a boat for a golem, a creaking, a squid and a stand", lambda: (clear(), summon("oak_boat", -5, 0, 0)), run=40)
    step("...who do not get in", lambda: (
        summon("iron_golem", -5 + beside(1.4, 0.125), 0, 0, STILL), summon("creaking", -5, 0, beside(0.9, 0.125), "NoAI:1b,Silent:1b"),
        summon("squid", -5 - beside(0.8, 0.125), 0, 0, "NoAI:1b,Silent:1b"), summon("armor_stand", -5, 0, -beside(0.5, 0.125))), run=6)
    step("a boat that B sits in", lambda: (clear(), summon("oak_boat", 0, 0, 3.0)), run=22)
    step("...", lambda: b.interact(b.shown("kOakBoat")), ticks=10)
    step("a pig at its side stays out", lambda: summon("pig", beside(0.9, 0.125), 0, 3.0, STILL), run=3)
    step("two boats in one another come apart", lambda: (
        clear(), summon("oak_boat", -5.3, 0, 0), summon("oak_boat", -4.7, 0, 0)), ticks=10, run=60)
    step("B goes back", lambda: lock.console(f"tp {name_b} {at(0, 0, 0)}"), ticks=10)
    over("no boat is left")

    # ---- over bubbles
    section[0] = "bubbles"
    for block, how in (("soul_sand", "rise"), ("magma_block", "pull down")):
        step(f"bubbles that {how}", lambda: fill(2, -3, -3, 7, -3, 3, block), run=30)
        step("a boat on them, a pig beside it", lambda: (
            summon("oak_boat", 4.5, -0.4767, 0), summon("pig", 4.5, -0.4767, beside(0.9, 0.1), STILL)), run=1)
        step("...rocks", run=58)
        step("...and goes", run=1)
        step("...three ticks on", run=3)
        step("...forty", run=40)
        over("no boat is left")
    step("dirt under the pond again", lambda: fill(2, -3, -3, 7, -3, 3, "dirt"), run=30)

    # ---- hit and broken
    section[0] = "hurt"
    step("B is a survivor; a named boat", lambda: (
        lock.console(f"gamemode survival {name_b}"), lock.console("difficulty normal"),
        summon("oak_boat", 0, 0, 2.5, 'CustomName:"Argo"')), ticks=10, run=10)
    for n in range(1, 7):       # (a fist that is rested takes one, which counts ten: the fifth in a row is over forty)
        step(f"its fist, {n}", lambda: (b.attack(b.shown("kOakBoat")), b.punch()) if n < 6 else None, ticks=22)
    step("a creative player's: gone at once, and nothing is left", {
        0: lambda: (clear(), lock.console(f"gamemode creative {name_b}"), summon("oak_boat", 0, 0, 2.5)),
        6: lambda: (b.attack(b.shown("kOakBoat")), b.punch())}, ticks=12)
    step("fire", lambda: (fill(-5, -1, 0, -5, -1, 0, "netherrack"), fill(-5, 0, 0, -5, 0, 0, "fire"), summon("oak_boat", -5, 0, 0)), run=1)
    step("...", run=4)
    step("the fire is out; a boat in a cactus' thorns", lambda: (
        clear(), fill(-5, 0, 0, -5, 0, 0, "air"), fill(-5, -1, 0, -5, -1, 0, "sand"), fill(-5, 0, 0, -5, 0, 0, "cactus"),
        summon("oak_boat", -5.5 + 0.05 - 0.6875, 0, 0)), run=1)
    step("...", run=4)
    step("the cactus is gone; lava", lambda: (
        clear(), fill(-5, 0, 0, -5, 0, 0, "air"), fill(-6, -1, -1, -4, -1, 1, "lava"), summon("oak_boat", -5, -0.9, 0)), run=1)
    step("the lava is gone; a boat near TNT and one far", lambda: (
        clear(), fill(-6, -1, -1, -4, -1, 1, "stone"), summon("oak_boat", -7.0, 0, -8.0), summon("oak_boat", -1.5, 0, -8.0)), run=10)
    step("...it goes off", lambda: summon("tnt", -9.0, 0, -8.0, "fuse:1s"), run=1)
    step("...", run=40)
    over("no boat is left", lambda: lock.console("difficulty peaceful"))

    # ---- out of a dispenser
    section[0] = "dispense"

    def dispenses(what: str, front: str, below: str, facing: str = "east", stack: str = 'id:"minecraft:oak_boat",count:1') -> None:
        ahead = {"east": (1, 0), "west": (-1, 0), "south": (0, 1), "north": (0, -1)}[facing]
        step(what, lambda: (
            clear(), fill(-6, 0, 6, -6, 1, 6, "air"), fill(-6 + ahead[0], -1, 6 + ahead[1], -6 + ahead[0], -1, 6 + ahead[1], below),
            fill(-6 + ahead[0], 0, 6 + ahead[1], -6 + ahead[0], 0, 6 + ahead[1], front),
            lock.console(f"setblock {cell(-6, 0, 6)} minecraft:dispenser[facing={facing}]{{Items:[{{Slot:0b,{stack}}}]}}"),
            lock.console(f"setblock {cell(-6, 1, 6)} minecraft:redstone_block")), run=4)
        step("...and is taken away", lambda: (
            clear(), fill(-6, 0, 6, -6, 1, 6, "air"), fill(-6 + ahead[0], 0, 6 + ahead[1], -6 + ahead[0], 0, 6 + ahead[1], "air"),
            fill(-6 + ahead[0], -1, 6 + ahead[1], -6 + ahead[0], -1, 6 + ahead[1], "stone")), run=2)

    for facing in ("east", "west", "south", "north"):
        dispenses(f"over water, {facing}", "air", "water", facing)
    dispenses("in water, named", "water", "stone",
              stack='id:"minecraft:oak_boat",count:1,components:{"minecraft:custom_name":"Argo"}')
    dispenses("on stone: dropped", "air", "stone")
    dispenses("with grass before it, over water: dropped", "short_grass", "grass_block")
    over("the pond is filled in", lambda: fill(2, -2, -3, 7, -1, 3, "dirt"))

    lock.close()
    with open(out_path, "w") as f:
        json.dump({"ids": {"A": a.entity_id, "B": b.entity_id}, "home": home, "steps": steps}, f, indent=1)
    a.c.close()
    b.c.close()
    print(f"wrote {out_path}: A is entity {a.entity_id}, B is {b.entity_id}")


# ----------------------------------------------------------------------------- diff

def _normalise(rec: dict, who: str) -> dict[str, list]:
    own = rec["ids"][who]
    names = {rec["ids"]["A"]: "A", rec["ids"]["B"]: "B"}
    hx, hy, hz = rec["home"]
    sounds = _sound_names()
    seen = Seen(own)
    riders: dict = {}       # who sits on whom, as it was last told
    counts: dict = {}
    said: dict = {}         # what was last said of each: said again it is no news (every sixtieth loop a tracker does)
    rowed: set = set()
    out: dict = {}
    hull, bubble = mc.BOAT_DATA["kIdDamage"], mc.BOAT_DATA["kIdBubbleTime"]

    def rel(pos) -> str:
        """As near as a move says it: in 4096ths of a block (VecDeltaCodec)."""
        return "(" + ", ".join(f"{mc.java_round((p - h) * 4096.0) / 4096.0:g}" for p, h in zip(pos, (hx, hy, hz))) + ")"

    def about(pos) -> str:
        """...and as near as a tracker cares to say it, which passes over a move of less than a three hundredth of a block."""
        return "(" + ", ".join(f"{round(p - h, 2) + 0.0:g}" for p, h in zip(pos, (hx, hy, hz))) + ")"

    def near(x: float, z: float) -> bool:
        return abs(x - hx) <= 48 and abs(z - hz) <= 48

    for n, st in enumerate(rec["steps"]):
        appeared, happened, touched, gone, new = [], [], set(), [], set()
        for name, h in st.get(who, []):
            r = mc.Reader(bytes.fromhex(h))
            if name == "add_entity":
                eid = r.varint()
                r.take(16)
                kind = r.varint()
                x, _, z = r.f64(), r.f64(), r.f64()
                if kind not in KINDS or not (near(x, z) or eid in names):
                    continue
                if eid not in names:
                    counts[kind] = counts.get(kind, 0) + 1
                    names[eid] = f"{KINDS[kind]} {counts[kind]}"
                seen.apply(name, mc.Reader(bytes.fromhex(h)))
                new.add(eid)
                e = seen.entities[eid]
                if KINDS[kind] not in ("player", "item"):
                    appeared.append(("add_entity", f"{names[eid]} at {rel(e.pos)} moving {e.velocity!r} turned {e.yaw:g} {e.pitch:g}"))
                touched.add(eid)
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if eid in seen.entities:
                        del seen.entities[eid]
                        # (What is dropped and taken away in one go vanilla shows for that moment, and we do not.)
                        if names[eid] not in ("A", "B") and not (names[eid].startswith("item") and (st["part"] == "hurt" or eid in new)):
                            gone.append(("remove_entities", names[eid].rstrip(" 0123456789") if names[eid].startswith("item") else names[eid]))
                        touched.discard(eid)
                        riders.pop(eid, None)
                        said.pop(eid, None)
                        names.pop(eid)
            elif name == "set_passengers":
                eid, on = r.varint(), [r.varint() for _ in range(r.varint())]
                if eid in names:
                    riders[eid] = on
                    happened.append((name, f"{names[eid]}: {[names.get(i, '?') for i in on]}"))
            elif name in mc.ENTITY_PACKETS:
                eid = r.i32() if name == "entity_event" else r.varint()
                if eid not in seen.entities or names[eid] in ("A", "B"):
                    continue
                seen.apply(name, mc.Reader(bytes.fromhex(h)))
                touched.add(eid)
                if name == "entity_event":
                    happened.append((name, f"{names[eid]} {seen.entity_log[-1][2]}"))
            elif name == "move_vehicle":
                happened.append((name, f"{rel((r.f64(), r.f64(), r.f64()))} turned {r.f32():g} {r.f32():g}"))
            elif name == "damage_event":
                eid, kind = r.varint(), r.varint()
                if eid in names:
                    happened.append((name, f"{names[eid]} type {kind}"))
            elif name == "sound":
                holder, source = r.varint(), r.varint()
                x, _, z = r.i32() / 8.0, r.i32() / 8.0, r.i32() / 8.0
                event = sounds.get(holder - 1, str(holder - 1))
                row = (name, f"{event} source {source} volume {r.f32():g}")
                if near(x, z) and event.startswith(HEARD) and row not in happened and row not in rowed:
                    happened.append(row)
                    if event.startswith("entity.boat.paddle"):      # (every sixteenth loop: said once, and that is all)
                        rowed.add(row)
            elif name == "level_event":
                kind = r.i32()
                pos = mc.unpack_block_pos(r.u64())
                if near(pos[0], pos[2]):
                    happened.append((name, f"{kind} at {rel(pos)} data {r.i32()}"))
            elif name == "player_position":
                r.varint()
                pos = (r.f64(), r.f64(), r.f64())
                delta, rot = (r.f64(), r.f64(), r.f64()), (r.f32(), r.f32())
                if n > 0:
                    happened.append((name, f"{rel(pos)} moving {delta} turned {rot} relative {r.i32():#x}"))
            elif name == "open_screen":
                r.varint()      # (its number: each server's own count)
                kind = r.varint()
                # (Its title names the entity, by its UUID: as a click's text, and as what a hover shows.)
                happened.append((name, f"type {kind} {re.sub('0024(3[0-9]|6[1-6]|2d){36}|7575696400000004.{32}', '(a UUID)', h[4:])}"))
            elif name == "container_close":
                happened.append((name, ""))
            elif name in ("container_set_content", "container_set_slot") and st["part"] in ("put", "chest"):
                r.varint(), r.varint()
                if name == "container_set_content":
                    stacks = [mc.read_item(r) for _ in range(r.varint())]
                    happened.append((name, f"{ {i: _ordered(_stack(s)) for i, s in enumerate(stacks) if s is not None} }"))
                else:
                    slot = r.i16()
                    happened.append((name, f"slot {slot}: {_ordered(_stack(mc.read_item(r)))}"))
            elif name == "disconnect":
                happened.append((name, h[:40]))
        last = []
        items = []
        # (What a boat with a player in it pushes is pushed in every loop.)
        by_loops = any(names.get(i) in ("A", "B") for on in riders.values() for i in on)
        for eid in sorted(touched, key=lambda i: names[i]):
            e = seen.entities[eid]
            if names[eid] in ("A", "B"):
                continue
            if names[eid].startswith("item"):
                # (A blast throws the ground about, by a draw.)
                if st["part"] == "hurt" and (e.data.get(mc.ITEM_DATA["kItem"], (0, None))[1] or (0,))[0] not in BOATS:
                    continue
                row = f"item {_data({k: v for k, v in e.data.items() if k == mc.ITEM_DATA['kItem']})}"
                if said.get(eid) != row:
                    items.append(("told", row))
                said[eid] = row
                continue
            aboard = next((v for v, on in riders.items() if eid in on), None)
            yaw = e.yaw % 180 if aboard is not None and len(riders[aboard]) > 1 else e.yaw % 360
            # (Who sits on something is told how it is turned, and no place. A player's boat forgets a hit by loops.)
            # (How fast something goes is told when it differs by a three thousandth from what was told last, which hangs on the loop.)
            speed = "(" + ", ".join(f"{round(v, 2) + 0.0:g}" for v in e.velocity) + ")"
            where = "aboard" if aboard is not None else f"at {about(e.pos)}" + ("" if by_loops else f" moving {speed}")
            players = any(names.get(i, "").startswith(("A", "B")) for i in riders.get(eid, []))
            data = {k: v for k, v in e.data.items() if k >= mc.BOAT_DATA["kIdHurt"] and not (players and k <= hull)
                    } if "boat" in names[eid] or "raft" in names[eid] else {}
            data = {k: v for k, v in data.items() if v[1] or k in (hull, bubble)}     # (what is as it is made need not be said)
            burns = " burning" if e.data.get(mc.DATA["kSharedFlags"], (0, 0))[1] & 1 else ""
            row = f"{names[eid]}{burns} {where} turned {yaw:g} data {_data(data)}"
            if (re.sub(r" moving \(.*?\)", "", said.get(eid, "")) if by_loops else said.get(eid)) != row:
                last.append(("told", row))
            said[eid] = row
        out[f"{n}. {st['step']}"] = appeared + happened + last + sorted(items) + sorted(gone)
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    for who in ("A", "B"):
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        left, right = _normalise(ref, who), _normalise(ours, who)
        for step in left:
            x, y = left[step], right.get(step, [])
            print(f"== {step}: {'same' if x == y else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
            if x == y:
                continue
            different += 1
            for i in range(max(len(x), len(y))):
                lhs = x[i] if i < len(x) else ("", "")
                rhs = y[i] if i < len(y) else ("", "")
                if lhs == rhs:
                    print(f"   {lhs[0]:19s}{lhs[1]}")
                else:
                    print(f" < {lhs[0]:19s}{lhs[1]}\n > {rhs[0]:19s}{rhs[1]}")
    print(f"{different} steps differ")
    return different


def main() -> int:
    if len(sys.argv) >= 7 and sys.argv[1] == "record":
        only = {w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[len("--only="):].split(",") if w}
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], only)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":    # (compare.py says --only= here too: the steps are the recording's)
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
