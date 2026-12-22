# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server say of what is put against a block and stays there? The parts "frames" and "paintings" of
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

import mcproto as mc
from command_probe import _entries, _plain
from mcproto import varint
from pace import Lockstep
from swing_probe import Hands, _sound_names, _stack

DOWN, UP, NORTH, SOUTH, WEST, EAST = range(6)
KINDS = {mc.ENTITY_TYPE[k]: label for k, label in (
    ("kItemFrame", "frame"), ("kGlowItemFrame", "glowing"), ("kPainting", "painting"), ("kItem", "item"))}
LOGGED = {"add_entity", "remove_entities", "set_entity_data", "entity_event", "sound", "level_event", "level_particles", "block_update",
          "section_blocks_update", "container_set_slot", "container_set_content", "set_player_inventory", "system_chat", "set_equipment",
          "set_held_slot", "move_entity_pos", "move_entity_pos_rot", "move_entity_rot", "entity_position_sync", "teleport_entity",
          "bundle_delimiter", "damage_event", "hurt_animation"}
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
                value = str(_stack(value))
            elif ser == mc.SERIALIZER["kPaintingVariant"]:
                value = list(SIZES[value]) if drawn else VARIANTS[value]
            shown[str(index)] = value
        return shown

    def label(self, e: dict) -> str:
        kind = KINDS[e["type"]]
        if kind == "item":
            stack = e["data"].get(mc.ITEM_DATA["kItem"], (0, None))[1]
            return f"item {_stack(stack)} at {self.rel(e['pos'])}"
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
                    self.entities[eid] = {"type": kind, "pos": pos, "turned": turned, "said": r.varint(), "data": {}}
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
            elif name == "entity_event":
                eid, event = r.i32(), r.u8()
                if eid in self.entities:
                    happened.append(["event", self.label(self.entities[eid]), event])
            elif name == "sound":
                holder, source = r.varint(), r.varint()
                pos = (r.i32() / 8, r.i32() / 8, r.i32() / 8)
                event = self.sounds.get(holder - 1, str(holder - 1))
                if self.near(pos) and event.startswith(("entity.item_frame", "entity.glow_item_frame", "entity.painting", "item.armor", "block.")):
                    volume, pitch = r.f32(), r.f32()
                    happened.append(["sound", event, source, self.rel(pos), volume, pitch])
            elif name == "block_update":
                pos = mc.unpack_block_pos(r.u64())
                if self.near(pos) and pos[1] >= self.origin[1]:
                    happened.append(["block", self.rel(pos), r.varint()])
            elif name == "container_set_slot":
                r.varint(), r.varint()
                happened.append(["slot", r.i16(), str(_stack(mc.read_item(r)))])
            elif name == "set_player_inventory":
                happened.append(["inventory", r.varint(), str(_stack(mc.read_item(r)))])
            elif name == "set_held_slot":
                happened.append(["held", r.varint()])
            elif name == "system_chat":
                said = r.nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                    shown_tag = _plain(said["with"][-1])
                    if shown_tag.startswith("{"):
                        entries = _entries(shown_tag)
                        entries.pop("UUID", None)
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


