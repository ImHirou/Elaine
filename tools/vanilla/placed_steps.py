# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server say of what is put against a block and stays there? The parts "frames", "maps", "paintings", "cushions" and "stands" of
entity_probe.py (`tools/vanilla/compare.py entity_probe -k frames`): the script, and what is kept of it.

B acts, A is an operator and watches. The game stands still but for the ticks a step asks for (pace.py), and what is recorded
of a step is what holds however the packets of it fell: what is there at its end that was not (its type, where, the number
that came with it, how it is turned, its data), what is gone, whose data changed and to what; and in their order the sounds,
the events, the blocks that changed, what B's own slots came to hold, what `/data get` answered A.

  * An item that drops is thrown by a draw: where it appeared is compared, not how fast.
  * A painting by its item alone is one of the largest that fit, by a draw: how large it is, not which.
"""
from __future__ import annotations

import math
import re
import struct
import zlib

import mcproto as mc
from command_probe import _entries, _plain
from mcproto import varint
from pace import Lockstep
from swing_probe import Hands, _sound_names, _stack


def _in_order(value):
    """The keys of a tag have none."""
    if isinstance(value, dict):
        return {key: _in_order(value[key]) for key in sorted(value)}
    return type(value)(map(_in_order, value)) if isinstance(value, (list, tuple)) else value


def _stacked(stack):
    return _in_order(_stack(stack))

DOWN, UP, NORTH, SOUTH, WEST, EAST = range(6)
KINDS = {mc.ENTITY_TYPE[k]: label for k, label in (
    ("kItemFrame", "frame"), ("kGlowItemFrame", "glowing"), ("kPainting", "painting"), ("kItem", "item"),
    ("kArmorStand", "stand"), ("kCushion", "cushion"))}
LOGGED = {"add_entity", "remove_entities", "set_entity_data", "entity_event", "sound", "level_event", "level_particles", "block_update",
          "section_blocks_update", "container_set_slot", "container_set_content", "set_player_inventory", "system_chat", "set_equipment",
          "set_held_slot", "move_entity_pos", "move_entity_pos_rot", "move_entity_rot", "entity_position_sync", "teleport_entity",
          "bundle_delimiter", "damage_event", "hurt_animation", "map_item_data"}
VARIANTS = mc.load_registry("painting_variant")
ITEM_NAMES = {v: k for k, v in mc.ITEM.items()}
SIZES = [tuple(map(int, m)) for m in re.findall(r"^    \{(\d+), (\d+), (?:true|false)\},", (mc._gen_dir() / "entities.hpp").read_text(), re.M)]


class Acting(Hands):
    logged = LOGGED

    def say(self, command: str) -> None:
        self.c.send("chat_command", mc.mc_str(command))

    def interact(self, eid: int, hand: int = 0, at: tuple = (0.0, 0.0, 0.0), crouches: bool = False) -> None:
        self.c.send("interact", varint(eid) + varint(hand) + mc.lp_vec3(at) + (b"\x01" if crouches else b"\x00"))

    def pick(self, eid: int) -> None:
        self.c.send("pick_item_from_entity", varint(eid) + b"\x00")


class Eyes:
    """What a bot holds of the entities a part is about, and its log as rows."""

    def __init__(self, bot: Acting, origin: tuple):
        self.bot, self.origin, self.read = bot, origin, 0
        self.entities: dict = {}
        self.sounds = _sound_names()
        self.before: dict = {}                  # as of the last rows(): of each entity its label and its data
        self.happened: list = []
        self.moved: set = set()

    def rel(self, pos) -> list:
        return [v - o for v, o in zip(pos, self.origin)]

    def near(self, pos) -> bool:
        return abs(pos[0] - self.origin[0]) <= 24 and abs(pos[2] - self.origin[2]) <= 24

    def data(self, e: dict, drawn: bool) -> dict:
        shown = {}
        for index, (ser, value) in sorted(e["data"].items()):
            if ser == mc.SERIALIZER["kItemStack"]:
                value = str(_stacked(value))
            elif ser == mc.SERIALIZER["kPaintingVariant"]:
                value = list(SIZES[value]) if drawn else VARIANTS[value]
            shown[str(index)] = value
        if KINDS[e["type"]] == "painting" and drawn:        # (that of the first there is, which nobody is told)
            shown.setdefault("9", list(SIZES[0]))
        # Not compared: a stand's health where it is what its type is made with. A client makes one so, and is not told here
        # (Tracker::non_default); vanilla tells of whatever lives.
        if KINDS[e["type"]] == "stand" and shown.get("9") == 20.0:
            del shown["9"]
        if e["worn"]:
            shown["worn"] = {str(slot): str(_stacked(stack)) for slot, stack in sorted(e["worn"].items())}
        return shown

    def label(self, e: dict) -> str:
        kind = KINDS[e["type"]]
        if kind == "item":
            stack = e["data"].get(mc.ITEM_DATA["kItem"], (0, None))[1]
            return f"item {_stacked(stack)} at {self.rel(e['pos'])}"
        return f"{kind} at {self.rel(e['pos'])}"

    def take(self) -> None:
        """What has come since it was last read."""
        happened, moved = self.happened, self.moved
        for name, h in self.bot.log[self.read:]:
            r = mc.Reader(bytes.fromhex(h))
            if name == "add_entity":
                eid, _, kind = r.varint(), r.uuid(), r.varint()
                pos = (r.f64(), r.f64(), r.f64())
                mc.read_lp_vec3(r)
                turned = [r.i8(), r.i8(), r.i8()]
                if kind in KINDS and self.near(pos):
                    self.entities[eid] = {"type": kind, "pos": pos, "turned": turned, "said": r.varint(), "data": {}, "worn": {}}
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    self.entities.pop(eid, None)
            elif name == "set_entity_data":
                eid = r.varint()
                if eid in self.entities:
                    self.entities[eid]["data"].update(mc.read_entity_data(r))
            elif name in ("move_entity_pos", "move_entity_pos_rot", "move_entity_rot", "entity_position_sync", "teleport_entity"):
                # (Whether anything moved it, and where an exact one says it is: a forced update that moves nothing falls when it falls.)
                eid = r.varint()
                if eid in self.entities and KINDS[self.entities[eid]["type"]] != "item" and name == "entity_position_sync" and r.varint() == 0:
                    moved.add((self.label(self.entities[eid]), str(self.rel((r.f64(), r.f64(), r.f64())))))
            elif name == "set_equipment":
                eid = r.varint()
                while True:
                    slot = r.u8()
                    stack = mc.read_item(r)
                    if eid in self.entities:
                        self.entities[eid]["worn"][slot & 0x7F] = stack
                        if stack is None:
                            del self.entities[eid]["worn"][slot & 0x7F]
                    if not slot & 0x80:
                        break
            elif name == "level_particles":
                happened.append(["particles", h[-8:]])       # (which, by its last bytes: a block's state)
            elif name == "entity_event":
                eid, event = r.i32(), r.u8()
                if eid in self.entities:
                    happened.append(["event", self.label(self.entities[eid]), event])
            elif name == "sound":
                holder, source = r.varint(), r.varint()
                pos = (r.i32() / 8, r.i32() / 8, r.i32() / 8)
                event = self.sounds.get(holder - 1, str(holder - 1))
                if self.near(pos) and event.startswith(("entity.item_frame", "entity.glow_item_frame", "entity.painting", "entity.armor_stand", "entity.cushion", "entity.generic.burn", "item.armor", "block.")) and not event.endswith(".step"):
                    volume, pitch = r.f32(), r.f32()
                    if event.startswith(("block.piston", "block.shulker_box", "entity.generic.burn")):
                        pitch = "(drawn)"
                    happened.append(["sound", event, source, self.rel(pos), volume, pitch])
            elif name == "block_update":
                pos = mc.unpack_block_pos(r.u64())
                if self.near(pos) and pos[1] >= self.origin[1]:
                    happened.append(["block", self.rel(pos), r.varint()])
            elif name == "container_set_slot":
                r.varint(), r.varint()
                happened.append(["slot", r.i16(), str(_stacked(mc.read_item(r)))])
            elif name == "set_player_inventory":
                happened.append(["inventory", r.varint(), str(_stacked(mc.read_item(r)))])
            elif name == "set_held_slot":
                happened.append(["held", r.varint()])
            elif name == "system_chat":
                said = r.nbt()
                if isinstance(said, dict) and said.get("translate") in ("commands.data.entity.query", "commands.data.block.query"):
                    shown_tag = _plain(said["with"][-1])
                    if shown_tag.startswith("{"):
                        entries = _entries(shown_tag)
                        entries.pop("UUID", None)
                        entries.pop("attributes", None)     # (in the order of a set)
                        for key in ("Pos", "block_pos"):
                            if key in entries:
                                numbers = [float(v) for v in re.findall(r"-?\d+(?:\.\d+)?(?:E-?\d+)?", entries[key])]
                                entries[key] = str(self.rel(numbers))
                        shown_tag = str(sorted(entries.items()))
                    happened.append(["data get", shown_tag])
        self.read = len(self.bot.log)

    def rows(self, drawn: bool = False) -> list:
        """What is another than when this was asked last, and what has happened since."""
        self.take()
        before = {eid: label for eid, (label, _) in self.before.items()}
        happened, self.happened, moved, self.moved = self.happened, [], self.moved, set()
        now = {eid: self.label(e) for eid, e in self.entities.items()}
        out = []
        for eid, e in self.entities.items():
            if eid not in before:
                out.append(["new", now[eid], e["said"], e["turned"] if KINDS[e["type"]] != "item" else "", self.data(e, drawn)])
            elif self.data(e, drawn) != self.before[eid][1]:
                out.append(["told", now[eid], self.data(e, drawn)])
        out += [["gone", label] for eid, label in before.items() if eid not in now]
        self.before = {eid: (now[eid], self.data(e, False)) for eid, e in self.entities.items()}
        return sorted(out, key=str) + sorted([["moved", *m] for m in moved]) + happened


IDLE: list = []         # the steps that did not do what they say (note), for whoever has written the rest down (entity_probe.record)


def record_placed(lock: Lockstep, a: Acting, b: Acting, only) -> list:
    """[(the step, what A was told of it, and what B was)]: `only`, which of the parts are asked for."""
    x0, y0, z0 = (math.floor(v) for v in b.pos)
    eyes = {"A": Eyes(a, (x0, y0, z0)), "B": Eyes(b, (x0, y0, z0))}
    out: list = []
    con = lock.console
    part = [""]

    idle = IDLE

    def note(name: str, rows: list, nothing: bool = False) -> None:
        """A step has a name of its own: the diff finds it by that. One in which nothing happens says so (`nothing`): two servers
        that both do nothing are the same, and a script that does not do what it says is not seen by that."""
        name = f"{part[0]} {len(out)}: {name}"
        if nothing == bool(rows):
            idle.append(name)
        out.append((name, rows))
        print(f"{name}: {len(rows)}")

    def at(dx: float, dy: float, dz: float) -> str:
        return f"{x0 + dx} {y0 + dy} {z0 + dz}"

    def block(dx: int, dy: int, dz: int) -> tuple:
        return (x0 + dx, y0 + dy, z0 + dz)

    def step(name: str, *actions, run: int = 0, drawn: bool = False, nothing: bool = False) -> None:
        """Each action in a loop of its own, then the ticks."""
        for action in actions:
            action()
            lock.sync()
        if run:
            lock.run(run)
        lock.sync()
        lock.mark()
        lock.mark()
        rows = [["A", *row] for row in eyes["A"].rows(drawn)]
        # (Of the entities and the sounds B is told what A is.)
        rows += [["B", *row] for row in eyes["B"].rows(drawn) if row[0] in ("slot", "inventory", "held")]
        # (The blocks of a section are told in the order of a set. Where what was broken lands is drawn.)
        blocks = iter(sorted((row for row in rows if row[1] == "block"), key=str))
        rows = [next(blocks) if row[1] == "block" else row for row in rows]
        if drawn:
            rows = [[*row[:2], re.sub(r"^(item .*) at \[[^]]*\]$", r"\1", row[2]), *row[3:]] if row[1] in ("new", "gone") else row for row in rows]
        for row in rows:
            if row[1] == "new" and row[2].startswith("stand") and 0 <= row[4][2] < 5:
                row[4] = [*row[4][:2], "(drawn)"]       # (its head's own turn: LivingEntity's "Math.random() * 6.2831855f", taken for degrees)
        note(name, rows, nothing)

    def last(kind: str = None) -> int:
        """The entity of that kind that came last."""
        eyes["B"].take()
        there = [eid for eid, e in eyes["B"].entities.items() if (KINDS[e["type"]] != "item" if kind is None else KINDS[e["type"]] == kind)]
        return max(there, default=1 << 30)      # (one that nobody has: nothing comes of it, and the rows say so)

    def newest(kind: str = None):
        return lambda: last(kind)

    def click(pos: tuple, face: int, cursor=(0.5, 0.5, 0.5), hand: int = 0):
        return lambda: b.use_on(block(*pos), hand, face, cursor)

    def hand_on(hand: int = 0, kind: str = None, at=(0.0, 0.0, 0.0)):
        return lambda: b.interact(last(kind), hand, at)

    def hit(kind: str = None):
        return lambda: (b.attack(last(kind)), b.punch())

    def mode(name: str):
        return lambda: con(f"gamemode {name} {b.name}")

    def clean():
        con("kill @e[type=item_frame]"), con("kill @e[type=glow_item_frame]"), con("kill @e[type=painting]")
        con("kill @e[type=cushion]")
        con("kill @e[type=item]")

    def cleared():
        """Nothing hangs or lies about; it is told, and is no step's."""
        clean()
        lock.sync()
        clean()      # (what the frames dropped)
        lock.sync()
        lock.run(1)
        lock.sync()
        for e in eyes.values():
            e.rows()

    def stocked(*stacks: tuple) -> None:
        """B, a survivor again, has these: a slot, an item and how many - no more than one stack holds, or a creative client is not given it."""
        mode("creative")()
        lock.sync()                                     # (...nor is anything who is no creative player yet)
        for slot, item, count in stacks:
            b.give(slot, item, count)
        survives()

    def survives() -> None:
        """...with the first of them in its hand. What was told by then is no step's."""
        lock.sync()
        mode("survival")()
        b.select(0)
        lock.sync()
        for e in eyes.values():
            e.rows()

    def walls():
        """A wall of stone three blocks south of B, nine wide and five high, and nothing before it."""
        con(f"fill {at(-6, 0, -2)} {at(6, 7, 8)} minecraft:air")
        con(f"fill {at(-6, -1, -2)} {at(6, -1, 8)} minecraft:stone")
        con(f"fill {at(-4, 0, 3)} {at(4, 4, 3)} minecraft:stone")
        cleared()

    def data(kind: str, *path: str):
        return lambda: a.say(f"data get entity @e[type={kind},limit=1,sort=nearest] {' '.join(path)}".rstrip())

    def summon(what: str, dx: float, dy: float, dz: float, nbt: str = ""):
        return lambda: con(f"summon {what} {at(dx, dy, dz)} {nbt}".rstrip())

    con(f"op {a.name}")
    con("gamerule minecraft:spawn_mobs false")
    con("gamerule minecraft:random_tick_speed 0")
    mode("creative")()
    walls()

    if any(word in "frames" for word in only):
        part[0] = "frames"
        for slot, item, count in ((36, "kItemFrame", 64), (37, "kGlowItemFrame", 16), (38, "kDiamondSword", 1), (39, "kStone", 5),
                                  (40, None, 1), (45, "kApple", 3)):
            b.give(slot, item, count)
        lock.sync()                                     # (a console's line is run ahead of the packets of its loop)
        survives()
        step("a frame on a wall", click((0, 1, 3), NORTH))
        step("...and one where there is one", click((0, 1, 3), NORTH), nothing=True)
        step("on the floor", click((1, -1, 1), UP))
        step("...a glowing one beside it, as it is another place", lambda: b.select(1), click((2, -1, 1), UP))
        con(f"setblock {at(0, 3, 1)} minecraft:stone")
        lock.sync()
        step("under a ceiling", click((0, 3, 1), DOWN))
        step("against its four sides", *(click((0, 3, 1), face) for face in (SOUTH, WEST, EAST)))
        b.c.send("player_input", bytes([0x20]))         # (crouching: a click on a repeater or a chest is the frame's)
        for dx, dz, what in ((-2, 1, "oak_slab"), (-3, 1, "oak_fence"), (-4, 1, "repeater"), (-5, 1, "glass"), (-6, 1, "torch"), (3, 1, "white_carpet"),
                             (4, 1, "chest"), (5, 1, "snow[layers=2]")):
            con(f"setblock {at(dx, 0, dz)} minecraft:{what}")
            step(f"against {what}: its side, its top", lambda: b.select(0), click((dx, 0, dz), NORTH), click((dx, 0, dz), UP))
        b.c.send("player_input", bytes([0x00]))
        walls()

        step("one more, and what it says of itself", click((0, 1, 3), NORTH), data("item_frame"))
        step("nothing in the hand: nothing in it", lambda: b.select(4), hand_on(), nothing=True)
        step("a sword goes in", lambda: b.select(2), hand_on())
        step("...the hand is empty, and turns it", hand_on())
        step("...seven times more", *([hand_on()] * 7))
        step("...with a stack in the hand as well", lambda: b.select(3), hand_on())
        step("what it says of itself", data("item_frame"))
        step("a hit takes the sword out", hit())
        step("...another the frame down", hit())
        step("...a frame again, and an apple out of the other hand", lambda: b.select(0), click((0, 1, 3), NORTH), hand_on(1))
        step("one of five stones, for the apple", hit(), lambda: b.select(3), hand_on())
        step("a creative player takes it out: nothing is dropped", mode("creative"), hit())
        step("...nor of the frame", hit())
        step("a creative player hangs one, puts a stone in: as many as before", lambda: b.select(0), click((0, 1, 3), NORTH),
             lambda: b.select(3), hand_on())
        step("it is picked: what is in it", lambda: b.select(5), lambda: b.pick(last()))
        step("...and an empty one: the frame", hit(), lambda: b.select(6), lambda: b.pick(last()))
        cleared()

        # ---- by the console: what a tag says
        step("summoned bare: it faces down, in its block", summon("item_frame", 0.2, 2.9, 1.7), data("item_frame"))
        step("...with all there is", clean, summon("item_frame", 1, 1, 2, "{Facing:2b,ItemRotation:13b,ItemDropChance:0.0f,Invisible:1b,"
                                                  "Item:{id:\"minecraft:apple\",count:7},CustomName:\"Bob\",Tags:[\"t\"]}"), data("item_frame"))
        step("...what is in it is never dropped", mode("survival"), lambda: b.select(4), hit("frame"))
        step("...and it is, by its name", hit("frame"))
        cleared()                                       # (who picks up what fell is chance)
        step("a fixed one, that hangs on nothing", summon("item_frame", 1, 2, 1, "{Facing:4b,Fixed:1b,Item:{id:\"minecraft:apple\",count:1}}"))
        step("...is not turned, nor hurt", hand_on(), hit(), run=110, nothing=True)
        step("...but by a creative player", mode("creative"), hit())
        step("one that nothing hurts", summon("item_frame", 1, 1, 2, "{Facing:2b,Invulnerable:1b}"), mode("survival"), hit("frame"))
        step("...but a creative player", mode("creative"), hit("frame"))
        step("silent", summon("item_frame", 1, 1, 2, "{Facing:2b,Silent:1b,Item:{id:\"minecraft:apple\",count:1}}"))
        step("...turned", hand_on())
        step("...and taken down", hit(), hit())
        step("Facing by more than there are", summon("item_frame", 1, 1, 2, "{Facing:9b}"), data("item_frame", "Facing"))
        cleared()
        step("sent a block up, and what it says", summon("item_frame", 1, 1, 2, "{Facing:2b}"), lambda: con(f"tp @e[type=item_frame] {at(1.2, 2.7, 2.3)}"),
             data("item_frame"))
        cleared()

        # ---- what takes it down
        def hangs_there():
            b.select(0)
            b.use_on(block(0, 1, 3), 0, NORTH, (0.5, 0.5, 0.5))
            lock.sync()
            for e in eyes.values():
                e.rows()

        mode("survival")()
        hangs_there()
        step("the wall behind it goes: a hundred ticks it hangs", lambda: con(f"setblock {at(0, 1, 3)} minecraft:air"), run=100)
        step("...and falls with the next", run=1)
        walls()
        hangs_there()
        step("a block comes where it is", lambda: con(f"setblock {at(0, 1, 2)} minecraft:stone"), run=100)
        step("...and one tick more", run=1)
        walls()
        hangs_there()
        step("water where it is: it stays", lambda: con(f"setblock {at(0, 1, 2)} minecraft:water"), run=101)
        walls()
        hangs_there()
        con(f"setblock {at(-1, 1, 2)} minecraft:piston[facing=east]")
        step("a piston pushes a block into it", lambda: con(f"setblock {at(-2, 1, 2)} minecraft:redstone_block"), run=3)
        walls()
        con(f"fill {at(-4, 0, 3)} {at(4, 4, 3)} minecraft:obsidian")
        con(f"fill {at(-9, -2, -9)} {at(9, -1, 9)} minecraft:obsidian")
        hangs_there()
        step("an apple into it, and TNT before it: both lie there", summon("item_frame", 2, 1, 2, "{Facing:2b,Item:{id:\"minecraft:apple\",count:1}}"),
             summon("tnt", 0.5, 1, 1.5, "{fuse:1}"), run=1)
        cleared()
        hangs_there()
        step("TNT in water: it hangs on", lambda: con(f"setblock {at(0, 1, 1)} minecraft:water"), summon("tnt", 0.5, 1, 1.5, "{fuse:3}"), run=3)
        walls()
        # What only pushes: a burst of wind, that hurts nobody - out of a wolf, which leaves nothing else behind -, and TNT where the
        # hurt is refused. (It is dead for twenty ticks and then gone; what falls is not picked up before ten.)
        hangs_there()
        step("a wolf dies before it, and wind bursts out of that: it falls", summon("wolf", 0.5, 0, 1.5, '{NoAI:1b,Tags:["wind"]}'),
             lambda: con("effect give @e[tag=wind] minecraft:wind_charged 60"), lambda: con("kill @e[tag=wind]"), run=22, drawn=True)
        cleared()
        step("one that nothing hurts, and TNT before it: it falls", summon("item_frame", 0, 1, 2, "{Facing:2b,Invulnerable:1b}"),
             summon("tnt", 0.5, 1, 1.5, "{fuse:1}"), run=1, drawn=True)
        cleared()
        step("...a fixed one stays", summon("item_frame", 0, 1, 2, "{Facing:2b,Fixed:1b}"), summon("tnt", 0.5, 1, 1.5, "{fuse:1}"), run=1)
        cleared()
        hangs_there()
        con(f"setblock {at(0, 0, 2)} minecraft:shulker_box")
        step("a shulker box under it is opened: the lid takes it down", click((0, 0, 2), NORTH), run=10, drawn=True)
        walls()                                         # (and with the box gone B looks into nothing any more)
        hangs_there()
        step("an arrow takes it down", summon("arrow", 0.5, 1.5, 0.5, "{Motion:[0.0d,0.0d,1.0d]}"), run=3)
        cleared()
        hangs_there()
        step("a snowball does not hurt, and takes it down as well", summon("snowball", 0.5, 1.5, 0.5, "{Motion:[0.0d,0.0d,1.0d]}"), run=3)
        cleared()
        hangs_there()
        step("/kill", lambda: con("kill @e[type=item_frame]"))
        step("/damage", hangs_there, lambda: con("damage @e[type=item_frame,limit=1] 1 minecraft:magic"))
        cleared()

        con(f"fill {at(-9, -2, -9)} {at(9, -1, 9)} minecraft:stone")
        mode("creative")()

        # ---- a comparator behind the block that it hangs on
        def reads():
            con(f"setblock {at(0, 0, 4)} minecraft:comparator[facing=north]")
            con(f"setblock {at(0, 0, 5)} minecraft:redstone_wire")

        reads()
        lock.sync()
        lock.run(4)
        step("a frame before a comparator's block", click((0, 0, 3), NORTH), run=4)
        step("a stone in it: one", lambda: b.select(3), hand_on(), run=4)
        step("turned: two", hand_on(), run=4)
        step("...to its eighth, and round", *([hand_on()] * 6), run=4)
        step("...and round", hand_on(), run=4)
        step("two of them there: none is read", summon("item_frame", 0, 0, 2, "{Facing:2b,Item:{id:\"minecraft:apple\",count:1},ItemRotation:4b}"),
             lambda: con(f"setblock {at(0, 0, 4)} minecraft:air"), reads, run=4)
        step("...the second gone", lambda: con("kill @e[type=item_frame,nbt={ItemRotation:4b}]"), run=4)
        step("taken out", hit(), run=4)
        walls()

    if any(word in "maps" for word in only):
        part[0] = "maps"
        # ---- a map in a frame: what is told of it, as each of the two has it at the end of a step.
        maps = {who: {"maps": {}} for who in "AB"}
        read = {who: len(bot.log) for who, bot in (("A", a), ("B", b))}

        def told_of_maps(name: str, *actions, loops: int = 60) -> None:
            """...after so many loops of a game that stands: what a map has to say is said by loops."""
            for action in actions:
                action()
                lock.sync()
            for _ in range(loops):
                lock.mark()
            rows = []
            for who, bot in (("A", a), ("B", b)):
                holder = type("Holder", (), maps[who])()
                for kind, h in bot.log[read[who]:]:
                    if kind == "map_item_data":
                        mc.Client.apply_map_packet(holder, mc.Reader(bytes.fromhex(h)))
                read[who] = len(bot.log)
                for number, m in enumerate(m for _, m in sorted(maps[who]["maps"].items())):       # (how many there were before is no matter)
                    colors = bytes(m["colors"])
                    # (Of the picture what lies about B: of what is further away vanilla loads the chunks, and here they are left out. Where
                    # on the map B is goes by the spot, which is another in every run: MapItemSavedData.createFresh.)
                    px, pz = (int(math.floor(v) + 64) % 128 for v in (b.pos[0], b.pos[2]))
                    near = b"".join(colors[z * 128 + max(px - 15, 0):z * 128 + min(px + 16, 128)] for z in range(max(pz - 15, 0), min(pz + 16, 128)))
                    rows.append([who, number, m["scale"], m["locked"], sorted(m["marks"] or [], key=str), zlib.crc32(near), sum(map(bool, near))])
            for e in eyes.values():
                e.rows()
            note(name, rows)

        mode("creative")()
        lock.sync()                                     # (...and who is no creative player yet is given nothing)
        for slot, item in ((36, "kMap"), (37, None), (38, None), (39, "kItemFrame"), (40, None)):
            b.give(slot, item)
        lock.sync()
        told_of_maps("B uses an empty map: it carries what it became", lambda: b.select(0), lambda: b.use(), lambda: b.select(1))
        number = max(maps["B"]["maps"])
        named = {"kMapId": varint(number)}
        told_of_maps("...in a frame, and in its hand", lambda: b.give(38, "kFilledMap", 1, named), lambda: b.select(3),
                     click((0, 1, 3), NORTH), lambda: b.select(2), hand_on())
        step("what is seen of the frame", data("item_frame", "Item.id"))
        told_of_maps("B carries it no more", lambda: b.give(37, None), lambda: b.give(38, None))
        told_of_maps("turned, it is the same", hand_on())
        told_of_maps("a second frame of it, on the floor", summon("item_frame", 2, 0, 1, '{Facing:1b,Item:{id:"minecraft:filled_map",'
                                                                  f'count:1,components:{{"minecraft:map_id":{number}}}}}}}'))
        told_of_maps("the first taken out of", lambda: b.attack(min((e for e, v in eyes["B"].entities.items() if KINDS[v["type"]] == "frame"), default=1 << 30)))
        told_of_maps("...the second is gone", lambda: con("kill @e[type=item_frame]"))
        told_of_maps("who has it in its hand again is on it, and no frame is", lambda: b.give(38, "kFilledMap", 1, named), lambda: b.select(2))
        # (Two in one block have one mark, and are on it in turn: what is compared is what is there when one is gone.)
        in_it = f'Item:{{id:"minecraft:filled_map",count:1,components:{{"minecraft:map_id":{number}}}}}'
        told_of_maps("of two in one block one goes: the other's mark is there", summon("item_frame", 0, 1, 2, "{Facing:2b," + in_it + "}"),
                     summon("item_frame", 0, 1, 2, '{Facing:1b,Tags:["low"],' + in_it + "}"), lambda: con("kill @e[type=item_frame,tag=low]"))
        told_of_maps("a stone that names the map leaves no mark", summon("item_frame", 3, 1, 2, '{Facing:2b,Item:{id:"minecraft:stone",count:1,'
                                                                         f'components:{{"minecraft:map_id":{number}}}}}}}'))
        b.give(38, None)
        walls()

    if any(word in "paintings" for word in only):
        part[0] = "paintings"
        def variant(name: str) -> dict:
            return {"kPaintingVariant": varint(VARIANTS.index("minecraft:" + name) + 1)}

        mode("creative")()
        for i, name in enumerate((None, "kebab", "wither", "skeleton", "wanderer", "sunset", "earth")):
            b.give(36 + i, "kPainting", 64, variant(name) if name else None)
        lock.sync()
        survives()
        step("on the floor, and under a ceiling: nowhere", click((1, -1, 1), UP), nothing=True)
        con(f"fill {at(-4, 0, 3)} {at(4, 4, 3)} minecraft:air")
        for width, height in ((1, 1), (2, 1), (1, 2), (2, 2), (3, 3), (4, 3), (4, 4)):
            con(f"fill {at(0, 1, 3)} {at(width - 1, height, 3)} minecraft:stone")
            lock.sync()
            for dx, dy in {(0, 1), (width - 1, height), (width // 2, (height + 1) // 2)}:
                step(f"on a wall of {width} by {height}, at {dx} {dy}: one of the largest", click((dx, dy, 3), NORTH), drawn=True)
                cleared()
        walls()
        for i, name in enumerate(("kebab", "wither", "skeleton", "wanderer", "sunset", "earth")):
            step(f"{name}, which its item says", lambda: b.select(i + 1), click((0, 2, 3), NORTH), data("painting"))
            cleared()
        # (Walls on the other three sides of B, each three blocks off.)
        con(f"fill {at(3, 0, -2)} {at(3, 3, 2)} minecraft:stone")
        con(f"fill {at(-3, 0, -2)} {at(-3, 3, 2)} minecraft:stone")
        con(f"fill {at(-2, 0, -3)} {at(2, 3, -3)} minecraft:stone")
        lock.sync()
        for face, name in ((SOUTH, "south"), (WEST, "west"), (EAST, "east")):
            step(f"wither to the {name}", lambda: b.select(2), click({SOUTH: (0, 1, -3), WEST: (3, 1, 0), EAST: (-3, 1, 0)}[face], face), data("painting"))
            cleared()
        con(f"fill {at(-2, 0, -3)} {at(2, 3, -3)} minecraft:air")
        walls()
        step("too near to an edge for what the item says: nothing", lambda: b.select(3), click((4, 4, 3), NORTH), nothing=True)
        step("kebab beside kebab, and in one place", lambda: b.select(1), click((0, 2, 3), NORTH), click((1, 2, 3), NORTH), click((0, 2, 3), NORTH))
        step("a survivor's hit: the painting, and not which", hit())
        step("a creative player's: nothing", mode("creative"), hit())
        cleared()
        step("picked: a painting", lambda: b.select(5), click((0, 2, 3), NORTH), lambda: b.select(8), lambda: b.pick(last()), drawn=True)
        cleared()
        step("summoned bare", summon("painting", 1.7, 2.2, 1.1), data("painting"))
        step("...with all there is", clean, summon("painting", 0, 2, 2, "{facing:2b,variant:\"minecraft:pointer\",CustomName:\"Bob\"}"), data("painting"))
        step("...its name is what drops", mode("survival"), hit("painting"))
        step("a variant that is none, a facing beyond the four", summon("painting", 0, 2, 2, "{facing:7b,variant:\"minecraft:nothing\"}"), data("painting"))
        cleared()
        step("sent two blocks up", summon("painting", 0, 1, 2, "{facing:2b,variant:\"minecraft:wither\"}"),
             lambda: con(f"tp @e[type=painting] {at(0.4, 3.7, 2.3)}"), data("painting"))
        cleared()
        step("wither, and a corner of its wall goes: a hundred ticks", lambda: b.select(2), click((0, 2, 3), NORTH), run=1)
        step("...it hangs", lambda: con(f"setblock {at(0, 3, 3)} minecraft:air"), lambda: con(f"setblock {at(1, 3, 3)} minecraft:air"),
             lambda: con(f"setblock {at(-1, 3, 3)} minecraft:air"), run=99)
        step("...it falls", run=1)
        walls()
        step("a frame where a painting is", click((0, 2, 3), NORTH), summon("item_frame", 0, 2, 2, "{Facing:2b}"), run=101)
        walls()

    if any(word in "cushions" for word in only):
        part[0] = "cushions"

        def cushions() -> None:
            stocked((36, "kRedCushion", 16), (37, "kWhiteCushion", 8), (38, "kStone", 1), (45, None, 1))

        cushions()
        for yaw in (0.0, 44.0, 46.0, 200.0, -91.0):
            step(f"put there by one who looks {yaw} round", lambda: b.look(yaw, 30.0), click((1, -1, 1), UP, (0.3, 1.0, 0.8)), data("cushion"))
            cleared()
        step("one where one is, and one beside it", *([click((1, -1, 1), UP, (0.5, 1.0, 0.5))] * 2), click((2, -1, 1), UP, (0.5, 1.0, 0.5)))
        # (No hand on it: in vanilla B sits down, and stands on it when it is gone; here nothing is ridden.)
        cleared()
        for what, up in (("oak_slab", 0.5), ("white_carpet", 0.0625), ("snow[layers=3]", 0.375), ("oak_fence", 1.0), ("cauldron", 0.25), ("cauldron", 1.0),
                         ("composter", 0.125), ("hopper", 0.6875), ("chest", 0.875), ("short_grass", 0.8), ("torch", 0.625), ("oak_stairs", 0.5),
                         ("glass", 1.0), ("farmland", 0.9375)):
            con(f"setblock {at(2, 0, 1)} minecraft:{what}")
            b.c.send("player_input", bytes([0x20]))
            cushions()
            for face, cursor in ((UP, (0.5, up, 0.5)), (NORTH, (0.5, 0.2, 0.0))):
                step(f"on {what} at {up}, {'its top' if face == UP else 'a side'}", click((2, 0, 1), face, cursor),
                     nothing=face != UP or (what in ("cauldron", "composter", "hopper") and up < 1.0))       # (the look meets its rim)
                cleared()
        b.c.send("player_input", bytes([0x00]))
        # Into what is hollow, by one who looks into it from above: Cushion's own look, against what stops a body in there.
        home = tuple(b.pos)
        for what, up in (("cauldron", 0.25), ("composter", 0.125), ("hopper", 0.6875)):
            con(f"setblock {at(2, 0, 1)} minecraft:{what}")
            cushions()
            mode("creative")()
            lock.sync()
            con(f"tp {b.name} {x0 + 2.5} {y0 + 1.5} {z0 + 1.5} 0 90")
            lock.sync()
            for e in eyes.values():
                e.rows()
            b.c.send("player_input", bytes([0x20]))     # (a hopper would be opened)
            step(f"into a {what}, from above", click((2, 0, 1), UP, (0.5, up, 0.5)))
            b.c.send("player_input", bytes([0x00]))
            con(f"tp {b.name} {home[0]} {home[1]} {home[2]} 0 30")
            lock.sync()
            cleared()
        walls()
        for above in ("stone", "glass", "oak_slab[type=top]", "oak_slab[type=bottom]"):
            step(f"on the ground, in {above}", lambda: con(f"setblock {at(1, 0, 1)} minecraft:{above}"), click((1, -1, 1), UP, (0.5, 1.0, 0.5)))
            cleared()
        walls()
        cushions()
        lay = click((1, -1, 1), UP, (0.5, 1.0, 0.5))
        step("a survivor's hit", lay, hit("cushion"))
        cleared()
        step("a creative player's", mode("creative"), lay, hit("cushion"))
        lay()
        lock.sync()
        for e in eyes.values():
            e.rows()
        step("...an adventurer's: nothing", mode("adventure"), hit("cushion"), nothing=True)
        mode("creative")()
        lock.sync()
        step("picked: its colour", lambda: b.select(6), lambda: b.pick(last("cushion")))
        cleared()
        b.select(0)
        lay()
        lock.sync()
        for e in eyes.values():
            e.rows()
        step("the ground under it goes", lambda: con(f"setblock {at(1, -1, 1)} minecraft:air"), run=100, nothing=True)
        step("...and one tick more", run=1)
        walls()
        lay()
        lock.sync()
        for e in eyes.values():
            e.rows()
        step("a stone where it is", lambda: con(f"setblock {at(1, 0, 1)} minecraft:stone"), run=101)
        walls()
        step("fire where it is", lay, lambda: con(f"setblock {at(1, 0, 1)} minecraft:fire"), run=101)
        walls()
        step("put into fire", lambda: con(f"setblock {at(1, -1, 1)} minecraft:netherrack"), lambda: con(f"setblock {at(1, 0, 1)} minecraft:fire"), lay)
        walls()
        step("lava where it is", lay, lambda: con(f"setblock {at(1, 0, 1)} minecraft:lava"), run=101)
        walls()
        step("water where it is", lay, lambda: con(f"setblock {at(1, 0, 1)} minecraft:water"), run=101)
        walls()
        step("a piston pushes at it", lay, lambda: con(f"setblock {at(0, 0, 1)} minecraft:piston[facing=east]"),
             lambda: con(f"setblock {at(-1, 0, 1)} minecraft:redstone_block"), run=3)
        walls()
        step("an arrow", lay, summon("arrow", 1.5, 2, 1.5, "{Motion:[0.0d,-1.0d,0.0d]}"), run=4)
        con("kill @e[type=arrow]")
        cleared()
        step("summoned bare", summon("cushion", 1.25, 0, 1.75), data("cushion"))
        step("...with all there is", clean, summon("cushion", 1.25, 0.5, 1.75, '{color:"lime",Rotation:[45f,10f],CustomName:"Bob",Fire:20s}'), data("cushion"))
        step("...its name is what drops", mode("survival"), hit("cushion"))
        cleared()                                       # (who picks up what fell is chance)
        step("sent up, it lies on nothing", summon("cushion", 1.25, 0, 1.75), lambda: con(f"tp @e[type=cushion] {at(2.25, 1.5, 1.5)}"), data("cushion"), run=101)
        cleared()
        step("by a stack with a name and a colour", lambda: con(f"clear {b.name}"),
             lambda: con(f'give {b.name} white_cushion[custom_name="Bob",cushion/color="green",entity_data={{id:"minecraft:cushion",Silent:1b}}]'),
             lambda: b.select(0), lay, data("cushion"))
        step("...taken away", hit("cushion"))
        walls()
        con(f"setblock {at(1, 0, 1)} minecraft:oak_pressure_plate")
        lock.sync()
        step("one on a plate does not press it", summon("cushion", 1.5, 0, 1.5), run=3)
        step("...an item does", summon("item", 1.5, 0.1, 1.5, '{Item:{id:"minecraft:stone",count:1},PickupDelay:32767s}'), run=3, drawn=True)
        step("...which goes: the cushion holds it down", lambda: con("kill @e[type=item]"), run=45, drawn=True)
        step("...taken away: it comes up", lambda: con("kill @e[type=cushion]"), run=25)
        walls()

    if any(word in "stands" for word in only):
        part[0] = "stands"
        def turn(yaw: float):
            return lambda: b.look(yaw, 30.0)

        def gone():
            con("kill @e[type=armor_stand]"), con("kill @e[type=item]")
            lock.sync()
            lock.run(1)
            lock.sync()
            for e in eyes.values():
                e.rows()

        mode("creative")()
        lock.sync()                                     # (...and who is no creative player yet is given nothing)
        for slot, item, count in ((36, "kArmorStand", 16), (37, "kIronHelmet", 1), (38, "kIronBoots", 1), (39, "kCarvedPumpkin", 5),
                                  (40, "kDiamondSword", 1), (41, "kDiamondHelmet", 1), (42, "kStone", 5), (43, "kIronChestplate", 1), (44, None, 1),
                                  (45, "kShield", 1)):
            b.give(slot, item, count)
        lock.sync()
        survives()
        for yaw in (0.0, 22.4, 22.6, 100.0, 157.6, -170.0, -67.4):
            step(f"put up by one who looks {yaw} round", turn(yaw), click((2, -1, 1), UP))
            gone()
        turn(0.0)()
        step("one, where one is", click((2, -1, 1), UP), click((2, -1, 1), UP))
        step("...beside it, by the side of a block", lambda: con(f"setblock {at(-2, 0, 2)} minecraft:stone"), click((-2, 0, 2), NORTH))
        gone()
        step("against the under side: nowhere", lambda: con(f"setblock {at(0, 2, 1)} minecraft:stone"), click((0, 2, 1), DOWN))
        step("...and under it, where it has room for two blocks", click((0, -1, 1), UP))
        gone()
        step("...and for one", lambda: con(f"setblock {at(0, 1, 1)} minecraft:stone"), click((0, -1, 1), UP))
        walls()
        for what in ("oak_slab", "short_grass", "white_carpet", "snow[layers=3]", "oak_fence"):
            con(f"setblock {at(2, 0, 1)} minecraft:{what}")
            lock.sync()
            step(f"on {what}", click((2, 0, 1), UP))
            gone()
        con(f"setblock {at(2, 0, 1)} minecraft:air")
        lock.sync()
        step("where a stone lies: nowhere", summon("item", 2, 0.1, 1.2, '{Item:{id:"minecraft:stone",count:1}}'), click((2, -1, 1), UP))
        gone()

        NOTHING = ("five pumpkins over a helmet", "a sword: it has no arms", "a shield of the other hand", "...where all is taken", "a stone", "nothing, where nothing is: between",
                   "pumpkins, on whose head nothing is put", "its boots, which nobody takes", "...and one for it: no")

        # ---- a hand on it: an empty one by where it clicks, what it holds by where that is worn
        def touch(y: float, slot: int = None, hand: int = 0):
            return lambda: (b.select(slot) if slot is not None else None, b.interact(last("stand"), hand, (0.0, y, 0.0)))

        step("one stands there", click((2, -1, 1), UP))
        step("a helmet, which nobody is told of while the game stands", touch(0.2, 1))
        step("...and as it ticks", run=1)
        step("...it is taken off", touch(1.7, 8), run=1)
        stocked((37, "kIronHelmet", 1), (44, None, 1))
        for name, *how in (("a helmet, on its feet", 0.2, 1), ("boots", 1.8, 2), ("five pumpkins over a helmet", 1.8, 3), ("one helmet for another", 0.2, 5),
                           ("a sword: it has no arms", 1.0, 4), ("a shield of the other hand", 1.0, None, 1), ("a chestplate", 0.5, 7),
                           ("nothing, where nothing is: between", 0.05, 8), ("nothing, at the feet", 0.3, 8), ("...at the breast", 1.0, 2),
                           ("...at the head", 1.7, 7), ("...where all is taken", 1.7, 1), ("a stone", 1.7, 6), ("a pumpkin of five", 1.0, 3)):
            step(name, touch(*how), run=1, nothing=name in NOTHING)
        gone()

        stocked((36, "kArmorStand", 16), (37, "kIronChestplate", 1), (38, None, 1), (39, "kCarvedPumpkin", 5), (40, "kDiamondSword", 1),
                (41, None, 1), (42, "kStone", 5), (43, None, 1), (44, None, 1), (45, "kShield", 1))
        step("one with arms, that shuts some", summon("armor_stand", 2, 0, 1.5, "{ShowArms:1b,DisabledSlots:%d,equipment:{feet:{id:\"minecraft:iron_boots\","
                                                      "count:1}}}" % (1 << 9 | 1 << 20 | 1 << 2)))
        for name, *how in (("a sword into its hand", 1.0, 4), ("a shield into the other", 1.0, None, 1), ("pumpkins, on whose head nothing is put", 1.7, 3),
                           ("its boots, which nobody takes", 0.3, 4), ("a hand on it takes the sword", 1.0, 4), ("...and the shield, when it has no sword", 1.0, 8),
                           ("a stone into its hand", 1.0, 6), ("...and one for it: no", 1.0, 6), ("a chestplate, which it wears", 1.0, 1)):
            step(name, touch(*how), run=1, nothing=name in NOTHING)
        gone()
        step("a creative player keeps what it gives", mode("creative"), lambda: (b.give(36, "kArmorStand", 2), b.give(37, "kIronHelmet", 1), b.give(38, "kDiamondHelmet", 1), b.give(44, None)),
             lambda: b.select(0), click((2, -1, 1), UP), touch(1.0, 1), run=1)
        step("...but in the place of what is there", touch(1.0, 2), run=1)
        step("...and has it", touch(1.7, 8), run=1)
        step("it is picked", lambda: b.select(7), lambda: b.pick(last("stand")))
        step("a creative player breaks it at once", hit("stand"))
        gone()

        # ---- broken, by a survivor: a blow shakes it, a second within five ticks breaks it; what it has on falls
        step("a named one, by its stack", lambda: con(f"clear {b.name}"),
             lambda: con(f'give {b.name} armor_stand[custom_name="Bob",entity_data={{id:"minecraft:armor_stand",ShowArms:1b,Rotation:[90f,0f]}}]'),
             lambda: b.select(0), mode("survival"), click((2, -1, 1), UP), data("armor_stand"))
        lock.run(10)
        step("a blow: it shakes", hit("stand"), run=1)
        step("...and one more: it breaks", hit("stand"), drawn=True)
        gone()

        def dispense(name: str, stack: str, facing: str = "south") -> None:
            step(name, lambda: con(f"setblock {at(2, 0, 1)} minecraft:dispenser[facing={facing}]{{Items:[{{Slot:0b,{stack}}}]}}"),
                 lambda: con(f"setblock {at(3, 0, 1)} minecraft:redstone_block"), run=5)
            step("...what it has left", lambda: a.say(f"data get block {at(2, 0, 1)} Items"))
            con(f"setblock {at(3, 0, 1)} minecraft:air")
            con(f"setblock {at(2, 0, 1)} minecraft:air")
            gone()

        dispense("a dispenser puts one up before it", 'id:"minecraft:armor_stand",count:2')
        dispense("...to the east", 'id:"minecraft:armor_stand",count:1', "east")
        dispense("...over it", 'id:"minecraft:armor_stand",count:1', "up")
        dispense("one that its stack turns", 'id:"minecraft:armor_stand",count:1,components:{"minecraft:entity_data":{id:"minecraft:armor_stand",Rotation:[45f,0f]}}')
        dispense("one of which its stack says something else", 'id:"minecraft:armor_stand",count:1,components:{"minecraft:entity_data":{id:"minecraft:armor_stand",ShowArms:1b}}', "east")
        walls()

    clean()
    con(f"deop {a.name}")
    con(f"fill {at(-6, 0, -2)} {at(6, 7, 8)} minecraft:air")
    con(f"fill {at(-6, -1, -2)} {at(6, -1, 8)} minecraft:grass_block")
    lock.sync()
    return out
