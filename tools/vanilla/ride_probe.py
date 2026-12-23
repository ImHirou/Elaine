#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server show of who sits on whom - where a rider is, where it gets off, who is told what? Record it, on vanilla
and on ours, and diff.

    tools/vanilla/compare.py ride_probe                 # both servers, both recordings, the diff
    tools/vanilla/compare.py ride_probe -k off          # only that part: seats, stack, player, off, told, hurt, across, moves
    ride_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    ride_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode): A is an operator and watches, B rides. The game stands
still (pace.py) but for the ticks a step asks for - and for what B sits on, which ticks once a loop of the server all the same.
What a boat, a cart, a pig, a strider or a horse makes of its rider has a probe of its own (boat_probe.py, cart_probe.py,
mount_probe.py, mob_probe.py), and what `/ride` answers is command_probe.py's (section ride): here is what all of them stand on.

  seats    a hen on one of every kind, every kind on a pig, the young of those that have young, those with room for more: B
           is sent to where each rider is, which says that to the last bit
  stack    three on each other: the lowest is turned, the lowest and the one in the middle are sent elsewhere, the one in the
           middle dies, a boat is taken away under them; A goes away and comes back
  player   B on a pig with a hen on it: what B is told, in its order; the pig is sent away, B is; the sneak key; a spectator
  off      where B gets off: a pig turned each way, off its block's middle, walls, slabs, stairs, a carpet, a fence, lava, snow,
           cobwebs, holes and roofs about it; a horse and both main hands; a strider in lava, a boat, a cart on its rails, what is no
           animal; where a zombie and a hen do
  told     what B's client knows of the attributes of what it sits on, and which effects of it it is told of
  hurt     a fall with B on it, on stone and on hay; what B sits on is killed; B is, and comes back
  across   three on each other are sent to the nether, B sits on them there, they are sent back with it; B alone is
  moves    B steers a pig by a carrot on a stick: what is taken of its word and what is sent back; last, a place that is none

What is compared, step by step: the rows of what happened in their order - a teleport of B's, who sits where of what B sits on
or did, an effect, a hit, `move_vehicle`, an answer -, and behind them how each entity stands now, if that is not how it stood
when the step began: where, how it is turned, who sits on it; for a player its pose too.

