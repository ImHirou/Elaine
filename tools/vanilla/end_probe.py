#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What happens in the middle of the end, on a vanilla server and on ours: the crystals, the fight with the dragon, the way home, the
dragon called back, the gateways.

    tools/vanilla/compare.py end_probe -k arrive -k crystal        # both servers at once, the parts named so, diffed
    tools/vanilla/end_probe.py vanilla <out.json> [--only=...]
    tools/vanilla/end_probe.py ours <server> <out.json> [--only=...]
    tools/vanilla/end_probe.py diff <vanilla.json> <ours.json>

It starts its servers itself (compare.py runs it on both at once): each in a world of one seed and with the end its generator makes -
where the ten spikes stand and how high, in which order the gateways come and where each finds its exit all follow from that. Both are
kept in step (pace.py): the game stands, and takes the ticks that are asked for. What does not is the making of chunks: until the arena
is there nothing of a fight goes on, on either server, and a part that needs it lets a tick pass now and then until it is.

A step is what a bot has been told, or finds, at that moment, as values: the bars on its screen, the crystals it sees and what they
show, blocks, events, blasts - and what `/data` says. What is drawn is left out: which way a crystal is turned, the order of what a
blast breaks and how many blocks it takes, the UUIDs. And one order within a tick: vanilla takes a crystal away and then blows it up,
ours blows it up first, as it does a TNT (who is hurt is told what blew up, and that has to be there still): who is gone stands last.

Parts (each in the same world, in this order; a part that is asked for alone brings with it what it stands on):
  arrive    whoever comes into the end: the bar, the way home that is made, unlit; the crystals of the spikes, their fire
  crystal   a crystal put down with the item, and where it is not; hit by a fist, a snowball, a blast, a cactus; killed
  killed    [the dragon] /kill of the dragon: the bar, the way home lit, the egg, the first gateway and its event
  respawn   the dragon called back by four crystals, tick by tick; one of them destroyed; once more to its end
  gateway   a gateway that knows no exit: where whoever goes in comes out, and what stands there
