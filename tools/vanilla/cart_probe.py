#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server make of carts - how one is put down, what each of the seven does, who gets into one, what breaks it? Record it,
on vanilla and on ours, and diff.

    tools/vanilla/compare.py cart_probe               # both servers, both recordings, the diff
    tools/vanilla/compare.py cart_probe -k tnt        # only that part: put, activated, pushed, rides, chests, furnace, tnt, command,
                                                      # spawner, hurt, dispense
    cart_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    cart_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode): A watches, B acts, and is an operator who asks for the tag of
each cart (`/data get entity`) when a step is over: where it is, how fast, and all it keeps, to the last bit. The game stands still
(pace.py) but for the ticks a step asks for. How a cart runs, bit for bit, is physics_probe.py's (`--only '^cart_'`), what it does to
rails and hoppers block_probe.py's (`-k carts`).

  put        B puts one of each kind on a rail and on a slope, clicks the ground with one, names one; the middle click.
  activated  each kind on an activator rail with a signal, and without.
  pushed     one that runs into another, into a pig (it gets in), into a golem and a player's bot; a full one takes in nobody.
  rides      B gets in, A does not, B is taken along by a push, gets off; an activator rail shakes B out; a longer way, for what
             the client of whoever sits in one is told of it and of themself.
  chests     the screen of one with a chest and one with a hopper; a loot table; what lies there when one is broken.
  furnace    coal, and what is no coal; how far it goes; when it goes out.
  tnt        lit by a rail and by fire; three blocks down; a burning arrow.
  command    its screen's packet, its command, what it was told, a comparator.
  spawner    a pig where its tag puts it.
  hurt       a survivor's fist, a creative player's, a cactus, lava; what is left of one with a command block.
  dispense   a dispenser before a rail, a slope, an edge with a rail under it, and before nothing.

What is compared, step by step: what appeared and where, entity events, who sits on whom, screens, sounds of carts and TNT, the data
each cart is shown with, what has gone - and the answers to the questions. Reading the diff:
  * Use names vanilla has not seen.
  * UUIDs are cut, and the time in front of what a command block was told.
  * A cart with a player in it ticks once a loop of the server in a game that stands, too: where it is then is said of neither.
  * Which way a mob out of a spawner looks is a draw, and is not compared.
  * What falls out of a chest and what a blast throws is thrown by a draw: an item is its stack, of a blast it is nothing.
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
from shot_probe import MOVES, Seen, _data, _ordered  # noqa: E402
from swing_probe import Hands, _sound_names, _stack  # noqa: E402
from mcproto import varint  # noqa: E402

CARTS = {"kMinecart": "cart", "kChestMinecart": "chest cart", "kHopperMinecart": "hopper cart", "kFurnaceMinecart": "furnace cart",
         "kTntMinecart": "tnt cart", "kCommandBlockMinecart": "command cart", "kSpawnerMinecart": "spawner cart"}
KINDS = {mc.ENTITY_TYPE[k]: label for k, label in (*CARTS.items(), ("kPig", "pig"), ("kIronGolem", "golem"), ("kItem", "item"),
                                                   ("kPlayer", "player"))}
LOGGED = MOVES | {"add_entity", "remove_entities", "player_position", "move_vehicle", "set_camera", "set_entity_data", "entity_event", "sound", "set_passengers", "open_screen",
                  "container_set_content", "container_close", "explode", "system_chat", "disconnect", "set_player_inventory",
                  "container_set_slot"}
HEARD = ("entity.tnt", "entity.minecart", "entity.generic.burn", "entity.generic.explode", "block.dispenser")
STILL = 'NoAI:1b,Silent:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
SNEAKS = 0x20       # ServerboundPlayerInputPacket: Input.FLAG_SHIFT
TIME = re.compile(r"\[\d\d:\d\d:\d\d\]")     # (BaseCommandBlock.CommandSource.sendSystemMessage puts it before what it is told)
WHOSE = re.compile(r"[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}|(?<='uuid': )\([^)]*\)|(?<='uuid', )\[[^\]]*\]")    # (a UUID, both ways)


def _bare(text: str) -> str:
    """...without what is each server's own: the hour, and who somebody is."""
    return WHOSE.sub("[uuid]", TIME.sub("[time]", text))