Reading the diff:
  * Use names vanilla has not seen.
  * An entity is called by its kind and a number, by its UUID: the first of a kind that a bot was shown is 1. Of those that come in
    one step the order is by where they stand - each server shows them in an order of its own.
  * A place is as near as a move says it, 4096ths of a block, an angle a 256th of a turn: which of the packets said it last - the
    one that is exact or one that is not - is the tracker's timing. A teleport of B's is compared to the bit.
  * How often B is told where the thing is that it does not steer goes by loops: once a step is a row.
  * A vanilla server tells everybody all attributes of what they see, ours a rider alone (docs/conventions/attributes.md):
    what is compared is what B's client has of what it sits on, as the step ends.
  * Left out: where B comes back from death (each world's own), what the dead drop, advancements. Which way an animal lies in a boat that is
    full: by whether its number is even.
"""
from __future__ import annotations

import json
import math
import re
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
from shot_probe import EAST, MOVES, Seen  # noqa: E402
from swing_probe import Hands  # noqa: E402
from mcproto import varint  # noqa: E402

LOGGED = MOVES | {"add_entity", "remove_entities", "set_passengers", "set_entity_data", "move_vehicle", "player_position",
                  "system_chat", "set_health", "damage_event", "update_attributes", "update_mob_effect", "remove_mob_effect", "respawn",
                  "disconnect"}
# Every kind, by its number, in the words of /summon.
KINDS = {v: re.sub(r"(?<!^)(?=[A-Z])", "_", k[1:]).lower() for k, v in mc.ENTITY_TYPE.items() if k != "kCount"}
EFFECTS = {v: k[1:] for k, v in mc.EFFECT.items() if k not in ("kCount", "kColouredParticle", "kAmbientAlpha")}
POSES = {v: k[1:] for k, v in mc.POSE.items()}
POSE, HEALTH = mc.DATA["kPose"], mc.DATA["kHealth"]
SNEAKS = 0x20       # ServerboundPlayerInputPacket: Input.FLAG_SHIFT
RIGHT, LEFT = 1, 0  # HumanoidArm, as client_information says it

# What does not live, and yet carries somebody. (Of the boats, the carts and what is thrown, one of each make.)
THINGS = ("oak_boat", "bamboo_raft", "oak_chest_boat", "bamboo_chest_raft", "minecart", "chest_minecart", "tnt_minecart", "arrow",
          "snowball", "area_effect_cloud", "block_display", "item_display", "text_display", "interaction", "end_crystal", "falling_block",
          "experience_orb", "item", "tnt")
# Neither here nor among those: what hangs on something, is over in a tick, flies off, or is nothing that anybody could sit on (that
# is command_probe.py's); and the rest of the boats, carts and missiles.
LEFT_OUT = re.compile(r".*_(boat|raft|minecart|item_frame|potion|charge|fireball|skull|bullet|bottle|pearl|spit|knot|bolt|fangs|rocket)$"
                      r"|player|fishing_bobber|ender_dragon|marker|painting|ominous_item_spawner|eye_of_ender|cushion|item_frame|fireball"
                      r"|egg|trident|spectral_arrow")
LIVING = tuple(sorted(k for k in KINDS.values() if k not in THINGS and not LEFT_OUT.fullmatch(k)))
# Those that have young, or are small by their tag. (Not a bee, a cat, a fox, an ocelot, a panda or a wolf: this server makes none of
# them young until they have a mind.)
YOUNG = ("armadillo", "axolotl", "camel", "chicken", "cow", "donkey", "drowned", "goat", "happy_ghast", "hoglin", "horse", "husk", "llama",
         "mooshroom", "mule", "pig", "piglin", "polar_bear", "rabbit", "sheep", "sniffer", "strider", "turtle", "villager", "zoglin", "zombie",
         "zombie_villager", "zombified_piglin")
# What one of these has to have in its tag to stay as it is for a while.
OF_ITS_OWN = {"item": 'Item:{id:"minecraft:stone",count:1},PickupDelay:32767s', "tnt": "fuse:1000s", "area_effect_cloud": "Duration:1000",
              "falling_block": 'BlockState:{Name:"minecraft:sand"},Time:1', "end_crystal": "ShowBottom:0b", "experience_orb": "Value:1s"}
# Nobody moves by itself, falls, or is gone because nobody is near.
STILL = "NoAI:1b,NoGravity:1b,Silent:1b,PersistenceRequired:1b"


class Rider(Hands):
    logged = LOGGED

    def say(self, line: str) -> None:
        self.c.send("chat_command", mc.mc_str(line))

    def sneak(self, down: bool) -> None:
        self.c.send("player_input", bytes([SNEAKS if down else 0]))

    def steer(self, x: float, y: float, z: float, yaw: float = EAST, ground: bool = True) -> None:
        self.c.send("move_vehicle", mc.move_vehicle(x, y, z, yaw, 0.0, ground))

    def main_hand(self, hand: int) -> None:
        """client_information, as the options screen sends it (entity_probe.Bot.join has the other)."""
        self.c.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + varint(0) + b"\x01" + b"\x7f" + varint(hand) +
                    b"\x00\x01" + varint(0))


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    steps: list[dict] = []
    ended = [0, 0]          # how much of each one's log the steps up to now have
    lock = Lockstep(console_of(console))
    section = ["setup"]     # the part of the script a step belongs to (--only): "setup" is always played
    spot = "ride " + name_a + name_b
    a = Rider(port, name_a)
    a.begin(lock)
    lock.place((a,), spot)
    b = Rider(port, name_b)
    cmd = lock.console

    def wanted() -> bool:
        return not only or section[0] in only or section[0] == "setup"

    def step(name: str, actions=None, ticks: int = 6, run: int = 0, unseen: str = "") -> None:
        """`actions`: what is done at the start of which client tick - one callable for tick 0, or {tick: callable}. `run`: then
        the game takes so many ticks. `unseen`: of whom nothing is compared in it, though it is taken in."""
        if not wanted():
            return
        if callable(actions):
            actions = {0: actions}
        actions = actions or {}
        for i in range(ticks):
            if i in actions:
                actions[i]()
            for bot in list(lock.bots):
                try:
                    bot.tick_end()
                except OSError:             # (sent off by the server, in this very step)
                    lock.leave(bot)
            lock.mark()
        lock.sync()
        if run:
            lock.run(run)
            lock.sync()
        for _ in range(24 if run else 8):   # (loops enough for every tracker to have said where its entity is now)
            lock.mark()
        steps.append({"step": name, "part": section[0], "unseen": unseen, "A": a.log[ended[0]:], "B": b.log[ended[1]:]})
        print(f"{name}: A {len(a.log) - ended[0]}, B {len(b.log) - ended[1]} packets")
        ended[:] = len(a.log), len(b.log)

    def join_b():
        b.begin(lock)
        lock.place((b,), spot)

    cmd("gamerule minecraft:spawn_mobs false")
    cmd("difficulty normal")        # (in a peaceful world no monster is made)
    # (Where one joins is its world's own. And a camel that a tag makes has stood since the world began: longer than it takes to get up, from here on.)
    step("B joins; A is an operator", lambda: (join_b(), cmd(f"op {name_a}")), ticks=20, run=60, unseen="AB")
    home = tuple(b.pos)

    def at(dx: float, dy: float, dz: float) -> str:
        return f"{home[0] + dx} {home[1] + dy} {home[2] + dz}"

    def cell(dx: int, dy: int, dz: int) -> str:
        return f"{math.floor(home[0]) + dx} {math.floor(home[1]) + dy} {math.floor(home[2]) + dz}"

    def fill(x0: int, y0: int, z0: int, x1: int, y1: int, z1: int, block: str) -> None:
        cmd(f"fill {cell(x0, y0, z0)} {cell(x1, y1, z1)} minecraft:{block}")

    def summon(what: str, dx: float, dy: float, dz: float, tag: str, nbt: str = STILL, yaw: float = 0.0) -> None:
        more = "".join("," + it for it in (nbt, OF_ITS_OWN.get(what, "")) if it)
        cmd(f'summon {what} {at(dx, dy, dz)} {{Tags:["ridden","{tag}"],Rotation:[{yaw}f,0f]{more}}}')

    def one(tag: str) -> str:
        return f"@e[tag={tag},limit=1]"

    def send(who: str, dx: float, dy: float, dz: float) -> None:
        cmd(f"tp {who} {at(dx, dy, dz)}")

    def over(what: str, *then) -> None:
        """The end of a part: nobody of it is left, and who died is gone."""
        step(what, lambda: (cmd("kill @e[tag=ridden]"), send(name_b, 0, 0, 0), *[act() for act in then]), run=22)

    step("A stands aside", lambda: send(name_a, -6, 0, 0))

    # ---- where somebody sits
    # B is a spectator: it pushes nobody, and nobody it. It is sent to each rider in turn, and told where that is as the double it
    # is and how it is turned (TeleportCommand: the target's own yaw and pitch).
    section[0] = "seats"
    place = lambda i: (10 + i % 4 * 4, 0, -6 + i // 4 * 4)     # noqa: E731    (sixteen, all of them out of reach of A)

    def pairs(what: str, mounts, riders, small_mount: str = "", small_rider: str = "") -> None:
        """Each of `riders` on each of `mounts`, sixteen at a time: they are made and told to get on, and a tick later B looks."""
        for k in range(0, len(mounts), 16):
            some = list(zip(mounts[k:k + 16], riders[k:k + 16]))
            step(f"{what}: {', '.join(m if len(set(mounts)) > 1 else r for m, r in some)}", lambda: [
                (summon(m, *place(i), f"m{i}", STILL + small_mount, 33.0),
                 summon(r, place(i)[0] + 1.5, 0, place(i)[2], f"r{i}", STILL + small_rider, -75.0)) for i, (m, r) in enumerate(some)])
            step("...gets on", lambda: [a.say(f"ride {one(f'r{i}')} mount {one(f'm{i}')}") for i in range(len(some))], ticks=8, run=1)
            step("...is there", lambda: [cmd(f"tp {name_b} {one(f'r{i}')}") for i in range(len(some))], ticks=8)
            over("...is gone")

    step("B is a spectator", lambda: cmd(f"gamemode spectator {name_b}"), ticks=10)
    hens = lambda of: ("chicken",) * len(of)       # noqa: E731
    pigs = lambda of: ("pig",) * len(of)           # noqa: E731
    small = ",Age:-24000,IsBaby:1b"
    pairs("a hen on", LIVING, hens(LIVING))
    pairs("a hen on", THINGS, hens(THINGS))
    pairs("on a pig", pigs(LIVING), LIVING)
    pairs("a hen on a young", YOUNG, hens(YOUNG), small)
    pairs("on a pig, young", pigs(YOUNG), YOUNG, "", small)
    pairs("on a cart: its floor or its seat", ("minecart",) * 4, ("villager", "wandering_trader", "zombie", "pig"))
    pairs("a spider on what is wider and what is not", ("ravager", "spider", "pig", "ravager", "cave_spider"),
          ("spider", "spider", "spider", "cave_spider", "cave_spider"))
    # As large as it is now, and its seat with it. (Who sits on a pufferfish that is blown up is stung, and a hen dies of that: these do not.)
    sized = (("salmon", ',type:"small"'), ("salmon", ',type:"large"'), ("pufferfish", ""), ("pufferfish", ",PuffState:1"), ("pufferfish", ",PuffState:2"),
             ("shulker", ""), ("shulker", ",Peek:100b"), ("shulker", ",Peek:30b,AttachFace:1b"))
    step("a hen on what has a size of its own", lambda: [
        (summon(kind, *place(i), f"m{i}", STILL + more, 33.0), summon("chicken", place(i)[0] + 1.5, 0, place(i)[2], f"r{i}", STILL + ",Invulnerable:1b", -75.0))
        for i, (kind, more) in enumerate(sized)])
    step("...gets on", lambda: [a.say(f"ride {one(f'r{i}')} mount {one(f'm{i}')}") for i in range(len(sized))], ticks=8, run=24)
    step("...is there", lambda: [cmd(f"tp {name_b} {one(f'r{i}')}") for i in range(len(sized))], ticks=8)
    over("...is gone")
    # More than one: who comes behind has the last seat there is (EntityAttachments.getClamped).
    for mount, riders in (("camel", ("chicken", "silverfish", "chicken")), ("happy_ghast", ("chicken",) * 5), ("oak_boat", ("silverfish", "zombie")),
                          ("oak_boat", ("zombie", "silverfish", "zombie")), ("oak_chest_boat", ("zombie", "silverfish")),
                          ("pig", ("chicken", "silverfish"))):
        step(f"a {mount} for {', '.join(riders)}", lambda: (
            summon(mount, 12, 0, 0, "m0", yaw=33.0),
            [summon(r, 12, 0, 2.0 + i, f"r{i}") for i, r in enumerate(riders)],
            [cmd(f"ride {one(f'r{i}')} mount {one('m0')}") for i in range(len(riders))]), run=1)
        step("...is there", lambda: [cmd(f"tp {name_b} {one(f'r{i}')}") for i in range(len(riders))])
        over("...is gone")
    step("a camel that lies, for two", lambda: (
        summon("camel", 12, 0, 0, "m0", STILL + ",LastPoseTick:-1L", 33.0), summon("chicken", 12, 0, 2, "r0"), summon("silverfish", 12, 0, 3, "r1"),
        cmd(f"ride {one('r0')} mount {one('m0')}"), cmd(f"ride {one('r1')} mount {one('m0')}")), run=1)
    step("...is there", lambda: [cmd(f"tp {name_b} {one(tag)}") for tag in ("r0", "r1")])
    over("...is gone")

    # ---- three on each other
    section[0] = "stack"
    everybody = ("low", "middle", "top")

    def three(low: str, how=((1, 0), (2, 1))) -> None:
        summon(low, 12, 0, 0, "low", yaw=40.0)
        summon("chicken", 12, 0, 2, "middle", yaw=-20.0)
        summon("silverfish", 12, 0, 3, "top")
        for rider, mount in how:
            cmd(f"ride {one(everybody[rider])} mount {one(everybody[mount])}")

    def looks(what: str = "...where they are") -> None:
        step(what, lambda: [cmd(f"tp {name_b} {one(tag)}") for tag in everybody])

    step("B is a spectator", lambda: cmd(f"gamemode spectator {name_b}"), ticks=10)
    step("a hen on a pig, a silverfish on the hen", lambda: three("pig"), run=1)
    looks()
    step("the pig is turned", lambda: cmd(f"rotate {one('low')} -70 0"), run=1)
    looks()
    step("the pig is sent elsewhere", lambda: send(one("low"), 14, 2, 3))
    looks()
    # (Who stands in chunks that have come is shown when A next says where it is: ChunkMap.move.)
    is_there = lambda: a.c.send("move_player_status_only", b"\x01")       # noqa: E731
    step("A goes away", lambda: (send(name_a, 300, 0, 0), lock.sync(), lock.chunks(a), is_there()), ticks=12)
    step("...and comes back", lambda: (send(name_a, -6, 0, 0), lock.sync(), lock.chunks(a), is_there()), ticks=30)
    step("the hen is sent elsewhere, and takes along who sits on it", lambda: send(one("middle"), 16, 0, -3))
    looks()
    step("...and gets on again", lambda: cmd(f"ride {one('middle')} mount {one('low')}"), run=1)
    step("the hen dies", lambda: cmd(f"kill {one('middle')}"), run=19)
    step("...and is gone", run=2)
    step("...where the others are", lambda: [cmd(f"tp {name_b} {one(tag)}") for tag in ("low", "top")])
    over("nobody is left")
    step("from the top down: the silverfish on the hen, then the hen on the pig", lambda: three("pig", ((2, 1), (1, 0))), run=1)
    looks()
    over("nobody is left")
    step("on a boat", lambda: three("oak_boat"), run=1)
    looks()
    step("...which is taken away", lambda: cmd(f"kill {one('low')}"), run=1)
    step("...where they are", lambda: [cmd(f"tp {name_b} {one(tag)}") for tag in ("middle", "top")])
    over("nobody is left")

    # ---- a player
    section[0] = "player"
    step("B is creative; a pig with a hen on it", lambda: (
        cmd(f"gamemode creative {name_b}"), summon("pig", 0, 0, 4, "low"), summon("chicken", 0, 0, 6, "middle"),
        cmd(f"ride {one('middle')} mount {one('low')}")), ticks=10, run=1)
    step("B looks aside", lambda: b.look(30.0, 10.0))
    step("B gets on", lambda: cmd(f"ride {name_b} mount {one('low')}"), ticks=10)
    step("B looks about", lambda: b.look(-90.0, 20.0))
    step("B says that it is elsewhere: that is not listened to", lambda: b.move_rot(1.0, 0.0, 120.0, -5.0))
    step("the pig is turned", lambda: cmd(f"rotate {one('low')} 90 0"))
    step("the pig is sent elsewhere", lambda: send(one("low"), 2, 3, 5), ticks=10)
    step("A gets on too: behind both", lambda: cmd(f"ride {name_a} mount {one('low')}"), ticks=10)
    step("B gets off: the hen is in front", lambda: cmd(f"ride {name_b} dismount"), ticks=10)
    step("...and on again: in front of the hen", lambda: cmd(f"ride {name_b} mount {one('low')}"), ticks=10)
    step("B is sent elsewhere", lambda: send(name_b, 0, 0, 0), ticks=10)
    step("A is", lambda: send(name_a, -6, 0, 0), ticks=10)
    step("the pig is on the ground; B gets on, and sneaks", {
        0: lambda: (cmd(f"rotate {one('low')} 0 0"), send(one("low"), 0, 0, 4)), 3: lambda: cmd(f"ride {name_b} mount {one('low')}"),
        7: lambda: b.sneak(True), 10: lambda: b.sneak(False)}, ticks=14)
    step("B sneaks, and gets on all the same", {0: lambda: b.sneak(True), 2: lambda: cmd(f"ride {name_b} mount {one('low')}")}, ticks=10)
    step("B lets go of the key", lambda: b.sneak(False))
    step("B on the hen", lambda: (cmd(f"ride {name_b} dismount"), cmd(f"ride {name_b} mount {one('middle')}")), ticks=10)
    step("the pig is sent elsewhere under both", lambda: send(one("low"), 3, 1, 4), ticks=10)
    step("the hen is", lambda: send(one("middle"), 0, 0, 5), ticks=10)
    step("B is a spectator: it gets off", lambda: cmd(f"gamemode spectator {name_b}"), ticks=10)
    step("...and is told to get on", lambda: cmd(f"ride {name_b} mount {one('low')}"), ticks=10)
    step("B is creative again", lambda: (send(name_b, 0, 0, 0), cmd(f"gamemode creative {name_b}")), ticks=10)
    over("nobody is left")

    # ---- where one gets off
    # The cell (4, 0, 4) and two about it, on a floor of stone. "~" of a list of blocks is that cell.
    section[0] = "off"
    X, Z = 4, 4
    around = [(dx, dz) for dx in (-1, 0, 1) for dz in (-1, 0, 1) if (dx, dz) != (0, 0)]
    ring = lambda y, block: [(dx, y, dz, block) for dx, dz in around]      # noqa: E731

    def laid(blocks) -> None:
        fill(X - 2, 0, Z - 2, X + 2, 4, Z + 2, "air")
        fill(X - 2, -2, Z - 2, X + 2, -1, Z + 2, "stone")
        for dx, dy, dz, block in blocks:
            cmd(f"setblock {cell(X + dx, dy, Z + dz)} minecraft:{block}")

    def off(what: str, blocks=(), looks_to: float | None = None, home: int = 0) -> None:
        """B gets on whoever is there - the blocks laid about it first - and off again."""
        step(what, {
            0: lambda: (send(name_b, 0, 0, 0), laid(blocks)), 2: lambda: cmd(f"ride {name_b} mount {one('it')}"),
            5: lambda: b.look(looks_to, 0.0) if looks_to is not None else None, 7: lambda: cmd(f"ride {name_b} dismount"),
            **({home: lambda: send(name_b, 0, 0, 0)} if home else {})}, ticks=14)

    def of(kind: str, dx: float = 0.0, dz: float = 0.0, dy: float = 0.0, yaw: float = 0.0, nbt: str = STILL) -> None:
        """Another one to get off of."""
        step(f"a {kind}", lambda: (cmd("kill @e[tag=ridden]"), send(name_b, 0, 0, 0), laid(())), run=22)
        step("...is there", lambda: summon(kind, X + dx, dy, Z + dz, "it", nbt, yaw))

    for yaw, side in ((0.0, "south"), (90.0, "west"), (180.0, "north"), (-90.0, "east")):
        of("pig", yaw=yaw)
        right = {0.0: (-1, 0), 90.0: (0, -1), 180.0: (1, 0), -90.0: (0, 1)}[yaw]
        off(f"it looks {side}")
        off(f"it looks {side}, a stone to its right", [(right[0], 0, right[1], "stone")])
        off(f"it looks {side}, a stone on either side", [(right[0], 0, right[1], "stone"), (-right[0], 0, -right[1], "stone")])
    of("pig", 0.45, -0.45)
    off("off the middle of its block")
    of("pig")
    for block in ("stone_slab", "stone_slab[type=top]", "stone_stairs[facing=west]", "stone_stairs[facing=east]", "white_carpet", "oak_fence",
                  "cobblestone_wall", "snow[layers=4]", "snow[layers=8]", "powder_snow", "cobweb", "oak_trapdoor[half=bottom]", "oak_trapdoor[half=top]",
                  "oak_trapdoor[open=true,facing=west]", "chest", "honey_block", "farmland", "soul_sand", "campfire[lit=true]", "water", "short_grass",
                  "ladder[facing=west]", "scaffolding[bottom=false]", "cactus", "sweet_berry_bush[age=3]", "white_bed[part=foot,facing=west]"):
        off(f"{block} to its right", [(-1, 0, 0, block)])
    for block in ("lava", "water", "air", "magma_block", "soul_sand", "stone_slab", "oak_fence", "mud", "slime_block"):
        off(f"{block} under what is to its right", [(-1, -1, 0, block)])
    off("a hole two deep all around", [(dx, y, dz, "air") for dx, dz in around for y in (-1, -2)])
    off("stones all around", ring(0, "stone"))
    off("slabs all around", ring(0, "stone_slab"))
    off("stones, and a stone over them", ring(0, "stone") + ring(1, "stone"))
    off("a roof a block and a half high", ring(1, "stone_slab[type=top]"))
    off("a roof a block high", ring(1, "stone"))
    off("a roof two blocks high", ring(2, "stone"))
    off("a roof a block and a half high, but for a corner", [it for it in ring(1, "stone_slab[type=top]") if it[:3] != (1, 1, 1)])
    off("trapdoors for a roof", ring(1, "oak_trapdoor[half=bottom]"))
    off("a roof over it, stones all around", ring(0, "stone") + [(0, 2, 0, "stone")])

    # Off a horse: beside it, on the side of the main hand, up to what it could jump on.
    for kind in ("horse", "llama", "camel", "donkey"):
        of(kind)
        off(f"{kind}: open ground")
        off(f"{kind}: a wall to its right as high as it", [(-1, 0, 0, "stone"), (-1, 1, 0, "stone"), (-1, 2, 0, "stone")])
    # (Nothing hurts it: between stones it suffocates, and one blow in three has a horse rear - which moves the seat.)
    of("horse", 0.2, 0.1, yaw=25.0, nbt=STILL + ",Invulnerable:1b")
    off("a horse askew")
    off("a stone to its right", [(-1, 0, 0, "stone"), (-1, 0, -1, "stone"), (-1, 0, 1, "stone")])
    off("two on each other to its right", [(-1, y, dz, "stone") for y in (0, 1) for dz in (-1, 0, 1)])
    off("three", [(-1, y, dz, "stone") for y in (0, 1, 2) for dz in (-1, 0, 1)])
    off("three on either side: where it is", [(dx, y, dz, "stone") for dx in (-1, 1) for y in (0, 1, 2) for dz in (-1, 0, 1)])
    off("a slab to its right", [(-1, 0, dz, "stone_slab") for dz in (-1, 0, 1)])
    off("a roof a block and a half high to its right", [(-1, 1, dz, "stone_slab[type=top]") for dz in (-1, 0, 1)])
    off("a hole to its right", [(-1, y, dz, "air") for y in (-1, -2) for dz in (-1, 0, 1)])
    step("B is left-handed", lambda: b.main_hand(LEFT))
    off("open ground")
    off("a wall to its left", [(1, y, dz, "stone") for y in (0, 1, 2) for dz in (-1, 0, 1)])
    step("B is right-handed", lambda: b.main_hand(RIGHT))

    # Off a strider: where its rider looks, if there is ground.
    of("strider")
    lake = [(dx, -1, dz, "lava") for dx in (-2, -1, 0, 1, 2) for dz in (-2, -1, 0, 1, 2)]
    for yaw in (0.0, 45.0, 100.0, -160.0):
        off(f"B looks to {yaw:g}", looks_to=yaw)
    off("lava all around: on top of it", lake, 0.0)
    off("lava, and a stone where B looks", lake + [(0, -1, 1, "stone")], 0.0)
    off("lava, and a stone beside where B looks", lake + [(1, -1, 1, "stone")], 0.0)
    off("a stone where B looks", [(0, 0, 1, "stone")], 0.0)
    off("two on each other", [(0, 0, 1, "stone"), (0, 1, 1, "stone")], 0.0)
    of("strider", dy=-0.5)
    off("lower than its block", (), 90.0)

    # Off a boat: where its rider looks, at the height of its rim or a block below; not into water.
    of("oak_boat", nbt="NoGravity:1b")
    for yaw in (0.0, 45.0, 90.0, 180.0):
        off(f"B looks to {yaw:g} in a boat", looks_to=yaw)      # (a boat turns who sits in it: so far, and no further)
    pond = [(dx, -1, dz, "water") for dx in (-2, -1, 0, 1, 2) for dz in (-2, -1, 0, 1, 2)]
    off("water all around: on top of it", pond, 0.0)
    off("water, and a stone where B looks", pond + [(0, -1, 1, "stone")], 0.0)
    off("a stone where B looks", [(0, 0, 1, "stone")], 0.0)
    off("two on each other", [(0, 0, 1, "stone"), (0, 1, 1, "stone")], 0.0)
    off("a slab where B looks", [(0, 0, 1, "stone_slab")], 0.0)
    of("oak_chest_boat", nbt="NoGravity:1b")
    off("B looks to 45 in one with a chest", looks_to=45.0)

    # Off a cart: to the sides of its rail first, then a block up, then one down.
    for shape in ("north_south", "east_west"):
        of("minecart", nbt="", yaw=0.0 if shape == "north_south" else 90.0)
        rail = [(0, 0, 0, f"rail[shape={shape}]")]
        off(f"a rail {shape}", rail)
        off(f"a rail {shape}, stones to its sides", rail + (
            [(-1, 0, 0, "stone"), (1, 0, 0, "stone")] if shape == "north_south" else [(0, 0, -1, "stone"), (0, 0, 1, "stone")]))
        off(f"a rail {shape}, stones all around: on one of them", rail + ring(0, "stone"))
        off(f"a rail {shape}, two on each other all around: on top of it", rail + ring(0, "stone") + ring(1, "stone") + ring(2, "stone"))
        off(f"a rail {shape}, a hole all around", rail + [(dx, -1, dz, "air") for dx, dz in around])
        off(f"a rail {shape}, open trapdoors for a floor all around", rail + ring(-1, "oak_trapdoor[open=true]"))
        off(f"a rail {shape}, open trapdoors all around", rail + ring(0, "oak_trapdoor[open=true]"))
        off(f"a rail {shape}, a roof a block high", rail + ring(1, "stone") + [(0, 1, 0, "stone")])

    # Off what is no animal: on top of it, whatever is there. (A villager and a zombie are as good as any.)
    for kind in ("zombie", "villager", "ravager", "happy_ghast", "area_effect_cloud", "item_display"):
        of(kind)
        off(f"{kind}: on top of it")
    of("zombie")
    # (And home at once: a vanilla server lets a player's body fall in its tick, asks for its pose there, and puts it back - ServerGamePacket-
    # ListenerImpl.tickPlayer -, while the game stands as well. Eight loops after B got off into the stone that is far enough under it to lie.
    # Here its pose is asked where its client has it: docs/architecture.md, "A player's body".)
    off("a stone over it", [(0, 2, 0, "stone")], home=11)

    # Mobs, which only stand: where one is then is asked of its tag.
    for rider in ("zombie", "chicken"):
        for mount in ("pig", "horse", "strider"):
            of(mount)
            step(f"a {rider} for it", lambda: summon(rider, X, 3, Z, "who"))
            for what, blocks in (("open ground", ()), ("a stone to its right", [(-1, 0, 0, "stone")]),
                                 ("a roof a block and a half high", ring(1, "stone_slab[type=top]")), ("stones all around", ring(0, "stone"))):
                step(f"a {rider} off a {mount}: {what}", {
                    0: lambda: (laid(blocks), cmd(f"ride {one('who')} mount {one('it')}")), 2: lambda: cmd(f"ride {one('who')} dismount"),
                    4: lambda: a.say(f"data get entity {one('who')} Pos")}, ticks=8)
    over("nobody is left")
    step("the ground as it was", lambda: (fill(X - 2, 0, Z - 2, X + 2, 4, Z + 2, "air"), fill(X - 2, -2, Z - 2, X + 2, -2, Z + 2, "dirt"),
                                          fill(X - 2, -1, Z - 2, X + 2, -1, Z + 2, "grass_block")), run=2)

    # ---- what a rider's client is told
    section[0] = "told"
    speed = "minecraft:movement_speed"
    step("a pig under an effect, faster than others", lambda: (
        summon("pig", 0, 0, 4, "it"), cmd(f"attribute {one('it')} {speed} base set 0.4"), cmd(f"effect give {one('it')} minecraft:speed 1000 1")), run=1)
    step("B gets on", lambda: cmd(f"ride {name_b} mount {one('it')}"), ticks=10)
    step("it gets faster", lambda: cmd(f"attribute {one('it')} {speed} base set 0.5"), ticks=10)
    step("a modifier more", lambda: cmd(f"attribute {one('it')} {speed} modifier add probe:more 0.1 add_multiplied_base"), ticks=10)
    step("an effect more", lambda: cmd(f"effect give {one('it')} minecraft:slowness 1000 0"), ticks=10)
    step("...that is stronger", lambda: cmd(f"effect give {one('it')} minecraft:slowness 1000 2"), ticks=10)
    step("...taken away", lambda: cmd(f"effect clear {one('it')} minecraft:slowness"), ticks=10)
    step("B gets off", lambda: cmd(f"ride {name_b} dismount"), ticks=10)
    step("an effect that B is told nothing of", lambda: cmd(f"effect give {one('it')} minecraft:jump_boost 1000 0"), ticks=10)
    step("B on a hen on the pig: the pig's are not its own", lambda: (
        summon("chicken", 0, 0, 6, "middle"), cmd(f"ride {one('middle')} mount {one('it')}"), cmd(f"ride {name_b} mount {one('middle')}"),
        cmd(f"effect give {one('it')} minecraft:slowness 1000 0"), cmd(f"effect give {one('middle')} minecraft:haste 1000 0")), ticks=10)
    step("B is sent away from it", lambda: send(name_b, 0, 0, 0), ticks=10)
    over("nobody is left")

    # ---- hurt
    section[0] = "hurt"
    heavy = 'Silent:1b,PersistenceRequired:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
    step("B is a survivor on a pig; nothing heals", lambda: (
        cmd("gamerule minecraft:natural_health_regeneration false"), cmd(f"gamemode survival {name_b}"), fill(0, -1, 4, 0, -1, 4, "stone"),
        summon("pig", 0, 0, 4, "it", heavy), cmd(f"ride {name_b} mount {one('it')}")), ticks=10)
    step("both are ten blocks up, and fall", lambda: send(one("it"), 0, 10, 4), ticks=80)
    step("...onto hay", lambda: (fill(0, -1, 4, 0, -1, 4, "hay_block"), send(one("it"), 0, 10, 4)), ticks=80)
    step("a hen on it falls too, and is not hurt; B is healed", lambda: (
        fill(0, -1, 4, 0, -1, 4, "stone"), cmd(f"effect give {name_b} minecraft:instant_health 1 5 true"), summon("chicken", 0, 0, 6, "middle"),
        cmd(f"effect give {one('it')} minecraft:instant_health 1 5 true"), cmd(f"ride {one('middle')} mount {one('it')}")), ticks=10)
    step("...six blocks", lambda: send(one("it"), 0, 6, 4), ticks=60)
    step("B is hit", lambda: cmd(f"damage {name_b} 2 minecraft:generic"), ticks=10)
    step("the pig dies under B: until it is gone it carries on", lambda: cmd(f"kill {one('it')}"), ticks=50)
    over("nobody is left")
    step("another pig", lambda: (summon("pig", 0, 0, 4, "it"), cmd(f"ride {name_b} mount {one('it')}")), ticks=10)
    step("B dies on it", lambda: cmd(f"kill {name_b}"), ticks=40)
    step("B comes back", lambda: b.c.send("client_command", varint(0)), ticks=20, unseen="B")
    if wanted():
        lock.chunks(b)
        b.c.send("player_loaded")
        lock.place((b,), spot)
    step("B is creative again", lambda: (
        cmd(f"gamemode creative {name_b}"), cmd("gamerule minecraft:natural_health_regeneration true"), fill(0, -1, 4, 0, -1, 4, "grass_block"),
        send(name_b, 0, 0, 0)), ticks=12, unseen="B")
    over("nobody is left")

    # ---- into another dimension
    # Over the nether's roof, where nothing is on either server; an eighth of the way out (command_probe._nether_spot).
    section[0] = "across"
    there = (math.floor(home[0]) // 8 + 0.5, 140.0, math.floor(home[2]) // 8 + 0.5)

    def to_nether(who: str, dx: float) -> str:
        return f"execute in minecraft:the_nether run tp {who} {there[0] + dx} {there[1]} {there[2]}"

    def to_home(who: str, dx: float) -> str:
        return f"execute in minecraft:overworld run tp {who} {at(dx, 0, 4)}"

    def crosses(line: str) -> None:
        """A line that takes B into another dimension: B reads until it is there and has the chunks about it, and says that it is
        there. (By pings and not by marks: what tells a mark comes with a change of dimension as well.)"""
        mark, end = len(b.log), time.time() + 30
        cmd(line)
        while not any(name == "respawn" for name, _ in b.log[mark:]):
            if time.time() > end:
                raise SystemExit(f"/{line}: B was sent nowhere")
            lock._pongs()
        lock.chunks(b)
        b.c.send_together(("player_loaded", b""), ("move_player_status_only", b"\x01"))

    step("B goes to the nether", lambda: crosses(to_nether(name_b, 0.0)), ticks=20)
    step("a silverfish on a hen on a pig", lambda: (
        summon("pig", 0, 0, 4, "low"), summon("chicken", 0, 0, 6, "middle"), summon("silverfish", 0, 0, 7, "top"),
        cmd(f"ride {one('middle')} mount {one('low')}"), cmd(f"ride {one('top')} mount {one('middle')}")), run=1)
    step("...is sent after B", lambda: cmd(to_nether(one("low"), 3.0)), ticks=20, run=2)
    step("B gets on", lambda: cmd(f"ride {name_b} mount {one('low')}"), ticks=10)
    step("the pig is sent home with all of them", lambda: crosses(to_home(one("low"), 2.0)), ticks=20, run=2)
    step("the hen is sent to the nether, with who sits on it", lambda: cmd(to_nether(one("middle"), 3.0)), ticks=20, run=2)
    step("B is, alone", lambda: crosses(to_nether(name_b, 0.0)), ticks=20)
    step("B gets on the hen there", lambda: cmd(f"ride {name_b} mount {one('middle')}"), ticks=10)
    step("the hen is sent home", lambda: crosses(to_home(one("middle"), -2.0)), ticks=20, run=2)
    over("nobody is left")
    # All of them named at once: who sits on one that has gone is no more when its turn comes, and who is named first of all gets off. (They
    # look north, away from their seats: so the higher one is the further it is from the console, in either dimension's measure.)
    step("B goes to the nether again", lambda: crosses(to_nether(name_b, 0.0)), ticks=20)
    for sort, first in (("nearest", "lowest"), ("furthest", "highest")):
        step(f"three on each other, for the {first} first", lambda: (
            summon("pig", 0, 0, 4, "low", yaw=180.0), summon("chicken", 0, 0, 6, "middle", yaw=180.0), summon("silverfish", 0, 0, 7, "top", yaw=180.0),
            cmd(f"ride {one('middle')} mount {one('low')}"), cmd(f"ride {one('top')} mount {one('middle')}")), run=2)
        step("...are sent to the nether, by all their names", lambda: cmd(to_nether(f"@e[tag=ridden,sort={sort}]", 3.0)), ticks=20, run=2)
        step("...and are no more", lambda: cmd("kill @e[tag=ridden]"), run=22)
    step("B comes home", lambda: crosses(f"execute in minecraft:overworld run tp {name_b} {at(0, 0, 0)}"), ticks=20)

    # ---- what a client says of what it steers
    section[0] = "moves"
    px, py, pz = home[0], home[1], home[2] + 4.0
    step("a saddled pig, a stone and a step to the east; B has a carrot on a stick", lambda: (
        fill(3, 0, 4, 3, 0, 4, "stone"), fill(0, 0, 7, 0, 0, 7, "stone"), b.give(36, "kCarrotOnAStick"), b.select(0),
        summon("pig", 0, 0, 4, "it", STILL + ',equipment:{saddle:{id:"minecraft:saddle",count:1}}', EAST)), run=1)
    step("B says where the pig is, and does not sit on it", lambda: b.steer(px + 0.5, py, pz))
    step("B gets on", lambda: cmd(f"ride {name_b} mount {one('it')}"), ticks=10)
    step("half a block east", lambda: b.steer(px + 0.5, py, pz))
    step("...another, turned", lambda: b.steer(px + 1.0, py, pz + 0.25, -60.0))
    step("a third of a block into the stone", lambda: b.steer(px + 2.4, py, pz))
    step("a tenth of a block into it", lambda: b.steer(px + 2.15, py, pz))
    step("beside it", lambda: b.steer(px + 2.0, py, pz))
    step("eleven blocks at once", lambda: b.steer(px - 9.0, py, pz))
    step("nine and a half", lambda: b.steer(px - 7.5, py, pz))
    step("...and back", lambda: b.steer(px, py, pz))
    step("up, into the air", lambda: b.steer(px, py + 2.0, pz, ground=False))
    step("...and down", lambda: b.steer(px, py, pz))
    step("through the ground", lambda: b.steer(px, py - 1.5, pz))
    step("onto the step", {0: lambda: b.steer(px, py, pz + 1.8), 2: lambda: b.steer(px, py + 1.0, pz + 2.6)})
    step("...and off it", lambda: b.steer(px, py, pz))
    step("two in one tick", lambda: (b.steer(px + 0.5, py, pz), b.steer(px + 1.0, py, pz)))
    step("angles that go round", lambda: b.steer(px + 1.0, py, pz, 725.0))
    step("the carrot is put away: B does not steer", lambda: b.select(1))
    step("...and says it all the same", lambda: b.steer(px + 1.3, py, pz), ticks=30)
    step("...far off", lambda: b.steer(px + 4.0, py, pz))
    step("the carrot again", lambda: b.select(0))
    step("...it steers", lambda: b.steer(px, py, pz))
    over("the pig is gone")
    step("one without a saddle: B sits on it and does not steer", lambda: (
        summon("pig", 0, 0, 4, "it", yaw=EAST), cmd(f"ride {name_b} mount {one('it')}")), ticks=10)
    step("...", lambda: b.steer(px + 3.0, py, pz))
    step("a place that is no number: B is sent off", lambda: b.steer(float("nan"), py, pz), ticks=12)
    step("the ground as it was", lambda: (cmd("kill @e[tag=ridden]"), fill(3, 0, 4, 3, 0, 4, "air"), fill(0, 0, 7, 0, 0, 7, "air")), run=22)

    cmd("difficulty peaceful")
    cmd(f"deop {name_a}")
    lock.sync()
    lock.close()
    with open(out_path, "w") as f:
        json.dump({"ids": {"A": a.entity_id, "B": b.entity_id}, "uuids": {"A": mc.offline_uuid(name_a), "B": mc.offline_uuid(name_b)},
                   "home": home, "there": there, "steps": steps}, f, indent=1)
    a.c.close()
    b.c.close()
    print(f"wrote {out_path}: A is entity {a.entity_id}, B is {b.entity_id}")


# ----------------------------------------------------------------------------- diff

def _said(v) -> str:
    """A line as its key and what is put in it: how it is written to the letter is command_probe.py's."""
    if isinstance(v, dict):
        with_ = "(" + ", ".join(map(_said, v["with"])) + ")" if "with" in v else ""
        return str(v.get("translate", v.get("text", ""))) + with_ + "".join(map(_said, v.get("extra", [])))
    return str(v)


def _turn(angle: float) -> str:
    """An angle as near as a packet of a turn says it (Mth.packDegrees)."""
    return f"{math.floor(angle * 256.0 / 360.0) % 256 * 360.0 / 256.0:g}"


def _normalise(rec: dict, who: str) -> dict[str, list]:
    own = rec["ids"][who]
    letters = {uuid: letter for letter, uuid in rec["uuids"].items()}
    names = {own: who}      # by the number an entity has now; and by its UUID, which it keeps:
    called: dict = {}
    counts: dict = {}
    seen = Seen(own)
    middle = [rec["home"]]  # of the dimension it is in
    stood: dict = {}        # how each stood when it was last said
    out: dict = {}

    def rel(pos, exact: bool = False) -> str:
        """From the middle of all this: as the double it is, or as near as a move says it (VecDeltaCodec)."""
        return "(" + ", ".join(repr(p - h) if exact else f"{mc.java_round((p - h) * 4096.0) / 4096.0:g}" for p, h in zip(pos, middle[0])) + ")"

    def near(pos) -> bool:
        return abs(pos[0] - middle[0][0]) <= 64 and abs(pos[2] - middle[0][2]) <= 64

    def read(h: str):
        return mc.Reader(bytes.fromhex(h))

    def stands(eid: int, part: str) -> str:
        e = seen.entities[eid]
        on = next((v for v, o in seen.entities.items() if eid in o.passengers), None)
        # (Who sits on something is told how it is turned and no place.)
        row = f"on {names[on]}" if on is not None else f"at {rel(e.pos)}"
        if part == "hurt":      # (a pig that thinks looks where it likes - and is as healthy as it is said to be, or as any)
            whole = {"pig": 10.0, "chicken": 4.0}.get(KINDS[e.type])
            if whole is not None:
                row += f" health {e.data.get(HEALTH, (0, whole))[1]:g}"
        else:
            row += f" turned {_turn(e.yaw)} {_turn(e.pitch)}"
        if names[eid] in ("A", "B"):
            row += f" pose {POSES.get(e.data.get(POSE, (0, 0))[1])}"
        return row + (f" carries {[names.get(i, '?') for i in e.passengers]}" if e.passengers else "")

    for n, st in enumerate(rec["steps"]):
        packets = st.get(who, [])
        # Who comes in this step, by kind and by where: that is what they are called by.
        news, dimension = [], middle[0]
        for name, h in packets:
            if name == "respawn":
                r = read(h)
                r.varint()
                dimension = rec["there"] if r.str() == "minecraft:the_nether" else rec["home"]
            elif name == "add_entity":
                r = read(h)
                eid, uuid, kind, pos = r.varint(), r.uuid(), r.varint(), (r.f64(), r.f64(), r.f64())
                # (An item and an orb that somebody sits on - part seats - are not told from what the dead leave: B is sent to who
                # sits there, and that is what is compared.)
                if uuid not in letters and KINDS[kind] not in ("item", "experience_orb"):
                    news.append((KINDS[kind], [round(p - h_, 3) for p, h_ in zip(pos, dimension)], uuid))
        for kind, _, uuid in sorted(news):
            if uuid not in called:
                counts[kind] = counts.get(kind, 0) + 1
                called[uuid] = f"{kind} {counts[kind]}"
        happened, said, gone, told_where = [], [], [], False
        for name, h in packets:
            r = read(h)
            if name == "respawn":
                r.varint()
                into = r.str()
                middle[0] = rec["there"] if into == "minecraft:the_nether" else rec["home"]
                seen.entities.clear()
                names = {own: who}
                stood.clear()
                happened.append((name, into))
            elif name == "add_entity":
                eid, uuid, _, pos = r.varint(), r.uuid(), r.varint(), (r.f64(), r.f64(), r.f64())
                its = letters.get(uuid) or called.get(uuid)
                if its is None or not (near(pos) or uuid in letters):
                    continue
                names[eid] = its
                seen.entities.pop(eid, None)
                seen.apply(name, read(h))
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if eid in seen.entities:
                        del seen.entities[eid]
                        for e in seen.entities.values():
                            if eid in e.passengers:
                                e.passengers.remove(eid)
                        gone.append((name, names.pop(eid)))
                        stood.pop(eid, None)
            elif name == "set_passengers":
                eid, on = r.varint(), [r.varint() for _ in range(r.varint())]
                if eid not in seen.entities:
                    continue
                concerns = own in on or own in seen.entities[eid].passengers
                seen.apply(name, read(h))
                row = (name, f"{names[eid]}: {[names.get(i, '?') for i in on]}")
                if concerns and (not happened or happened[-1] != row):
                    happened.append(row)
            elif name == "player_position":
                r.varint()
                pos, delta = (r.f64(), r.f64(), r.f64()), (r.f64(), r.f64(), r.f64())
                rot = (r.f32(), r.f32())
                happened.append((name, f"{rel(pos, True)} moving {delta} turned {rot} relative {r.i32():#x}"))
            elif name == "move_vehicle":
                row = (name, f"{rel((r.f64(), r.f64(), r.f64()), True)} turned {r.f32():g} {r.f32():g}")
                if row not in happened:
                    happened.append(row)
            elif name == "system_chat":
                value = r.nbt()
                line = _said(value)
                # (What the console did is told to who is an operator; and what is good for an advancement is no part of this.)
                if not line.startswith(("chat.type.", "multiplayer.player.")):
                    said.append((name, line))
            elif name == "damage_event":
                eid, kind = r.varint(), r.varint()
                if eid in names and st["part"] == "hurt":       # (elsewhere it is a zombie that the sun shines on)
                    happened.append((name, f"{names[eid]} type {kind}"))
            elif name == "set_health":
                row = (name, f"{r.f32():g} food {r.varint()}")
                happened = [it for it in happened if it[0] != name] + [row]     # (how it is in the end)
            elif name in ("update_mob_effect", "remove_mob_effect"):
                eid = r.varint()
                if eid == own or eid not in names:
                    continue
                effect = EFFECTS.get(r.varint(), "?")
                happened.append((name, f"{names[eid]} {effect}" + (f" {r.varint()}" if name == "update_mob_effect" else "")))
            elif name == "disconnect":
                happened.append((name, _said(r.nbt())))
            elif name in mc.ENTITY_PACKETS:
                eid = r.varint()
                if eid == own and name == "set_entity_data":
                    seen.own_data.update(mc.read_entity_data(r))
                elif eid in seen.entities:
                    seen.apply(name, read(h))
        now = []
        for eid in sorted(seen.entities, key=lambda i: names[i]):
            row = stands(eid, st["part"])
            if stood.get(eid) != row:
                stood[eid] = row
                now.append(("now", f"{names[eid]} {row}"))
        if st["part"] == "across":
            # (In which order the tracker shows the three of them is each server's own, and here they come a loop behind B's own tick.)
            happened = ([it for it in happened if it[0] != "set_health" and not (it[0] == "set_passengers" and "'?'" in it[1])] +
                        [it for it in happened if it[0] == "set_health"])
        pose = POSES.get(seen.own_data.get(POSE, (0, 0))[1])
        if stood.get("own", "Standing") != pose:
            stood["own"] = pose
            now.append(("now", f"its own pose {pose}"))
        # What its client has of what it sits on: how fast that goes. (Of the rest a vanilla server says what somebody has asked for yet.)
        mount = next((eid for eid, e in seen.entities.items() if own in e.passengers), None)
        if mount is not None and st["part"] == "told":
            base, modifiers = seen.entities[mount].attributes.get(mc.ATTRIBUTE["kMovementSpeed"], (None, []))
            now.append(("knows", f"of {names[mount]}: it goes {base} {sorted(modifiers)}"))
        out[f"{n}. {st['step']}"] = [] if who in st["unseen"] else happened + said + now + sorted(gone)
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