Without `killed` - which needs a dragon that lives - `respawn` begins in an end where a portal says that it was killed long ago
(EnderDragonFight.scanState), put there while the game stands still. [the dragon]: these steps ask of the dragon itself.
"""
from __future__ import annotations

import gzip
import json
import math
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()
import mcproto as mc  # noqa: E402
from inventory_probe import LOGGED as MENUS, Actor  # noqa: E402
from mcproto import varint  # noqa: E402
from pace import RATE, Lockstep  # noqa: E402
from terrain_probe import named as tag_file, write_world  # noqa: E402
from world_probe import PORT, SERVER_DIR, Vanilla  # noqa: E402

SEED = 20261123
WORLD = "end-probe"
PARTS = ("arrive", "crystal", "killed", "respawn", "gateway")
END = "execute in minecraft:the_end run "
VIEW = 2
SECTIONS, MIN_Y = 16, 0
B = mc.BLOCK
STATE_NAMES = {}
for _name, _state in B.items():
    STATE_NAMES.setdefault(_state, _name[1:])


def named(state: int) -> str:
    """A block state by the block whose default it is, or the nearest below it."""
    below = max((s for s in STATE_NAMES if s <= state), default=0)
    return STATE_NAMES[below] + (f"+{state - below}" if state != below else "")


class Eye(Actor):
    """A bot that keeps what the end shows it."""
    logged = MENUS | {"block_update", "section_blocks_update", "level_chunk_with_light", "forget_level_chunk", "level_event", "explode", "add_entity_motion",
                      "boss_event", "system_chat", "respawn", "game_event", "disconnect"}

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.chunks: dict = {}
        self.changed: dict = {}
        self.entities: dict = {}
        self.bars: dict = {}
        self.gone: list = []        # the crystals that went since it was last asked (behind their blast on ours, before it in vanilla)
        self.told: list = []        # what came since it was last asked, in order: the bars' operations, events, blasts, who went
        self.said: list = []        # system messages, as text
        self.slots: dict = {}

    def absorb(self) -> None:
        for name, h in self.log:
            r = mc.Reader(bytes.fromhex(h))
            if name == "respawn":
                self.chunks.clear(), self.changed.clear(), self.entities.clear()
                self.told.append("respawn")
            elif name == "level_chunk_with_light":
                pos = struct.unpack(">ii", r.d[:8])
                self.chunks[pos] = r.d
                self.changed = {p: s for p, s in self.changed.items() if (p[0] >> 4, p[2] >> 4) != pos}
            elif name == "block_update":
                pos, state = mc.parse_block_update(r)
                self.changed[pos] = state
            elif name == "section_blocks_update":
                self.changed.update(mc.parse_section_blocks_update(r))
            elif name == "add_entity":
                eid = r.varint()
                r.take(16)
                self.entities[eid] = {"type": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "data": {}}
            elif name == "set_entity_data":
                eid = r.varint()
                values = {k: v[1] for k, v in mc.read_entity_data(r).items()} if self.entities.get(eid, {}).get("type") in KNOWN else {}
                if eid in self.entities:
                    self.entities[eid]["data"].update(values)
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    gone = self.entities.pop(eid, None)
                    if gone and gone["type"] == mc.ENTITY_TYPE["kEndCrystal"]:
                        self.gone.append(gone["pos"])
            elif name == "level_event":
                kind, pos, data = r.i32(), mc.unpack_block_pos(r.u64()), r.i32()
                if kind in (3000, 3001, 1032, 1028):
                    self.told.append(["level event", kind, pos, data])
            elif name == "explode":
                e = mc.read_explosion(r)
                self.told.append(["blast", e["center"], e["radius"], "blocks" if e["blocks"] else "no block", "particle", e["particle"], "heard" if e["sound"] is not None else "unheard"])
            elif name == "add_entity_motion":
                self.told.append(["thrown", [round(v, 4) for v in (r.varint(), mc.read_lp_vec3(r))[1]]])
            elif name == "boss_event":
                bar, op = r.uuid(), r.varint()
                if op == 0:
                    self.bars[bar] = {"name": r.nbt(), "progress": r.f32(), "color": r.varint(), "overlay": r.varint(), "flags": r.u8()}
                    self.told.append(["bar", "add", self.bars[bar]["progress"]])
                elif op == 1:
                    self.bars.pop(bar, None)
                    self.told.append(["bar", "remove"])
                elif op == 2:
                    self.bars[bar]["progress"] = r.f32()
                    self.told.append(["bar", "progress", self.bars[bar]["progress"]])
                elif op == 3:
                    self.bars[bar]["name"] = r.nbt()
            elif name == "system_chat":
                self.said.append(r.nbt())
            elif name == "container_set_slot":
                window, _, slot = r.varint(), r.varint(), r.i16()
                if window == 0:
                    stack = mc.read_item(r)
                    self.slots[slot] = stack[:2] if stack else None
        del self.log[:]

    def block(self, x: int, y: int, z: int) -> int:
        if (x, y, z) in self.changed:
            return self.changed[(x, y, z)]
        chunk = self.chunks[(x >> 4, z >> 4)]
        if isinstance(chunk, (bytes, bytearray)):
            chunk = self.chunks[(x >> 4, z >> 4)] = mc.parse_chunk(mc.Reader(bytes(chunk)), sections=SECTIONS)
        return mc.chunk_block(chunk, x & 15, y, z & 15, MIN_Y)

    def news(self) -> list:
        """What came since it was last asked."""
        self.absorb()
        out, self.told, self.gone = self.told + [["gone", *sorted(self.gone)]] * bool(self.gone), [], []
        return out

    def screen(self) -> list:
        self.absorb()
        return [{**bar, "name": bar["name"]} for bar in self.bars.values()]

    def crystals(self, near: tuple | None = None, within: float = 1e9) -> list:
        """The crystals it sees: where, where the beam goes, whether it has its slab - and whatever else its data says."""
        self.absorb()
        D = mc.CRYSTAL_DATA
        out = []
        for e in self.entities.values():
            if e["type"] != mc.ENTITY_TYPE["kEndCrystal"] or (near and math.dist(e["pos"], near) > within):
                continue
            data = dict(e["data"])
            out.append([e["pos"], data.pop(D["kBeamTarget"], None), data.pop(D["kShowBottom"], True), sorted(data.items())])
        return sorted(out, key=str)


KNOWN = {mc.ENTITY_TYPE["kEndCrystal"], mc.ENTITY_TYPE["kPlayer"]}     # (whose data is read: a dragon's is another probe's)


def shown(component) -> str:
    if isinstance(component, str):
        return component
    if isinstance(component, list):
        return "".join(map(shown, component))
    if not isinstance(component, dict):
        return str(component)
    text = component.get("text", "") or component.get("translate", "")
    more = [shown(x) for x in component.get("with", [])]
    return str(text) + (f"({', '.join(more)})" if more else "") + "".join(shown(x) for x in component.get("extra", []))


def session(port: int, name: str, console, only: set) -> list:
    wants = lambda part: not only or any(w in part for w in only)
    out: list = []
    lock = Lockstep(console, RATE)
    bot = Eye(port, name)
    bot.c.sock.settimeout(60)       # (a server that has just started makes the chunks a newcomer stands in first)
    bot.begin(lock)
    console(f"op {name}\ngamemode creative {name}\ngamerule minecraft:random_tick_speed 0")
    lock.sync()

    def record(part: str, step: str, value) -> None:
        out.append([f"{part}: {step}", json.loads(json.dumps(value, default=str))])

    def run(ticks: int) -> None:
        """So many ticks, each stepped: Lockstep.run sprints, and a sprint is counted by the game that was asked for it - the
        overworld, which the console speaks to. The end's sprints on until it hears that it is over (dimensions.md)."""
        for _ in range(ticks):
            lock.run(1)

    def ask(line: str) -> list:
        """A line it types itself, and what it is answered."""
        bot.absorb()
        bot.said.clear()
        bot.c.send("chat_command", mc.mc_str(line))
        lock.sync()
        bot.absorb()
        return [shown(s) for s in bot.said]

    def stand(x: float, y: float, z: float) -> None:
        console(f"{END}tp {name} {x} {y} {z}")
        lock.sync()
        for _ in range(200):            # (from another dimension: there in a loop or two, on ours)
            if bot.pos and math.dist(bot.pos, (x, y, z)) < 1.5:
                break
            lock.mark()
        lock.chunks(bot, VIEW)
        for _ in range(4):
            lock.mark()
        bot.absorb()

    def wait(done, what: str, seconds: float = 120.0) -> int:
        """A tick now and then until done(): how many it took is nobody's to compare."""
        end = time.time() + seconds
        n = 0
        while not done():
            if time.time() > end:
                raise SystemExit(f"never: {what}")
            run(1)
            lock.idle(0.02)
            bot.absorb()
            n += 1
        return n

    def pillar() -> list:
        return [y for y in range(40, 100) if bot.block(0, y, 0) == B["kBedrock"]]

    def way_home(foot: int) -> dict:
        """The blocks about the foot of its pillar that are not air, by their place."""
        bot.absorb()
        return {f"{x} {y - foot} {z}": named(s) for y in range(foot - 1, foot + 6) for z in range(-4, 5) for x in range(-4, 5)
                if (s := bot.block(x, y, z))}

    def click(pos: tuple, face: int = 1) -> None:
        click.seq += 1
        bot.c.send("use_item_on", varint(0) + mc.pack_block_pos(*pos) + varint(face) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\0\0" + varint(click.seq))
        lock.sync()
        bot.absorb()
    click.seq = 0

    # ---------------------------------------------------------------- arrive
    long_dead = not (wants("arrive") or wants("killed") or wants("crystal"))
    if long_dead and not wants("respawn"):
        stand(300.5, 80, 0.5)                      # (a gateway alone: out of the fight's way)
    else:
        if long_dead:
            # An end whose dragon was killed before anybody kept count: a portal stands in it as the fight first looks.
            console(f"{END}forceload add 16 16")
            lock.sync()
            lock.idle(1.0)
            stand(8.5, 100, 8.5)
            console(f"{END}setblock 20 100 20 end_portal")
            lock.sync()
        else:
            stand(8.5, 100, 8.5)
        bot.news()
        if wants("arrive"):
            record("arrive", "before a tick", [bot.screen(), pillar()])
        if not long_dead:
            wait(lambda: bot.bars, "the bar")
            record("arrive", "the bar", bot.screen())
            wait(lambda: len(pillar()) == 5, "the way home")
            foot = pillar()[1]
            record("arrive", "the way home", [foot, way_home(foot)])
        bot.news()

    if wants("arrive"):
        run(3)
        seen: dict = {}
        for x, z in ((42, 0), (0, 42), (-42, 0), (0, -42)):
            stand(x + 0.5, 110, z + 6.5)
            run(1)
            for c in bot.crystals():
                seen[str(c[0])] = c
        record("arrive", "the crystals of the spikes", [seen[k] for k in sorted(seen)])
        for k in sorted(seen):
            x, y, z = (int(v // 1) for v in seen[k][0])
            if abs(x) == 42:
                stand(x + 0.5, y + 4, z + 6.5)
                record("arrive", f"what the crystal at {x} {z} stands on", [named(bot.block(x, y + d, z)) for d in (-2, -1, 0, 1)])
                console(f"{END}setblock {x} {y} {z} air")
                lock.sync()
                record("arrive", f"...without its fire, {x} {z}", named(bot.block(x, y, z)) if bot.absorb() is None else None)
                run(2)
                bot.absorb()
                record("arrive", f"...and two ticks on, {x} {z}", named(bot.block(x, y, z)))
                record("arrive", f"what is saved of the crystal at {x} {z}",
                       [ask(f"data get entity @e[type=end_crystal,x={x},y={y},z={z},distance=..2,limit=1] {path}")
                        for path in ("beam_target", "ShowBottom", "Invulnerable", "Pos")])
        # Who is far off sees no bar: a hundred and ninety-two blocks from (0, 128, 0), and a little more.
        stand(0.5, 128, 191.9)
        run(25)
        record("arrive", "191.9 blocks off", len(bot.screen()))
        stand(0.5, 128, 192.1)
        run(25)
        record("arrive", "192.1 blocks off", [len(bot.screen()), [n for n in bot.news() if n[0] == "bar"]])
        stand(8.5, 100, 8.5)
        run(25)
        record("arrive", "and back", bot.screen())
        bot.news()

    # ---------------------------------------------------------------- crystal
    if wants("crystal"):
        px, py, pz = 60, 120, 60
        console(f"{END}fill {px - 6} {py - 1} {pz - 6} {px + 6} {py - 1} {pz + 6} bedrock\n{END}fill {px - 6} {py} {pz - 6} {px + 6} {py + 6} {pz + 6} air")
        stand(px + 0.5, py, pz + 0.5)
        bot.give(36, "kEndCrystal", 5)
        bot.select(0)
        here = (px + 0.5, py, pz + 0.5)

        def fresh() -> None:
            console(f"{END}kill @e[type=end_crystal,x={px},y={py},z={pz},distance=..12]\n{END}kill @e[type=item,x={px},y={py},z={pz},distance=..12]")
            lock.sync()
            bot.news()

        for what, under, over, face in (("bedrock", "bedrock", "air", 1), ("obsidian", "obsidian", "air", 1), ("obsidian, from its side", "obsidian", "air", 4),
                                        ("stone", "stone", "air", 1), ("obsidian under grass", "obsidian", "short_grass", 1),
                                        ("obsidian under cave air", "obsidian", "cave_air", 1), ("obsidian with a block two over it", "obsidian", "two", 1)):
            fresh()
            console(f"{END}setblock {px + 3} {py - 1} {pz} {under}\n{END}setblock {px + 3} {py + 1} {pz} {'stone' if over == 'two' else 'air'}\n"
                    f"{END}setblock {px + 3} {py} {pz} {'air' if over == 'two' else over}")
            lock.sync()
            click((px + 3, py - 1, pz), face)
            run(1)
            record("crystal", f"put on {what}", bot.crystals(here, 12))
        console(f"{END}setblock {px + 3} {py - 1} {pz} obsidian\n{END}setblock {px + 3} {py + 1} {pz} air\n{END}setblock {px + 3} {py} {pz} air")
        fresh()
        console(END + f'summon item {px + 3.5} {py + 1.5} {pz + 0.5} {{Item:{{id:"minecraft:stick",count:1}},NoGravity:1b,PickupDelay:32767s}}')
        lock.sync()
        click((px + 3, py - 1, pz))
        run(1)
        record("crystal", "put where an item is in the second block over it", bot.crystals(here, 12))
        console(f"gamemode survival {name}\neffect give {name} minecraft:resistance infinite 4 true")
        fresh()
        click((px + 3, py - 1, pz))
        run(1)
        record("crystal", "one less of five, of who counts them", [bot.crystals(here, 12), bot.slots.get(36, "not told")])
        # What is left in the hand of who has no end of it (ServerPlayerGameMode.useItemOn puts the count back), and of who has: a
        # crystal, and an eye put into a frame.
        for mode in ("creative", "survival"):
            console(f"gamemode {mode} {name}")
            for what, under in (("end_crystal", "obsidian"), ("ender_eye", "end_portal_frame")):
                fresh()
                console(f"{END}setblock {px + 3} {py} {pz} air\n{END}setblock {px + 3} {py - 1} {pz} air\n{END}setblock {px + 3} {py - 1} {pz} {under}\n"
                        f"clear {name}\ngive {name} {what} 5")
                run(1)
                click((px + 3, py - 1, pz))
                run(1)
                record("crystal", f"{what}: five, and one used in {mode} mode", ask("data get entity @s SelectedItem.count"))
        console(f"{END}setblock {px + 3} {py} {pz} air\nclear {name}\ngamemode survival {name}")
        # ---- what hits one: from here on it is summoned, on bedrock
        def struck(what: str, how, tag: str = "", ticks: int = 1) -> None:
            fresh()
            console(f"{END}setblock {px + 3} {py - 1} {pz} bedrock\n{END}summon end_crystal {px + 3.5} {py} {pz + 0.5} {tag}".rstrip())
            run(1)
            bot.news()
            how()
            run(ticks)
            record("crystal", what, [bot.news(), bot.crystals(here, 12)])

        def fist() -> None:
            (eid,) = [i for i, e in bot.entities.items() if e["type"] == mc.ENTITY_TYPE["kEndCrystal"] and math.dist(e["pos"], here) < 12]
            bot.c.send("attack", varint(eid))
            bot.c.send("punch")
            lock.sync()

        console(f"{END}setblock {px + 3} {py - 1} {pz} bedrock")
        struck("hit with a fist", fist)
        struck("one that is invulnerable, hit with a fist", fist, "{Invulnerable:1b}")
        console(f"gamemode creative {name}")
        struck("one that is invulnerable, hit by who is in creative mode", fist, "{Invulnerable:1b}")
        struck("hit by a snowball", lambda: console(f"{END}summon snowball {px + 3.5} {py + 2.6} {pz + 0.5} {{Motion:[0.0d,-1.0d,0.0d]}}"), ticks=3)
        struck("hit by an arrow", lambda: console(f"{END}summon arrow {px + 3.5} {py + 2.8} {pz + 0.5} {{Motion:[0.0d,-1.0d,0.0d]}}"), ticks=3)
        struck("in reach of a TNT", lambda: console(f"{END}summon tnt {px - 2.5} {py} {pz + 0.5} {{fuse:1s}}"), ticks=2)
        struck("killed", lambda: console(f"{END}kill @e[type=end_crystal,x={px},y={py},z={pz},distance=..12]"))
        struck("with a beam and no slab", lambda: None, "{beam_target:[I;1,2,-3],ShowBottom:0b}")
        struck("that a tag gives half a beam", lambda: None, "{beam_target:[I;1,2]}")
        # The fire at its feet is asked for last, whatever has become of it by then.
        fresh()
        console(f"{END}fill {px - 6} {py - 1} {pz - 6} {px + 6} {py - 1} {pz + 6} bedrock\n{END}fill {px - 6} {py} {pz - 6} {px + 6} {py + 6} {pz + 6} air\n"
                f"{END}setblock {px + 4} {py - 1} {pz} sand\n{END}setblock {px + 4} {py} {pz} cactus\n{END}summon end_crystal {px + 3.5} {py} {pz + 0.5}")
        lock.sync()
        run(1)
        record("crystal", "beside a cactus", [bot.news(), bot.crystals(here, 12), named(bot.block(px + 3, py, pz))])
        # A spear: whatever it touches of what flies could hit.
        fresh()
        console(f"{END}fill {px - 6} {py - 1} {pz - 6} {px + 6} {py - 1} {pz + 6} bedrock\n{END}fill {px - 6} {py} {pz - 6} {px + 6} {py + 6} {pz + 6} air\n"
                f"clear {name}\ngive {name} iron_spear\n{END}tp {name} {px + 0.5} {py} {pz + 0.5} -90 0\n{END}summon end_crystal {px + 3.5} {py} {pz + 0.5}")
        lock.sync()
        run(30)
        bot.news()
        bot.c.send("player_action", varint(9) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))     # (STAB)
        lock.sync()
        run(1)
        record("crystal", "stabbed with a spear", [bot.news(), bot.crystals(here, 12)])
        # What moves one: a piston, slime on a piston, honey drawn along, the lid of a shulker box. (Where it is `/data` says: its
        # clients move it by the same blocks, and are told nothing.)
        its = lambda what: ask(f"data get entity @e[type=end_crystal,limit=1,x={px},y={py},z={pz},distance=..12] {what}")
        for what, blocks, stands, moved in (
                ("a piston", ((1, 0, "piston[facing=east]"),), (3.5, 0), ((0, 0, "redstone_block"),)),
                ("slime on a piston", ((1, 0, "piston[facing=east]"), (2, 0, "slime_block")), (4.5, 0), ((0, 0, "redstone_block"),)),
                ("honey under it, before a sticky piston", ((1, 0, "sticky_piston[facing=east]"), (2, 0, "honey_block")), (2.5, 1), ((0, 0, "redstone_block"),)),
                ("a piston from below", ((3, 0, "piston[facing=up]"),), (3.5, 1), ((2, 0, "redstone_block"),))):
            fresh()
            console("\n".join([f"{END}fill {px - 6} {py} {pz - 6} {px + 6} {py + 6} {pz + 6} air"] +
                              [f"{END}setblock {px + x} {py + y} {pz + 2} {block}" for x, y, block in blocks] +
                              [f"{END}summon end_crystal {px + stands[0]} {py + stands[1]} {pz + 2.5}"]))
            lock.sync()
            run(2)
            console("\n".join(f"{END}setblock {px + x} {py + y} {pz + 2} {block}" for x, y, block in moved))
            lock.sync()
            for t in range(1, 5):
                run(1)
                record("crystal", f"moved by {what}, tick {t}", [its("Pos"), its("Motion"), its("OnGround")])
        fresh()
        console(f"{END}fill {px - 6} {py} {pz - 6} {px + 6} {py + 6} {pz + 6} air\n{END}setblock {px + 2} {py} {pz} shulker_box[facing=east]\n"
                f"{END}summon end_crystal {px + 4.2} {py} {pz + 0.5}\nclear {name}")
        lock.sync()
        run(2)
        click((px + 2, py, pz))
        for t in range(1, 13):
            run(1)
            record("crystal", f"moved by the lid of a shulker box, tick {t}", its("Pos"))
        fresh()
        console(f"{END}fill {px - 6} {py - 1} {pz - 6} {px + 6} {py + 6} {pz + 6} air\ngamemode creative {name}")
        lock.sync()

    # ---------------------------------------------------------------- killed [the dragon]
    dead = long_dead
    if wants("killed"):
        stand(8.5, 100, 8.5)
        run(25)
        bot.news()
        console(f"{END}kill @e[type=ender_dragon]")
        lock.sync()
        run(1)
        foot = pillar()[1]
        record("killed", "what is told", [n for n in bot.news() if n[0] != "gone"])
        record("killed", "the way home", way_home(foot))
        record("killed", "the bar", bot.screen())
        run(1)
        for x, z in GATEWAYS:
            said = ask(f"{END}data get block {x} 75 {z}")
            if any("gateway" in s or "Age" in s for s in said):
                record("killed", "the gateway", [x, z, [re.sub(r"Age: \d+", "Age", s) for s in said]])
                stand(x + 0.5, 80, z + 0.5)
                record("killed", "its frame", {f"{dx} {dy} {dz}": named(s) for dy in range(-3, 4) for dz in (-1, 0, 1) for dx in (-1, 0, 1)
                                               if (s := bot.block(x + dx, 75 + dy, z + dz))})
        dead = True

    # ---------------------------------------------------------------- respawn
    if wants("respawn"):
        if not dead:
            raise SystemExit("respawn: by itself, or behind `killed` (the dragon lives)")
        stand(8.5, 100, 8.5)
        if long_dead:
            run(25)
            lock.idle(1.0)
            console(f"{END}setblock 8 99 11 obsidian")
            lock.sync()
            bot.give(36, "kEndCrystal", 64)
            bot.select(0)
            # (Until the arena is there the fight has not looked, and nothing is dead yet: a crystal is put down now and then.)
            def tried() -> bool:
                console(f"{END}kill @e[type=end_crystal,x=8,y=100,z=11,distance=..2]")
                lock.sync()
                click((8, 99, 11))
                return len(pillar()) == 5
            wait(tried, "the way home, lit")
            console(f"{END}kill @e[type=end_crystal,x=8,y=100,z=11,distance=..2]")
            lock.sync()
            foot = pillar()[1]
            record("respawn", "the way home of a dragon long dead", [foot, way_home(foot)])
            record("respawn", "no bar", bot.screen())
        bot.give(36, "kEndCrystal", 64)
        bot.select(0)
        foot = pillar()[1]
        near = (0.5, foot + 1, 0.5)
        rim = ((0, -3), (3, 0), (0, 3), (-3, 0))

        def put(x: int, z: int) -> None:
            stand(x * 5 // 3 + 0.5, foot + 1, z * 5 // 3 + 0.5)
            click((x, foot, z))

        console(f"{END}kill @e[type=item]")     # (what was dropped as it was lit is in the way of a crystal)
        for x, z in rim[:3]:
            put(x, z)
        run(3)
        bot.news()
        record("respawn", "three crystals", [way_home(foot), bot.crystals(near, 6)])
        put(*rim[3])
        record("respawn", "the fourth", [way_home(foot), bot.crystals(near, 6)])
        stand(8.5, 90, 8.5)     # (an event is heard sixty-four blocks from where it is: (0, 128, 0))
        # Every tick of the first two spikes: 1 and 101 of the stages before, 40 each.
        for t in range(1, 185):
            run(1)
            beams = sorted({str(c[1]) for c in bot.crystals(near, 6)})
            record("respawn", f"tick {t}", [beams, [n for n in bot.news() if n[0] != "gone"]])
        stand(20.5, 100, 6.5)
        spikes = [c for c in bot.crystals() if math.dist(c[0], near) > 30]
        record("respawn", "the spikes' crystals now", spikes)
        for (x, y, z), *_ in spikes:
            if x == 42.5 and z == 0.5:
                record("respawn", "what the first spike is of", {f"{dx} {dy} {dz}": named(s) for dy in range(-6, 6) for dz in range(-5, 6) for dx in range(-5, 6)
                                                                 if (s := bot.block(42 + dx, int(y) + dy, dz))})
                record("respawn", "what is saved of its crystal",
                       [ask(f"data get entity @e[type=end_crystal,x=42,y={int(y)},z=0,distance=..2,limit=1] {path}") for path in ("beam_target", "ShowBottom", "Invulnerable")])
        # ---- one of the four is hit
        stand(5.5, foot + 1, 0.5)
        bot.news()
        (eid,) = [i for i, e in bot.entities.items() if e["type"] == mc.ENTITY_TYPE["kEndCrystal"] and e["pos"][0] == 3.5 and e["pos"][2] == 0.5]
        console(f"{END}setblock 5 {foot + 1} 0 air\neffect give {name} minecraft:resistance infinite 4 true")
        bot.c.send("attack", varint(eid))
        bot.c.send("punch")
        lock.sync()
        run(1)
        record("respawn", "one of them destroyed: what is told", bot.news())
        record("respawn", "...the way home", way_home(foot))
        record("respawn", "...the crystals about it", bot.crystals(near, 6))
        stand(20.5, 100, 6.5)
        record("respawn", "...the spikes' crystals", [c for c in bot.crystals() if math.dist(c[0], near) > 30])
        run(60)
        record("respawn", "...sixty ticks on", bot.news())
        # ---- once more, to the end
        stand(8.5, 100, 8.5)
        there = {c[0][0::2] for c in map(tuple, bot.crystals(near, 6))}
        for x, z in rim:
            if (x + 0.5, z + 0.5) not in {tuple(p) for p in there}:
                put(x, z)
        stand(8.5, 100, 8.5)
        bot.news()
        turned, was = [], None
        for t in range(1, 1 + 101 + 400 + 1):       # (ten spikes, forty ticks each: when the beams turn, and to where)
            run(1)
            beams = sorted({str(c[1]) for c in bot.crystals(near, 6)})
            if beams != was:
                turned.append([t, beams])
            was = beams
        record("respawn", "once more: when the beams turn", turned)
        bot.news()
        for t in range(-3, 104):
            run(1)
            got = [n for n in bot.news() if n[0] != "gone"]
            beams = sorted({str(c[1]) for c in bot.crystals(near, 6)})
            record("respawn", f"the last stage, tick {t}", [beams, got, len(bot.screen())])
        run(1)
        record("respawn", "it is over: the way home", way_home(foot))
        record("respawn", "it is over: the crystals", bot.crystals())
        record("respawn", "it is over: the bar", bot.screen())

    # ---------------------------------------------------------------- gateway
    if wants("gateway"):
        for x, z in ((300, 20), (-70, 290)):
            stand(x + 4.5, 80, z + 0.5)
            console(f"{END}setblock {x} 75 {z} end_gateway{{Age:300L}}")
            lock.sync()
            console(f"{END}tp {name} {x + 0.5} 75 {z + 0.5}")
            lock.sync()
            # (From where it stands, not from where the bot is by now: who is in a game that stands ticks all the same, and may be through.)
            wait(lambda: math.dist(bot.pos, (x + 0.5, 75, z + 0.5)) > 100, "the other side of a gateway")
            lock.sync()
            lock.chunks(bot, VIEW)
            for _ in range(4):
                lock.mark()
            bot.absorb()
            record("gateway", f"from {x} {z}: where it comes out", bot.pos)
            said = ask(f"data get block {x} 75 {z} exit_portal")
            record("gateway", f"from {x} {z}: its exit", said)
            at = [int(v) for v in re.findall(r"-?\d+", said[0].split("[I;")[-1])][:3] if said else None
            if at:
                record("gateway", f"from {x} {z}: what stands there", {f"{dx} {dy} {dz}": named(s) for dy in range(-12, 4) for dz in range(-2, 3)
                                                                       for dx in range(-2, 3) if (s := bot.block(at[0] + dx, at[1] + dy, at[2] + dz))})
                record("gateway", f"from {x} {z}: where that leads", ask(f"data get block {at[0]} {at[1]} {at[2]} exit_portal"))
    lock.close()
    return out


# EnderDragonFight.spawnNewGateway: "Mth.floor(96 * Math.cos(2 * (-PI + 0.15707963267948966 * gateway)))", and the sine
GATEWAYS = [(math.floor(96.0 * math.cos(2.0 * (-math.pi + 0.15707963267948966 * i))), math.floor(96.0 * math.sin(2.0 * (-math.pi + 0.15707963267948966 * i))))
            for i in range(20)]


def write_end(world: Path) -> None:
    """A world of the seed whose overworld is flat - nobody is there for long - and whose end is what vanilla makes."""
    write_world(world, SEED, pack=None)
    layers = [{"block": f"minecraft:{block}", "height": height} for block, height in (("bedrock", 1), ("dirt", 2), ("grass_block", 1))]
    flat = {"generator": {"type": "minecraft:flat", "settings": {"biome": "minecraft:plains", "features": mc.Byte(0), "lakes": mc.Byte(0), "layers": layers,
                                                                 "structure_overrides": []}}, "type": "minecraft:overworld"}
    settings = {"DataVersion": mc.META["world_version"], "data": {
        "bonus_chest": mc.Byte(0), "generate_structures": mc.Byte(0), "seed": mc.Long(SEED), "dimensions": {
            "minecraft:overworld": flat,
            "minecraft:the_nether": {"generator": {"biome_source": {"preset": "minecraft:nether", "type": "minecraft:multi_noise"}, "settings": "minecraft:nether",
                                                   "type": "minecraft:noise"}, "type": "minecraft:the_nether"},
            "minecraft:the_end": {"generator": {"biome_source": {"type": "minecraft:the_end"}, "settings": "minecraft:end", "type": "minecraft:noise"},
                                  "type": "minecraft:the_end"}}}}
    (world / "data" / "minecraft" / "world_gen_settings.dat").write_bytes(gzip.compress(tag_file(settings)))


def record_vanilla(out: str, name: str, only: set) -> None:
    world = SERVER_DIR / WORLD
    shutil.rmtree(world, ignore_errors=True)
    try:
        write_end(world)
        v = Vanilla(WORLD, Path(tempfile.gettempdir()) / "end_probe_vanilla.log")
        try:
            v.until(r"Done \(")
            v.cmd("gamerule minecraft:spawn_mobs false")
            Path(out).write_text(json.dumps(session(PORT, name, v.cmd, only)))
        finally:
            v.cmd("tick unfreeze", "tick rate 20")
            v.stop()
    finally:
        shutil.rmtree(world, ignore_errors=True)


def record_ours(exe: str, out: str, name: str, only: set) -> None:
    with socket.socket() as free:
        free.bind(("127.0.0.1", 0))
        port = free.getsockname()[1]
    tmp = Path(tempfile.mkdtemp(prefix="end-probe-"))
    log = open(tmp / "server.log", "w")
    proc = subprocess.Popen([str(Path(exe).resolve()), "--server-ip=127.0.0.1", f"--server-port={port}", "--online-mode=false", "--white-list=false", "--spawn-mobs=false", "--respawn-radius=0",
                             f"--view-distance={VIEW}", "--simulation-distance=2", "--config=/nonexistent", f"--level-name={tmp / 'world'}", f"--level-seed={SEED}",
                             "--level-type=minecraft:flat", "--generate-structures=false", f"--ops-file={tmp / 'ops.json'}", "--difficulty=peaceful"],
                            stdin=subprocess.PIPE, stdout=log, stderr=log, cwd=tmp)
    try:
        end = time.time() + 60
        while "listening on" not in (tmp / "server.log").read_text():
            if proc.poll() is not None or time.time() > end:
                raise SystemExit("our server did not start:\n" + (tmp / "server.log").read_text())
            time.sleep(0.05)

        def console(*lines: str) -> None:
            proc.stdin.write("".join(line + "\n" for line in lines).encode())
            proc.stdin.flush()
        Path(out).write_text(json.dumps(session(port, name, console, only)))
    finally:
        plat.ask_stop(proc)
        code = proc.wait(timeout=60)
        log.close()
        print((tmp / "server.log").read_text()[-4000:])
        print(f"our server exited with {code}")
        shutil.rmtree(tmp, ignore_errors=True)


def diff(ref: str, got: str, verbose: bool) -> int:
    theirs, ours = dict(json.loads(Path(ref).read_text())), dict(json.loads(Path(got).read_text()))
    bad = 0
    for step, value in theirs.items():
        other = ours.get(step, "not recorded")
        same = value == other
        bad += not same
        print(f"== {step}: {'same' if same else 'DIFFERENT'}")
        if same:
            if verbose:
                print(f"     {json.dumps(value)[:600]}")
            continue
        if isinstance(value, dict) and isinstance(other, dict):
            for k in sorted(set(value) | set(other)):
                if value.get(k) != other.get(k):
                    print(f"   {k}: < {value.get(k)}   > {other.get(k)}")
        else:
            print(f" < {json.dumps(value)[:1500]}\n > {json.dumps(other)[:1500]}")
    for step in ours:
        if step not in theirs:
            bad += 1
            print(f"== {step}: DIFFERENT (recorded on ours alone)")
    print(f"{bad} steps differ (of {len(theirs)})")
    return bad


def main() -> int:
    only = {word for arg in sys.argv if arg.startswith("--only=") for word in arg[len("--only="):].split(",") if word}
    argv = [arg for arg in sys.argv[1:] if arg != "-v" and not arg.startswith("--only=")]
    what, args = (argv[0], argv[1:]) if argv else ("", [])
    if only and what in ("vanilla", "ours") and not any(w in part for part in PARTS for w in only):
        print(f"--only names no part; there are: {', '.join(PARTS)}")
        return 2
    if what == "vanilla" and args:
        record_vanilla(args[0], args[1] if len(args) > 1 else "ProbeE", only)
        return 0
    if what == "ours" and len(args) > 1:
        record_ours(args[0], args[1], args[2] if len(args) > 2 else "ProbeE", only)
        return 0
    if what == "diff" and len(args) == 2:
        return 1 if diff(args[0], args[1], "-v" in sys.argv) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