def record_placed(lock: Lockstep, a: Acting, b: Acting, only) -> list:
    """[(the step, what A was told of it, and what B was)]: `only`, which of the parts are asked for."""
    x0, y0, z0 = (math.floor(v) for v in b.pos)
    eyes = {"A": Eyes(a, (x0, y0, z0)), "B": Eyes(b, (x0, y0, z0))}
    out: list = []
    con = lock.console

    def at(dx: float, dy: float, dz: float) -> str:
        return f"{x0 + dx} {y0 + dy} {z0 + dz}"

    def block(dx: int, dy: int, dz: int) -> tuple:
        return (x0 + dx, y0 + dy, z0 + dz)

    def step(name: str, *actions, run: int = 0, drawn: bool = False) -> None:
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
        out.append((name, rows))
        print(f"{name}: {len(rows)}")

    def last(kind: str = None) -> int:
        """The entity of that kind that came last."""
        eyes["B"].take()
        return max(eid for eid, e in eyes["B"].entities.items() if kind is None and KINDS[e["type"]] != "item" or KINDS[e["type"]] == kind)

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

    def walls():
        """A wall of stone three blocks south of B, nine wide and five high, and nothing before it."""
        con(f"fill {at(-6, 0, -2)} {at(6, 7, 8)} minecraft:air")
        con(f"fill {at(-6, -1, -2)} {at(6, -1, 8)} minecraft:stone")
        con(f"fill {at(-4, 0, 3)} {at(4, 4, 3)} minecraft:stone")
        cleared()

    def data(kind: str, *path: str):
        return lambda: a.say(f"data get entity @e[type={kind},limit=1,sort=nearest] {' '.join(path)}".rstrip())

    def summon(what: str, dx: float, dy: float, dz: float, nbt: str = ""):
        return lambda: con(f"summon {what} {at(dx, dy, dz)} {nbt}")

    con(f"op {a.name}")
    con("gamerule minecraft:spawn_mobs false")
    con("gamerule minecraft:random_tick_speed 0")
    mode("creative")()
    walls()

    if any(word in "frames" for word in only):
        for slot, item, count in ((36, "kItemFrame", 16), (37, "kGlowItemFrame", 16), (38, "kDiamondSword", 1), (39, "kStone", 5),
                                  (40, None, 1), (45, "kApple", 3)):
            b.give(slot, item, count)
        step("B is a survivor, with frames", mode("survival"), lambda: b.select(0))
        step("a frame on a wall", click((0, 1, 3), NORTH))
        step("...and one where there is one", click((0, 1, 3), NORTH))
        step("on the floor", click((1, -1, 1), UP))
        step("...a glowing one beside it, as it is another place", lambda: b.select(1), click((2, -1, 1), UP))
        con(f"setblock {at(0, 3, 1)} minecraft:stone")
        step("under a ceiling", click((0, 3, 1), DOWN))
        step("against its four sides", *(click((0, 3, 1), face) for face in (SOUTH, WEST, EAST)))
        for dx, dz, what in ((-2, 1, "oak_slab"), (-3, 1, "oak_fence"), (-4, 1, "repeater"), (-5, 1, "glass"), (-6, 1, "torch"), (3, 1, "white_carpet"),
                             (4, 1, "chest"), (5, 1, "snow[layers=2]")):
            con(f"setblock {at(dx, 0, dz)} minecraft:{what}")
            step(f"against {what}: its side, its top", lambda: b.select(0), click((dx, 0, dz), NORTH), click((dx, 0, dz), UP))
        walls()

        step("one more, and what it says of itself", click((0, 1, 3), NORTH), data("item_frame"))
        step("nothing in the hand: nothing in it", lambda: b.select(4), hand_on())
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
        step("a fixed one, that hangs on nothing", summon("item_frame", 1, 2, 1, "{Facing:4b,Fixed:1b,Item:{id:\"minecraft:apple\",count:1}}"))
        step("...is not turned, nor hurt", hand_on(), hit(), run=110)
        step("...but by a creative player", mode("creative"), hit())
        step("one that nothing hurts", summon("item_frame", 1, 1, 2, "{Facing:2b,Invulnerable:1b}"), mode("survival"), hit("frame"))
        step("...but a creative player", mode("creative"), hit("frame"))
        step("silent", summon("item_frame", 1, 1, 2, "{Facing:2b,Silent:1b,Item:{id:\"minecraft:apple\",count:1}}"), hand_on(), hit(), hit())
        step("Facing by more than there are", summon("item_frame", 1, 1, 2, "{Facing:9b}"), data("item_frame", "Facing"))
        cleared()
        step("sent a block up, and what it says", summon("item_frame", 1, 1, 2, "{Facing:2b}"), lambda: con("tp @e[type=item_frame] ~ ~1 ~"),
             data("item_frame"))
        step("the console gives it something", lambda: con("data merge entity @e[type=item_frame,limit=1] "
                                                           "{Item:{id:\"minecraft:clock\",count:1},ItemRotation:3b}"), data("item_frame"))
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
        con(f"fill {at(-6, -1, -2)} {at(6, -1, 8)} minecraft:obsidian")
        hangs_there()
        mode("creative")()
        step("an apple into it, and TNT before it: both lie there", summon("item_frame", 2, 1, 2, "{Facing:2b,Item:{id:\"minecraft:apple\",count:1}}"),
             summon("tnt", 0.5, 1, 1.5, "{fuse:1}"), run=1)
        cleared()
        hangs_there()
        step("TNT in water: it hangs on", lambda: con(f"setblock {at(0, 1, 1)} minecraft:water"), summon("tnt", 0.5, 1, 1.5, "{fuse:3}"), run=3)
        walls()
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

    if any(word in "paintings" for word in only):
        def variant(name: str) -> dict:
            return {"kPaintingVariant": varint(VARIANTS.index("minecraft:" + name) + 1)}

        mode("creative")()
        for i, name in enumerate((None, "kebab", "wither", "skeleton", "wanderer", "sunset", "earth")):
            b.give(36 + i, "kPainting", 8, variant(name) if name else None)
        step("B is a survivor, with paintings", mode("survival"), lambda: b.select(0))
        step("on the floor, and under a ceiling: nowhere", click((1, -1, 1), UP))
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
        con(f"fill {at(-1, 0, 5)} {at(1, 3, 7)} minecraft:stone")
        lock.sync()
        for face, name in ((SOUTH, "south"), (WEST, "west"), (EAST, "east")):
            step(f"wither to the {name}", lambda: b.select(2), click({SOUTH: (0, 1, 7), WEST: (-1, 1, 6), EAST: (1, 1, 6)}[face], face), data("painting"))
            cleared()
        walls()
        step("too near to an edge for what the item says: nothing", lambda: b.select(3), click((4, 4, 3), NORTH))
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
             lambda: con("tp @e[type=painting] ~ ~2 ~"), data("painting"))
        cleared()
        step("wither, and a corner of its wall goes: a hundred ticks", lambda: b.select(2), click((0, 2, 3), NORTH), run=1)
        step("...it hangs", lambda: con(f"setblock {at(0, 3, 3)} minecraft:air"), lambda: con(f"setblock {at(1, 3, 3)} minecraft:air"),
             lambda: con(f"setblock {at(-1, 3, 3)} minecraft:air"), run=99)
        step("...it falls", run=1)
        walls()
        step("a frame where a painting is", click((0, 2, 3), NORTH), summon("item_frame", 0, 2, 2, "{Facing:2b}"), run=101)
        walls()

    clean()
    con(f"deop {a.name}")
    con(f"fill {at(-6, 0, -2)} {at(6, 7, 8)} minecraft:air")
    con(f"fill {at(-6, -1, -2)} {at(6, -1, 8)} minecraft:grass_block")
    lock.sync()
    return out