class Carter(Hands):
    logged = LOGGED

    def shown(self, kind: str) -> int:
        """The id of the last entity of this kind it was shown: each server's own."""
        for name, h in reversed(self.log):
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(h))
                eid = r.varint()
                r.take(16)
                if r.varint() == mc.ENTITY_TYPE[kind]:
                    return eid
        raise SystemExit(f"{self.name} was shown no {kind}")

    def interact(self, eid: int, sneaks: bool = False) -> None:
        self.c.send("interact", mc.interact(eid, secondary=sneaks))

    def close(self) -> None:
        last = next(h for name, h in reversed(self.log) if name == "open_screen")
        self.c.send("container_close", varint(mc.Reader(bytes.fromhex(last)).varint()))

    def look(self, yaw: float, pitch: float) -> None:
        self.c.send("move_player_rot", struct.pack(">ffB", yaw, pitch, 0))

    def keys(self, flags: int) -> None:
        self.c.send("player_input", bytes([flags]))

    def say(self, command: str) -> None:
        self.c.send("chat_command", mc.mc_str(command))


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    steps: list[dict] = []
    lock = Lockstep(console_of(console))
    section = ["setup"]     # the part of the script a step belongs to (--only): "setup" is always played
    a, b = Carter(port, name_a), Carter(port, name_b)
    a.begin(lock)
    lock.place((a,), "cart " + name_a + name_b)

    def step(name: str, actions=None, ticks: int = 6, run: int = 0, asks: tuple = ()) -> None:
        """`actions`: what is done at the start of which client tick - one callable for tick 0, or {tick: callable}. `run`: then
        the game takes so many ticks. `asks`: then B asks for the tag of the one there is of each of these types."""
        if only and section[0] not in only and section[0] != "setup":
            return
        actions = {0: actions} if callable(actions) else actions or {}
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
        for kind in asks:
            b.say(f"data get entity @e[type={kind},limit=1,sort=nearest]")
            lock.mark()
            lock.sync()
        steps.append({"step": name, "part": section[0], "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def join_b():
        b.begin(lock)
        lock.place((b,), "cart " + name_a + name_b)

    lock.console("gamerule minecraft:spawn_mobs false")
    lock.console("gamerule minecraft:command_block_output false")
    step("B joins", join_b, ticks=20)
    step("...an operator, and creative", lambda: (lock.console(f"op {name_b}"), lock.console(f"gamemode creative {name_b}")), ticks=10)
    home = tuple(b.pos)

    def at(dx: float, dy: float, dz: float) -> str:
        return f"{math.floor(home[0]) + 0.5 + dx} {math.floor(home[1]) + dy} {math.floor(home[2]) + 0.5 + dz}"

    def block(dx: int, dy: int, dz: int) -> tuple:
        return math.floor(home[0]) + dx, math.floor(home[1]) + dy, math.floor(home[2]) + dz

    def cell(*pos) -> str:
        return " ".join(map(str, block(*pos)))

    def put(pos: tuple, what: str) -> None:
        lock.console(f"setblock {cell(*pos)} minecraft:{what}")

    def rails(x0: int, x1: int, z: int = 3, what: str = "rail") -> None:
        for x in range(x0, x1 + 1):
            put((x, 0, z), f"{what}[shape=east_west]")

    def cart(kind: str, dx: float, dz: float = 3, nbt: str = "", dy: float = 0.0625) -> None:
        lock.console(f"summon {kind} {at(dx, dy, dz)} {{Tags:[\"carts\"]{',' + nbt if nbt else ''}}}")

    def mob(kind: str, dx: float, dz: float = 3) -> None:
        lock.console(f"summon {kind} {at(dx, 0, dz)} {{Tags:[\"carts\"],{STILL}}}")

    def clear() -> None:
        lock.console("kill @e[tag=carts]")
        for kind in ("item", *(k for k in ("minecart", "chest_minecart", "hopper_minecart", "furnace_minecart", "tnt_minecart",
                                           "command_block_minecart"))):    # (what B and a dispenser put down has no tag)
            lock.console(f"kill @e[type={kind},x={home[0]},y={home[1]},z={home[2]},distance=..64]")

    def over(*then) -> None:
        """The end of a part: nothing of it is left."""
        step("all of it is gone", lambda: (
            clear(), lock.console(f"fill {cell(-9, 0, 2)} {cell(9, 6, 9)} minecraft:air"),
            lock.console(f"fill {cell(-9, -1, 2)} {cell(9, -1, 9)} minecraft:grass_block"), *[act() for act in then]), run=24)

    # ---- put down
    section[0] = "put"
    items = ("kMinecart", "kChestMinecart", "kHopperMinecart", "kFurnaceMinecart", "kTntMinecart", "kCommandBlockMinecart")
    kinds = tuple(k for k in ("minecart", "chest_minecart", "hopper_minecart", "furnace_minecart", "tnt_minecart", "command_block_minecart"))
    step("six carts in B's hand, six rails", lambda: (
        [b.give(36 + i, item, 1) for i, item in enumerate(items)], [put((x, 0, 3), "rail[shape=east_west]") for x in (-3, -1, 1, 3)],
        [put((x, 0, 4), "rail[shape=north_south]") for x in (-2, 2)]), ticks=10)
    spots = [(-3, 0, 3), (-1, 0, 3), (1, 0, 3), (3, 0, 3), (-2, 0, 4), (2, 0, 4)]
    step("each on a rail", {2 * i: (lambda i=i: (b.select(i), b.use_on(block(*spots[i])))) for i in range(6)}, ticks=14, asks=kinds)
    step("...after a tick", run=1, asks=kinds)
    step("the first on the ground: nothing", lambda: (b.select(0), b.use_on(block(0, -1, 2))))
    step("a slope", lambda: (clear(), put((1, 0, 3), "stone"), put((1, 1, 3), "rail[shape=east_west]"),
                             put((0, 0, 3), "rail[shape=ascending_east]")), run=2)
    step("...one on it", lambda: b.use_on(block(0, 0, 3)), asks=("minecart",))
    step("...rolls", run=5, asks=("minecart",))
    over(lambda: [b.give(36 + i, None) for i in range(6)])

    # ---- what an activator rail does to each
    section[0] = "activated"
    for on in (True, False):
        step(f"activator rails, {'with' if on else 'without'} a signal", lambda: [
            (put((x, -1, 3), "redstone_block" if on else "stone"), put((x, 0, 3), "activator_rail[shape=east_west]")) for x in (-6, -3, 0, 3, 6)],
             run=2)
        step("a plain cart, one with a hopper, a furnace, a chest, a command block on them", lambda: (
            cart("minecart", -6), cart("hopper_minecart", -3), cart("furnace_minecart", 0), cart("chest_minecart", 3),
            cart("command_block_minecart", 6, nbt='Command:"nothing of the kind"')), run=1, asks=kinds[:4])
        step("...three ticks on", run=3, asks=("minecart", "command_block_minecart"))
        step("...ten ticks on", run=10, asks=("minecart", "command_block_minecart"))
        over()

    # ---- who is in its way
    section[0] = "pushed"
    step("rails", lambda: rails(-7, 7), run=2)
    step("a cart that runs, and one in its way", lambda: (cart("minecart", -6, nbt="Motion:[0.35d,0d,0d]"), cart("chest_minecart", -4)), run=3)
    for _ in range(4):
        step("...on", run=3, asks=("minecart", "chest_minecart"))
    step("a pig in the way of a plain one, that comes near enough", lambda: (
        clear(), mob("pig", -4), cart("minecart", -5.65, nbt="Motion:[0.3d,0d,0d]")), run=2, asks=("minecart",))
    step("...is taken along", run=10, asks=("minecart",))
    step("a pig in the way of one that comes too fast", lambda: (clear(), mob("pig", -4), cart("minecart", -6, nbt="Motion:[0.38d,0d,0d]")),
         run=6, asks=("minecart", "pig"))
    step("a pig in the way of one with a chest", lambda: (clear(), mob("pig", -4), cart("chest_minecart", -5.65, nbt="Motion:[0.3d,0d,0d]")),
         run=6, asks=("chest_minecart", "pig"))
    step("a golem in the way of a plain one", lambda: (clear(), mob("iron_golem", -4), cart("minecart", -5.9, nbt="Motion:[0.3d,0d,0d]")),
         run=6, asks=("minecart", "iron_golem"))
    step("one with a furnace that runs into a plain one", lambda: (
        clear(), cart("furnace_minecart", -6, nbt="Fuel:3000s,PushX:1d,PushZ:0d"), cart("minecart", -4)), run=20, asks=("furnace_minecart", "minecart"))
    over()

    # ---- a player in it
    section[0] = "rides"
    step("rails, and a cart", lambda: (rails(-7, 7), cart("minecart", 0)), run=2)
    step("B sneaks, and clicks it", {0: lambda: b.keys(SNEAKS), 2: lambda: b.interact(b.shown("kMinecart"), True)})
    step("B gets in", {0: lambda: b.keys(0), 2: lambda: b.interact(b.shown("kMinecart"))}, ticks=10)
    step("A clicks it: there is no room", lambda: a.interact(a.shown("kMinecart")), ticks=10)
    step("a push: B goes along", lambda: cart("minecart", -2, nbt="Motion:[0.35d,0d,0d]"), run=12)
    for _ in range(3):
        step("...on", run=6)
    step("B gets off", lambda: b.keys(SNEAKS), ticks=10, run=2)
    step("B goes back; an activator rail with a signal under a cart", lambda: (
        b.keys(0), clear(), lock.console(f"tp {name_b} {at(0, 0, 0)}"), put((0, -1, 3), "redstone_block"),
        put((0, 0, 3), "activator_rail[shape=east_west]"), cart("minecart", 0)), ticks=10)
    step("B gets in, and is shaken out", lambda: b.interact(b.shown("kMinecart")), ticks=10, run=2)
    step("B goes back", lambda: lock.console(f"tp {name_b} {at(0, 0, 0)}"), ticks=10)
    # How a client that sits in one is told of its way: along powered rails, round a bend, and into a wall.
    step("powered rails, a bend, and a cart", lambda: (
        clear(), put((0, -1, 3), "grass_block"), rails(-6, 6), rails(-8, 0, what="powered_rail"), put((7, 0, 3), "rail[shape=south_west]"),
        [put((7, 0, z), "rail[shape=north_south]") for z in range(4, 9)], put((7, 0, 9), "stone"), put((-9, 0, 3), "stone"),
        cart("minecart", -8), lock.console(f"tp {name_b} {at(-7, 0, 1)}")), ticks=10, run=2)
    step("B gets in", lambda: b.interact(b.shown("kMinecart")), ticks=10)
    step("a signal under the rails: B is taken all the way, and looks about", {
        0: lambda: lock.console(f"fill {cell(-8, -1, 3)} {cell(-1, -1, 3)} minecraft:redstone_block"),
        **{n: (lambda n=n: b.look(20.0 * n, 5.0)) for n in range(1, 30)}}, ticks=30, run=200)
    step("B gets off", lambda: b.keys(SNEAKS), ticks=10, run=2, asks=("minecart",))
    step("B goes back", lambda: (b.keys(0), lock.console(f"tp {name_b} {at(0, 0, 0)}")), ticks=10)
    over()

    # ---- behind a screen
    section[0] = "chests"
    held = 'Items:[{Slot:0b,id:"minecraft:stone",count:3},{Slot:4b,id:"minecraft:stick",count:7}]'
    step("a cart with a chest, and one with a hopper that is shut", lambda: (
        put((-2, 0, 3), "rail[shape=east_west]"), put((2, 0, 3), "rail[shape=east_west]"), cart("chest_minecart", -2, nbt=held),
        cart("hopper_minecart", 2, nbt="Enabled:0b," + held)), run=2)
    step("B looks into the chest", lambda: b.interact(b.shown("kChestMinecart")), ticks=10)
    step("...closes it", b.close)
    step("...into the hopper", lambda: b.interact(b.shown("kHopperMinecart")), ticks=10)
    step("...closes it, and breaks both: what they held lies there", {
        0: b.close, 2: lambda: (b.attack(b.shown("kChestMinecart")), b.attack(b.shown("kHopperMinecart")))}, ticks=10, run=1)
    step("one with a loot table", lambda: (clear(), cart("chest_minecart", -2, nbt='LootTable:"minecraft:chests/abandoned_mineshaft",LootTableSeed:77L')),
         run=2, asks=("chest_minecart",))
    step("...is filled as it is opened", lambda: b.interact(b.shown("kChestMinecart")), ticks=10, asks=("chest_minecart",))
    step("...closed", b.close)
    over()

    # ---- stoked
    section[0] = "furnace"
    step("rails, a cart with a furnace; a stick and coal in B's hand", lambda: (
        rails(-8, 8), cart("furnace_minecart", -1), b.give(36, "kStick", 1), b.give(37, "kCoal", 64)), run=2)
    step("the stick: nothing", {0: lambda: b.select(0), 2: lambda: b.interact(b.shown("kFurnaceMinecart"))}, asks=("furnace_minecart",))
    step("the coal", {0: lambda: b.select(1), 2: lambda: b.interact(b.shown("kFurnaceMinecart"))}, asks=("furnace_minecart",))
    for n in (1, 1, 5, 20):
        step(f"...{n} ticks on", run=n, asks=("furnace_minecart",))
    step("one that has two ticks of it left", lambda: (clear(), cart("furnace_minecart", 0, nbt="Fuel:2s,PushX:0.5d,PushZ:0.25d")), run=1,
         asks=("furnace_minecart",))
    step("...one", run=1, asks=("furnace_minecart",))
    step("...none", run=1, asks=("furnace_minecart",))
    over(lambda: (b.give(36, None), b.give(37, None)))

    # ---- TNT (what a blast takes and throws is a draw: only that it went off, and when)
    section[0] = "tnt"
    lit = lambda: (put((6, -1, 6), "redstone_block"), put((6, 0, 6), "activator_rail[shape=east_west]"))   # noqa: E731
    step("an activator rail lights one", lambda: (lit(), cart("tnt_minecart", 6, 6)), run=1, asks=("tnt_minecart",))
    step("...seventy-nine ticks", run=79, asks=("tnt_minecart",))
    step("...and one", run=1)
    step("fire under another: it is lit, and does not break", lambda: (
        clear(), put((6, -1, 6), "netherrack"), put((6, 0, 6), "fire"), cart("tnt_minecart", 6, 6, dy=0)), run=1)
    step("...goes off", run=45)
    step("one a block over the ground, and one of three blocks and more", lambda: (
        clear(), lock.console(f"fill {cell(2, -1, 2)} {cell(9, -1, 9)} minecraft:stone"), cart("tnt_minecart", 4, 6, dy=1.0),
        cart("tnt_minecart", 8, 6, dy=20.0)), run=8, asks=("tnt_minecart",))
    step("...lands", run=40)
    step("a burning arrow", lambda: (clear(), lock.console(f"fill {cell(2, -1, 2)} {cell(9, -1, 9)} minecraft:stone"), cart("tnt_minecart", 6, 6, dy=0),
                                     lock.console(f"summon arrow {at(3, 0.3, 6)} {{Tags:[\"carts\"],Motion:[1.5d,0d,0d],Fire:200s}}")), run=6)
    over()

    # ---- commands
    section[0] = "command"

    def tells(command: str, track: bool) -> None:
        b.c.send("set_command_minecart", varint(b.shown("kCommandBlockMinecart")) + mc.mc_str(command) + bytes([track]))

    step("a cart with a command block on an activator rail without a signal", lambda: (
        put((0, 0, 3), "activator_rail[shape=east_west]"), cart("command_block_minecart", 0)), run=6, asks=("command_block_minecart",))
    step("B clicks it, and says what it is to do", {
        0: lambda: b.interact(b.shown("kCommandBlockMinecart")), 2: lambda: tells("setblock ~ ~3 ~ stone", True)}, asks=("command_block_minecart",))
    step("a signal", lambda: put((0, -1, 3), "redstone_block"), run=1, asks=("command_block_minecart",))
    step("...four ticks on", run=4, asks=("command_block_minecart",))
    step("it is to say who it is, and to keep nothing of it", lambda: tells("data get entity @s Tags", False), asks=("command_block_minecart",))
    step("...", run=5, asks=("command_block_minecart",))
    step("...and to keep it", lambda: tells("data get entity @s Tags", True), run=5, asks=("command_block_minecart",))
    step("...and to be gone", lambda: tells("kill @s", True), run=5)
    over()

    # ---- spawners
    section[0] = "spawner"
    pig = ('Delay:2s,MinSpawnDelay:400s,MaxSpawnDelay:400s,SpawnCount:1s,SpawnData:{entity:{id:"minecraft:pig",NoAI:1b,Silent:1b,Tags:["carts"],'
           'Pos:[%s]},custom_spawn_rules:{}}')
    step("a cart with a spawner", lambda: (
        put((0, 0, 3), "rail[shape=east_west]"), cart("spawner_minecart", 0, nbt=pig % ",".join(f"{v}d" for v in at(3, 0, 5).split()))),
         run=2, asks=("spawner_minecart",))
    step("...makes a pig", run=1, asks=("spawner_minecart",))
    step("...and waits", run=5, asks=("spawner_minecart",))
    over()

    # ---- hit and broken
    section[0] = "hurt"
    step("B is a survivor; a named cart", lambda: (
        lock.console(f"gamemode survival {name_b}"), cart("minecart", 0, 2.5, 'CustomName:"Kart"', 0)), ticks=10, run=10)
    for n in range(1, 7):
        step(f"its fist, {n}", lambda: (b.attack(b.shown("kMinecart")), b.punch()) if n < 6 else None, ticks=22)
    step("one with a command block", lambda: (clear(), cart("command_block_minecart", 0, 2.5, dy=0)), ticks=10, run=10)
    for n in range(1, 7):
        step(f"...its fist, {n}", lambda: (b.attack(b.shown("kCommandBlockMinecart")), b.punch()) if n < 6 else None, ticks=22)
    step("a creative player's: gone at once, and nothing is left", {
        0: lambda: (clear(), lock.console(f"gamemode creative {name_b}"), cart("minecart", 0, 2.5, dy=0)),
        6: lambda: (b.attack(b.shown("kMinecart")), b.punch())}, ticks=12)
    step("a cactus", lambda: (put((-5, -1, 5), "sand"), put((-5, 0, 5), "cactus"), cart("minecart", -5, 5, dy=0.95)), run=1, asks=("minecart",))
    step("...", run=3)
    step("lava", lambda: (clear(), put((-5, 0, 5), "air"), put((-5, -1, 5), "lava"), cart("minecart", -5, 5, dy=-0.9)), run=1)
    step("...", run=2)
    over()

    # ---- out of a dispenser
    section[0] = "dispense"

    def dispenses(what: str, blocks: tuple, facing: str = "east", y: int = 0) -> None:
        step(what, lambda: (
            clear(), *[put(pos, state) for pos, state in blocks],
            put((-2, y, 5), f'dispenser[facing={facing}]{{Items:[{{Slot:0b,id:"minecraft:chest_minecart",count:1}}]}}'),
            put((-3, y, 5), "redstone_block")), run=4, asks=("chest_minecart",) if blocks else ())
        step("...is taken away", lambda: (clear(), lock.console(f"fill {cell(-4, 0, 4)} {cell(2, 3, 6)} minecraft:air")), run=2)

    dispenses("before a rail", (((-1, 0, 5), "rail[shape=east_west]"),))
    dispenses("before a slope", (((0, 0, 5), "stone"), ((-1, 0, 5), "rail[shape=ascending_east]")))
    dispenses("over an edge, a rail below", (((-1, 0, 5), "rail[shape=east_west]"),), y=1)
    dispenses("over an edge, a slope below", (((0, 0, 5), "stone"), ((-1, 0, 5), "rail[shape=ascending_east]")), y=1)
    dispenses("down onto one", (((-2, 0, 5), "rail[shape=east_west]"),), facing="down", y=1)
    dispenses("before nothing: dropped", ())
    over()

    lock.console(f"deop {name_b}")
    lock.console("gamerule minecraft:command_block_output true")
    lock.sync()
    lock.close()
    with open(out_path, "w") as f:
        json.dump({"ids": {"A": a.entity_id, "B": b.entity_id}, "home": home, "steps": steps}, f, indent=1)
    a.c.close()
    b.c.close()
    print(f"wrote {out_path}: A is entity {a.entity_id}, B is {b.entity_id}")


# ----------------------------------------------------------------------------- diff

def _text(c) -> str:
    """Component.getString, of what a tag's answer is made of."""
    if isinstance(c, str):
        return c
    if isinstance(c, dict):
        inner = c.get("text", "") if "translate" not in c else c["translate"] + "(" + ", ".join(_text(w) for w in c.get("with", [])) + ")"
        return str(inner) + "".join(_text(x) for x in c.get("extra", []))
    return "".join(map(_text, c)) if isinstance(c, list) else str(c)


def _snbt(text: str) -> object:
    """A tag as /data get writes it: a compound as a dict, a list and an array as a list, all else as it is written - so that the
    order of a compound's keys, which is each server's own, is none."""
    at = 0

    def value():
        nonlocal at
        while text[at] == " ":
            at += 1
        if text[at] == "{":
            out, at = {}, at + 1
            while text[at] != "}":
                m = re.compile(r'[ ,]*("(?:[^"\\]|\\.)*"|[^":,{}\[\] ]+): ?').match(text, at)
                at = m.end()
                out[m.group(1).strip('"')] = value()
                while text[at] in ", ":
                    at += 1
            at += 1
            return out
        if text[at] == "[":
            out, at = [], at + 1
            while text[at] != "]":
                out.append(value())
                while text[at] in ",; ":
                    at += 1
            at += 1
            return out
        m = re.compile(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|[^,;{}\[\] ]+').match(text, at)
        at = m.end()
        return m.group(0)
    return value()


def _tag_rows(text: str, first: list) -> list:
    """The answer to `data get entity`, a row a key."""
    head, _, body = text.partition("{")
    if not body or "commands.data.entity.query" not in head:
        return [_bare(text)]
    tag = _snbt("{" + body[:body.rindex("}") + 1])
    for riders in tag.get("Passengers", []):
        riders.pop("UUID", None)
    tag.pop("UUID", None)
    if "LastExecution" in tag:      # (the world's age: from the first there was)
        at = int(tag["LastExecution"].rstrip("L"))
        first.append(at)
        tag["LastExecution"] = f"{at - first[0]} on"
    return [f"{k}: {_bare(str(_ordered(v)))}"
            for k, v in sorted(tag.items())]


def _normalise(rec: dict, who: str) -> dict[str, list]:
    own = rec["ids"][who]
    names = {rec["ids"]["A"]: "A", rec["ids"]["B"]: "B"}
    hx, hy, hz = rec["home"]
    sounds, seen, riders, counts, said_last, executed, cart_told, out = _sound_names(), Seen(own), {}, {}, {}, [], set(), {}

    def rel(pos) -> str:
        """As near as a move says it: in 4096ths of a block (VecDeltaCodec)."""
        return "(" + ", ".join(f"{mc.java_round((p - h) * 4096.0) / 4096.0:g}" for p, h in zip(pos, (hx, hy, hz))) + ")"

    def near(x: float, z: float) -> bool:
        return abs(x - hx) <= 48 and abs(z - hz) <= 48

    for n, st in enumerate(rec["steps"]):
        appeared, happened, touched, gone, answers, own_told, way = [], [], set(), [], [], [], []
        for name, h in st.get(who, []):
            r = mc.Reader(bytes.fromhex(h))
            # What whoever sits in one is told of themself...
            if st["part"] == "rides" and (name in ("player_position", "move_vehicle", "set_camera") or
                                          name in MOVES and mc.Reader(bytes.fromhex(h)).varint() == own):
                own_told.append(name)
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
                e = seen.entities[eid]
                if st["part"] == "spawner" and "cart" not in names[eid]:
                    e.yaw = 0.0
                if KINDS[kind] not in ("player", "item"):
                    appeared.append(("add_entity", f"{names[eid]} at {rel(e.pos)} moving {e.velocity!r} turned {e.yaw:g} {e.pitch:g}"))
                touched.add(eid)
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if eid in seen.entities:
                        del seen.entities[eid]
                        if not names[eid].startswith(("player", "item")):
                            gone.append(("remove_entities", names[eid]))
                        touched.discard(eid)
                        riders.pop(eid, None)
                        names.pop(eid)
            elif name == "set_passengers":
                eid, on = r.varint(), [r.varint() for _ in range(r.varint())]
                if eid in names:
                    if own in riders.get(eid, []) and own not in on and st["part"] == "rides":
                        way.append(("of what they sat in", " ".join(sorted(cart_told))))
                        cart_told.clear()
                    riders[eid] = on
                    touched.add(eid)
                    happened.append((name, f"{names[eid]}: {[names.get(i, '?') for i in on]}"))
            elif name in mc.ENTITY_PACKETS:
                eid = r.i32() if name == "entity_event" else r.varint()
                if eid not in seen.entities or names[eid].startswith("player"):
                    continue
                was = seen.entities[eid].pos
                seen.apply(name, mc.Reader(bytes.fromhex(h)))
                touched.add(eid)
                # ...and of what they sit in, till they get off. (How often goes by each server's own count of loops; every sixty
                # updates a place is said again, moved or not.)
                if own in riders.get(eid, []) and name in MOVES and (name != "move_entity_pos" or seen.entities[eid].pos != was):
                    cart_told.add(name)
                if name == "entity_event":
                    happened.append((name, f"{names[eid]} {seen.entity_log[-1][2]}"))
            elif name == "sound":
                holder, source = r.varint(), r.varint()
                x, _, z = r.i32() / 8.0, r.i32() / 8.0, r.i32() / 8.0
                event = sounds.get(holder - 1, str(holder - 1))
                if near(x, z) and event.startswith(HEARD):
                    happened.append((name, f"{event} source {source} volume {r.f32():g}"))
            elif name == "explode":
                pos = (r.f64(), r.f64(), r.f64())
                happened.append((name, f"at {rel(pos)}"))
            elif name == "system_chat" and st["part"] != "setup":
                said = _text(r.nbt())
                if "commands.data" in said or "advMode" in said:
                    answers += [("answer", row) for row in _tag_rows(said, executed)]
            elif name == "open_screen":
                r.varint()      # (its number: each server's own count)
                happened.append((name, f"type {r.varint()} {h[-80:]}"))
            elif name == "container_close":
                happened.append((name, ""))
            elif name == "container_set_content" and st["part"] == "chests":
                r.varint(), r.varint()
                stacks = [mc.read_item(r) for _ in range(r.varint())]
                happened.append((name, f"{ {i: _ordered(_stack(s)) for i, s in enumerate(stacks) if s is not None} }"))
            elif name == "disconnect":
                happened.append((name, h[:40]))
        last, lie = [], {}
        for eid in sorted(touched, key=lambda i: names[i]):
            e = seen.entities[eid]
            if names[eid].startswith("player") or names[eid] in ("A", "B"):
                continue
            if names[eid].startswith("item"):
                if st["part"] != "tnt":
                    item, count = (e.data.get(mc.ITEM_DATA["kItem"], (0, None))[1] or (0, 0))[:2]
                    lie[item] = lie.get(item, 0) + count
                continue
            aboard = any(eid in on for on in riders.values())
            players = any(names.get(i, "") in ("A", "B") for i in riders.get(eid, []))
            where = "aboard" if aboard else "carries a player" if players else f"at {rel(e.pos)} turned {e.yaw % 360:g}"
            data = {k: v for k, v in e.data.items() if "cart" in names[eid] and k >= mc.CART_DATA["kIdHurt"] and v[1]}
            if st["part"] == "tnt":     # (how hard one is hit by the blast of another is a draw)
                data.pop(mc.CART_DATA["kIdDamage"], None)
            if players and not data:
                continue
            row = ("told", f"{names[eid]} {where} data {_bare(_data(data))}")
            if said_last.get(names[eid]) != row:    # (as above: a place that is said again is no news)
                said_last[names[eid]] = row
                last.append(row)
        items = [("told", f"items {i} x {c}") for i, c in sorted(lie.items())]
        if st["part"] == "spawner":     # (what is made is told of behind its coming: here at the end of the tick, there at once)
            happened.sort()
        rider = [("of themself", " ".join(own_told))] if own_told else []
        out[f"{n}. {st['step']}"] = appeared + happened + rider + way + last + items + sorted(gone) + answers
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
            for row in x:
                if row not in y:
                    print(f" < {row[0]:16s}{row[1]}")
            for row in y:
                if row not in x:
                    print(f" > {row[0]:16s}{row[1]}")
            if sorted(x) == sorted(y):
                print("   (the same rows, in another order)")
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
