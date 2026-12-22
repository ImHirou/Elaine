#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a dragon of the end do? Record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py dragon_probe                  # both servers, both recordings, the diff
    tools/vanilla/compare.py dragon_probe -k flight        # only that part: flight, about, strike, hit, shot, potion, blast, wall, sit, mend, breath, death, tag
    dragon_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    dragon_probe.py diff <vanilla.json> <ours.json>
    dragon_probe.py emit <vanilla.json> [dragon_flights.bin]   # the recorded flights, for tests/unit/dragon_test.cpp

`record` joins two bots (tests/integration/mcproto.py, offline mode), A an operator who asks, B who acts. The game stands still
(pace.py) but for the ticks a step asks for, and the dragon is summoned in the overworld: there it has no fight, no crystals,
and the middle it lands on, and dies at, is the grass at (0, 0) - so the whole recording is made there, not on a spot of its own.

  flight    a dragon that is dying (DragonPhase 9) or landing (3) flies to the middle, one that hovers (10) to where it was
            put: none of that is drawn. Where it is, how fast and how turned, tick by tick, as `/data get entity` shows it
            (the shortest decimals that name the doubles: the state bit for bit) - past nothing, and through a wall that stops
            it (obsidian: it is slowed). What it draws - it circles, takes off - is compared as whether it stays about.
  about     forty-five thousand ticks of one that is let be, somebody near the middle: from what to what it goes, how far it flies.
  strike    who is where its wings and its head go: thrown how, and what it takes.
  hit       B hits each of its eight parts, and the dragon by its own number: what it takes, with what B hears of it.
  shot      arrows and snowballs at its parts, of one that hovers, one that sits, one that lands.
  potion    a bottle that breaks on its head, its body and a wing: where the cloud is that a lingering one leaves, and what a splash
            of harming and of poison does to it, a player's and nobody's.
  blast     a TNT beside it: the hardest of what its parts and it take.
  wall      what it flies through, and what of that is left.
  sit       it lands beside B: what it is about, tick by tick, how it turns to B, and that it takes off once it has lost a
            quarter of its health.
  mend      a crystal within its reach, and out of it: how fast it is mended. (No fight here: nothing comes of that crystal's end.)
  breath    the cloud before it as it breathes, where it lies and what it is; and who stands in it.
  death     one that is killed as it flies, one as it sits, one by /kill: how long it takes, where it goes, the orbs - when, how
            much in all -, what is heard.
  tag       what a dragon saves, and what a tag says of its phase that is none.

What a step says is worked out as it is recorded, and compared as it stands; a row that begins with "~" is of what is drawn:
two numbers in it are the same within a third.
"""
from __future__ import annotations

import json
import math
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from swing_probe import Hands, STAB, _sound_names  # noqa: E402

FLOOR = -60
PARTS = ["head", "neck", "body", "tail1", "tail2", "tail3", "wing1", "wing2"]
LOGGED = {"system_chat", "add_entity", "remove_entities", "entity_event", "damage_event", "sound", "level_event", "animate",
          "block_update", "section_blocks_update", "set_health", "level_particles", "container_set_slot", "disconnect"}
DRAGON, ORB, ARROW = (mc.ENTITY_TYPE[k] for k in ("kEnderDragon", "kExperienceOrb", "kArrow"))
_NUM = r"(-?[0-9.]+(?:[eE]-?[0-9]+)?)[dfbs]?"


def _plain(v) -> str:
    if isinstance(v, str):
        return v
    return str(v.get("text", "")) + "".join(_plain(x) for x in v.get("extra", []))


class Bot(Hands):
    logged = LOGGED


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    lock = Lockstep(console_of(console))
    steps: list[dict] = []
    flights: list[dict] = []
    section = ["setup"]
    a, b = Bot(port, name_a), Bot(port, name_b)
    a.begin(lock)
    b.begin(lock)
    made = [0]

    def wanted(part: str) -> bool:
        section[0] = part
        return not only or part in only

    def say(name: str, *rows) -> None:
        steps.append({"step": f"{section[0]}: {name}", "rows": [str(r) for r in rows]})
        print(f"{section[0]}: {name}: {len(rows)} rows")

    def cmd(*lines: str) -> None:
        for line in lines:
            lock.console(line)

    # Each by a UUID of its own (tag -> as a tag has it, as a command does): no selector finds what is dying (Entity.isAlive).
    uuids: dict[str, tuple[str, str]] = {}
    ours = zlib.crc32((name_a + name_b).encode()) & 0x7FFFFFFF

    # ---- what an operator is told
    def data(tag: str, path: str = "") -> str | None:
        return ask(uuids[tag][1], path)

    def ask(whom: str, path: str = "") -> str | None:
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get entity {whom}" + (f" {path}" if path else "")))
        lock.sync()
        for kind, raw in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(raw)).nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                    return _plain(said["with"][-1])
        return None

    def number(text: str, key: str, n: int = 1):
        m = re.search(r"\b" + key + r": " + (r"\[" + ", ".join([_NUM] * n) + r"\]" if n > 1 else _NUM), text)
        return None if not m else [float(g) + 0.0 for g in m.groups()] if n > 1 else float(m.group(1)) + 0.0

    def state(tag: str) -> dict | None:
        text = data(tag)
        if text is None:
            return None
        return {"pos": number(text, "Pos", 3), "vel": number(text, "Motion", 3), "rot": number(text, "Rotation", 2),
                "phase": number(text, "DragonPhase"), "health": number(text, "Health"), "death": number(text, "DragonDeathTime"),
                "sat": number(text, "sitting_damage_received")}

    def ids(since: int, kind: int) -> list[int]:
        out = []
        for name, raw in a.log[since:]:
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(raw))
                eid = r.varint()
                r.take(16)
                if r.varint() == kind:
                    out.append(eid)
        return out

    def summon(what: str, x: float, y: float, z: float, more: str = "") -> tuple[str, int]:
        """Its tag, and its number (of what A is shown)."""
        made[0] += 1
        tag = f"dp{made[0]}"
        mark = len(a.log)
        uuids[tag] = f"[I;{ours},{made[0]},0,{made[0]}]", f"{ours:08x}-{made[0] >> 16:04x}-{made[0] & 0xFFFF:04x}-0000-{made[0]:012x}"
        cmd(f'summon minecraft:{what} {x!r} {y!r} {z!r} {{Tags:["dp","{tag}"],UUID:{uuids[tag][0]}{"," + more if more else ""}}}')
        lock.sync()
        for _ in range(4):
            lock.mark()
        kind = mc.ENTITY_TYPE["k" + "".join(w.capitalize() for w in what.split("_"))]
        seen = ids(mark, kind)
        return tag, seen[0] if seen else -1

    def dragon(x: float, y: float, z: float, phase: int = 10, more: str = "", yaw: float = 0.0) -> tuple[str, int]:
        return summon("ender_dragon", x, y, z, f"DragonPhase:{phase},Rotation:[{yaw}f,0f]" + ("," + more if more else ""))

    def clear() -> None:
        """Nothing of the last step is left: it is gone (the void is far: `kill` of a dragon is `remove`)."""
        cmd("kill @e[tag=dp]", "kill @e[type=experience_orb]", "kill @e[type=item]", "kill @e[type=arrow]")
        # (The ground about the middle, which one that lands is in and takes away: how high it is, is where the next one goes.)
        cmd("fill -15 -63 -15 15 -62 15 minecraft:dirt", "fill -15 -61 -15 15 -61 15 minecraft:grass_block")
        lock.sync()
        lock.run(1)

    def heard(bot, since: int, *kinds: str) -> list[str]:
        """What a bot was told, without what is drawn (a pitch, a seed) and without where it was told of."""
        out = []
        for name, raw in bot.log[since:]:
            if name not in kinds:
                continue
            r = mc.Reader(bytes.fromhex(raw))
            if name == "sound":
                holder = r.varint()
                sound = SOUNDS[holder - 1] if holder else r.str()
                source = r.varint()
                r.take(12)
                if "ender_dragon.ambient" not in sound:     # (when it is heard by itself is drawn, every tick: Mob.baseTick)
                    out.append(f"sound {sound} source {source} volume {r.f32():.2f}")
            elif name == "level_event":
                event = r.i32()
                r.take(8)
                out.append(f"level event {event} data {r.i32()} everywhere {r.take(1)[0]}")
            elif name == "entity_event":
                r.i32()
                out.append(f"entity event {r.take(1)[0]}")
            elif name == "damage_event":
                r.varint()
                out.append(f"damage event {DAMAGE[r.varint()]}")
            elif name == "animate":
                r.varint()
                out.append(f"animate {r.take(1)[0]}")
            elif name == "level_particles":
                out.append("particles")
        return out

    ALL = ("sound", "level_event", "entity_event", "damage_event", "animate", "level_particles")
    SOUNDS = _sound_names()
    DAMAGE = mc.load_registry("damage_type")

    # (No drops, no mobs, noon, normal: a hit on a player is what it is. The middle, and no more than bedrock, a layer of dirt and
    # grass under it: the world is flat.)
    cmd("gamerule minecraft:spawn_mobs false", "gamerule minecraft:natural_health_regeneration false", "difficulty normal",
        "time set noon", "gamerule minecraft:advance_weather false", "weather clear", f"op {name_a}", f"gamemode creative {name_a}", f"gamemode creative {name_b}", f"tp {name_a} 8.5 {FLOOR} 24.5",
        f"tp {name_b} 24.5 {FLOOR} 8.5")
    lock.sync()
    lock.chunks(a)
    lock.chunks(b)
    lock.run(2)

    def put(bot, x: float, y: float, z: float, yaw: float = 0.0, pitch: float = 0.0) -> None:
        cmd(f"tp {bot.name} {x!r} {y!r} {z!r} {yaw} {pitch}")
        lock.sync()
        lock.chunks(bot)
        bot.move(ground=y <= FLOOR)     # (as a client says it: a sword sweeps from the ground)
        bot.tick_end()
        lock.sync()

    # ------------------------------------------------------------------ flight
    def fly(name: str, x: float, y: float, z: float, phase: int, yaw: float, ticks: int, more: str = "", wall: list | None = None) -> None:
        put(b, float(round(x * 0.6)) + 0.5, FLOOR, float(round(z * 0.6)) + 0.5)
        if wall:
            cmd("fill %d %d %d %d %d %d minecraft:obsidian" % tuple(wall))
            lock.sync()
        tag, _ = dragon(x, y, z, phase, more, yaw)
        states = [state(tag)]
        for _ in range(ticks):
            lock.run(1)
            now = state(tag)
            if now is None:
                break
            states.append(now)
            if now["phase"] != phase or now["death"]:
                break
        clear()
        if wall:
            cmd("fill %d %d %d %d %d %d minecraft:air" % tuple(wall))
            lock.sync()
        flights.append({"name": name, "phase": phase, "wall": wall or [], "states": states})
        say(name, *(f"tick {i}: {s['pos']} {s['vel']} {s['rot'][0]!r} phase {s['phase']:g} health {s['health']:g} dying {s['death']:g}"
                    for i, s in enumerate(states)))

    if wanted("flight"):
        fly("dying, from the east", 44.0, -30.0, 6.0, 9, 0.0, 90)
        fly("dying, thrown as it goes, its back to where it is going", -40.0, -38.0, -21.5, 9, 135.0, 120, "Motion:[0.7d,0.4d,-0.9d]")
        fly("dying, straight above the middle", 0.5, 10.0, 0.5, 9, 77.0, 80)
        fly("landing, from the south", 9.0, -44.0, 45.0, 3, 0.0, 200)
        fly("landing, from beside the middle", 14.0, -58.0, -9.0, 3, -120.0, 200)
        fly("landing, from high up", -20.0, -8.0, 12.0, 3, 300.0, 250)
        fly("hovering: it stays", 12.25, -40.0, 12.75, 10, 33.0, 40)
        fly("hovering, and pushed", 12.25, -40.0, 12.75, 10, 33.0, 80, "Motion:[1.5d,-0.6d,0.3d]")
        fly("dying, through a wall that stops it", 40.0, -40.0, 0.5, 9, 0.0, 110, wall=[14, -59, -8, 16, -40, 8])
        # What draws: nodes, heights. Whether it is about where it is to be.
        for name, phase, y in (("it circles", 0, 20.0), ("it takes off", 4, FLOOR + 1.0)):
            put(b, 24.5, FLOOR, 8.5)
            tag, _ = dragon(20.0, y, 20.0, phase)
            lock.run(60)
            now = state(tag)
            say(name, f"phase {now['phase']:g}", f"within the world of its nodes: {math.hypot(now['pos'][0], now['pos'][2]) < 90}",
                f"up: {now['pos'][1] > y}")
            clear()

    # ------------------------------------------------------------------ about: what it is about, left to itself, and how it goes from one to the next
    if wanted("about"):
        # (Four more stand about the middle, and A is one: a dragon that is over a chunk nobody's view has ticking stops there.)
        put(a, 32.5, FLOOR, 32.5)
        others = []
        for i, (x, z) in enumerate(((-32.5, 32.5), (32.5, -32.5), (-32.5, -32.5))):
            others.append(Bot(port, f"{name_a[:14]}_{i}"))
            others[-1].begin(lock)
            cmd(f"gamemode creative {others[-1].name}")
            put(others[-1], x, FLOOR, z)
        put(b, 9.5, FLOOR, 9.5)
        cmd(f"gamemode survival {name_b}", f"effect give {name_b} minecraft:resistance infinite 4", f"attribute {name_b} minecraft:knockback_resistance base set 1")
        lock.sync()
        tag, _ = dragon(36.0, 80.0, 8.0, 0)        # (its nodes are no lower than 73, whatever the ground)
        was, since, tick, turns, lasted = 0, 0, 0, {}, {}
        begun = {bot: len(bot.log) for bot in (a, b)}
        far = high = 0.0
        low = 1000.0
        while tick < 45000:
            lock.run(25)
            tick += 25
            now = state(tag)
            if now is None:         # it flew out of all that is loaded, and is saved there (on ours the chunk is brought in): another
                print("  out of the world at", at)
                tag, _ = dragon(36.0, 80.0, 8.0, 0)
                was, since = 0, tick
                continue
            at = now
            far, high, low = max(far, math.hypot(now["pos"][0], now["pos"][2])), max(high, now["pos"][1]), min(low, now["pos"][1])
            if now["phase"] != was:
                turns[was, int(now["phase"])] = turns.get((was, int(now["phase"])), 0) + 1
                lasted.setdefault(was, []).append(tick - since)
                was, since = int(now["phase"]), tick
        for missed, (x, y, z) in {(0, 3): (0, 2, 3), (5, 0): (5, 4, 0)}.items():    # (two turns within twenty-five ticks)
            if turns.pop(missed, 0):
                turns[x, y] = turns[y, z] = 1
        say("forty-five thousand ticks of one that is let be, somebody near the middle", *(f"from {x} to {y}" for x, y in sorted(turns)),
            f"~ no further from the middle than {far:.0f}, no higher than {high + 100:.0f}", f"no lower than the ground: {low > FLOOR - 4}",
            *(f"~ {phase} lasts {sum(t) / len(t):.0f}" for phase, t in sorted(lasted.items()) if phase in (5, 7)))
        # (LevelEvent.SOUND_DRAGON_FIREBALL, by whom it is near enough to be heard; its splash.)
        said = {row.split()[2] for bot, mark in begun.items() for row in heard(bot, mark, "level_event")}
        say("...what is heard of it", f"it spits: {'1017' in said}", f"and that lands: {'2006' in said}")
        print("  ", turns, {k: round(sum(v) / len(v)) for k, v in lasted.items()}, tick)
        clear()
        cmd(f"attribute {name_b} minecraft:knockback_resistance base reset", f"effect clear {name_b}", f"gamemode creative {name_b}")
        for bot in others:
            lock.leave(bot)
            bot.c.close()
        put(a, 8.5, FLOOR, 24.5)

    # ------------------------------------------------------------------ strike
    HX, HY, HZ = 8.5, -40.0, 8.5      # where a dragon hovers for the parts below: its head is 6.5 north of it, and a block lower

    def husk(dx: float, dy: float, dz: float, more: str = "") -> str:
        return summon("husk", HX + dx, HY + dy, HZ + dz, "NoGravity:1b,Silent:1b,attributes:[{id:\"minecraft:movement_speed\",base:0d},"
                      "{id:\"minecraft:attack_damage\",base:0d}]" + ("," + more if more else ""))[0]

    def of_husk(tag: str) -> str:
        text = data(tag)
        return "gone" if text is None else f"health {number(text, 'Health')} moves {number(text, 'Motion', 3)}"

    if wanted("strike"):
        put(b, 24.5, FLOOR, 24.5)
        # (Without a mind of its own nothing moves it, and it is hurt all the same.)
        for name, phase, dx, dy, dz in (("under a wing of one that hovers", 10, 5.0, 0.0, 1.0), ("under the other", 10, -6.0, 0.5, -1.0),
                                        ("before the head of one that hovers", 10, 0.0, -1.5, -7.0), ("at its neck", 10, 1.5, -1.0, -4.0),
                                        ("out of its reach", 10, 0.0, 6.0, 0.0),
                                        ("under a wing of one that is dying", 9, 5.0, 0.0, 1.0),
                                        ("before the head of one that is dying", 9, 0.0, -1.5, -7.0)):
            for how in ("", "NoAI:1b"):
                tag = husk(dx, dy, dz, how)
                dragon(HX, HY, HZ, phase)
                rows = []
                for tick in (1, 2, 3):
                    lock.run(1)
                    rows.append(f"tick {tick}: {of_husk(tag)}")
                lock.run(12)
                rows.append(f"tick 15: health {number(data(tag) or 'Health: 0', 'Health')}")
                say(f"a husk {name}{' that does not think' if how else ''}", *rows)
                clear()
        # Somebody who lives hurt it so long ago (LivingEntity.baseTick forgets who, after a hundred ticks, and knows the time anew: its wings
        # let it be for three ticks more), or somebody who is not there.
        for since in (94, 98, 100, 101):
            for whom in ("one that lives", "one that is not there"):
                by, _ = summon("husk", HX, FLOOR, 24.5, "NoAI:1b,Silent:1b")
                other = uuids[by][0] if whom == "one that lives" else "[I;1,2,3,4]"
                tag = husk(5.0, 0.0, 1.0, f"NoAI:1b,last_hurt_by_mob:{other},ticks_since_last_hurt_by_mob:{since}")
                lock.run(3)
                dragon(HX, HY, HZ, 9)
                rows = []
                for tick in (1, 2, 3, 4):
                    lock.run(1)
                    rows.append(f"tick {tick}: health {number(data(tag) or 'Health: 0', 'Health')}")
                say(f"a husk under a wing, hurt {since} ticks before it was made by {whom}", *rows)
                clear()
        # A player: what it takes, and that one who is given everything is let be.
        for mode in ("survival", "creative"):
            put(b, HX, HY - 1.0, HZ - 6.5)
            cmd(f"setblock {math.floor(HX)} {math.floor(HY) - 2} {math.floor(HZ - 6.5)} minecraft:barrier", f"gamemode {mode} {name_b}")
            lock.sync()
            dragon(HX, HY, HZ, 10)
            mark = len(b.log)
            lock.run(2)
            lock.sync()
            health = [struct.unpack(">f", bytes.fromhex(raw)[:4])[0] for n, raw in b.log[mark:] if n == "set_health"]
            say(f"B, in {mode}, before its head", f"health {health[-1:]}", *heard(b, mark, "damage_event"))
            clear()
            cmd(f"gamemode creative {name_b}", f"effect give {name_b} minecraft:instant_health 1 10")
            lock.sync()
            lock.run(2)
        cmd(f"setblock {math.floor(HX)} {math.floor(HY) - 2} {math.floor(HZ - 6.5)} minecraft:air")

    # ------------------------------------------------------------------ hit
    # Where B stands to hit a part, from where the dragon is: within a creative player's reach of it, and three more.
    BESIDE = {"head": (3.0, 0.0, -6.5), "neck": (3.5, 0.0, -5.5), "body": (4.0, 0.0, -0.5), "tail1": (3.0, 1.0, 3.5),
              "tail2": (3.0, 1.0, 5.5), "tail3": (3.0, 1.0, 7.5), "wing1": (7.0, 2.0, 1.5), "wing2": (-7.0, 2.0, 1.5)}

    def hold(item: str | None, ench: dict | None = None) -> None:
        b.give(36, item, 1, {"kEnchantments": mc.varint(len(ench)) + b"".join(mc.varint(ENCH["minecraft:" + k]) + mc.varint(v) for k, v in ench.items())}
               if ench else None)
        b.select(0)
        lock.sync()
        for _ in range(40):     # (an arm that has rested: its ticks are the server's loops)
            b.tick_end()
            lock.mark()

    ENCH = {n: i for i, n in enumerate(mc.load_registry("enchantment"))}

    def beside(part: str) -> None:
        dx, dy, dz = BESIDE[part]
        put(b, HX + dx, HY + dy, HZ + dz)

    def struck(name: str, part: str, act, phase: int = 10, more: str = "", own: bool = False, after: int = 1) -> None:
        """B beside a part of a dragon that has had two ticks, `act(id)`: what its health is behind it, and what B was told."""
        beside(part)
        tag, eid = dragon(HX, HY, HZ, phase, more)
        lock.run(2)
        lock.sync()
        before = state(tag)
        mark = len(b.log)
        act(eid if own else eid + 1 + PARTS.index(part))
        lock.sync()
        told = heard(b, mark, *ALL)
        now = state(tag)
        rows = [f"health {before['health']!r} -> {now['health']!r}", f"phase {now['phase']:g}, taken as it sat {now['sat']!r}",
                f"moves {now['vel']}"] + told
        if after:
            lock.run(after)
            now = state(tag)
            rows += [f"{after} ticks on: {now['pos']} {now['vel']} phase {now['phase']:g} health {now['health']!r}"]
        say(name, *rows)
        clear()

    if wanted("hit"):
        hold(None)
        struck("the head, with a fist", "head", b.attack)
        hold("kDiamondSword")
        for part in PARTS:
            struck(f"its {part}, with a sword", part, b.attack)
        struck("the dragon by its own number, from beside its body", "body", b.attack, own=True)
        hold("kDiamondAxe", {"sharpness": 5, "knockback": 2, "fire_aspect": 2})
        struck("the head, with an axe that is sharp, throws and burns", "head", b.attack)
        struck("the body, with the same", "body", b.attack)
        hold("kDiamondSword", {"smite": 5, "bane_of_arthropods": 5})
        struck("the head, with what is hard on others", "head", b.attack)
        hold("kDiamondSword")
        struck("one that is dying", "head", b.attack, phase=9)
        struck("one that nothing hurts", "head", b.attack, more="Invulnerable:1b")

        def twice(eid: int) -> None:
            b.attack(eid)
            for _ in range(40):
                b.tick_end()
                lock.mark()
            b.attack(eid)
        struck("the head twice, within its half a second", "head", twice)

        def body_then_head(eid: int) -> None:
            b.attack(eid + 2)
            for _ in range(40):
                b.tick_end()
                lock.mark()
            b.attack(eid)
        struck("its body, and its head behind that: what that is harder by", "head", body_then_head)
        # What is too far, and what is none of it.
        beside("head")
        tag, eid = dragon(HX, HY, HZ)
        lock.run(2)
        lock.sync()
        for name, target in (("its tail from beside its head: too far", eid + 6), ("a number behind its last", eid + 9)):
            b.attack(target)
            lock.sync()
            say(name, f"health {state(tag)['health']!r}")
        clear()
        # From a floor a sword sweeps: over who is about the part - the dragon itself is, where it is near enough.
        floor = [math.floor(HX) - 1, math.floor(HY) - 1, math.floor(HZ) - 9, math.floor(HX) + 5, math.floor(HY) - 1, math.floor(HZ) + 2]
        for name, dx, dz, part, near in (("the head", 3.0, -6.5, 0, (1.0, 0.0, -8.0)), ("the body", 2.6, -0.5, 2, (3.2, 0.0, 1.0))):
            put(b, HX + dx, HY, HZ + dz)
            tag, eid = dragon(HX, HY, HZ)
            lock.run(2)
            husks = husk(*near)
            cmd("fill %d %d %d %d %d %d minecraft:bedrock" % tuple(floor))
            lock.sync()
            for _ in range(40):
                b.move(ground=True)
                b.tick_end()
                lock.mark()
            mark = len(b.log)
            b.attack(eid + 1 + part)
            lock.sync()
            say(f"{name}, from a floor, a husk beside it", f"health {state(tag)['health']!r}", of_husk(husks), *heard(b, mark, *ALL))
            clear()
            cmd("fill %d %d %d %d %d %d minecraft:air" % tuple(floor))
            lock.sync()
        # A spear: a stab along the look, through all the parts there are.
        hold("kDiamondSpear")
        for name, dx, dy, dz, yaw in (("from beside its head", 3.5, -0.6, -6.0, 90.0), ("from behind its tail", 0.0, 1.0, 10.8, 180.0)):
            put(b, HX + dx, HY + dy - 1.62, HZ + dz, yaw, 0.0)
            tag, eid = dragon(HX, HY, HZ)
            lock.run(2)
            for _ in range(40):
                b.tick_end()
                lock.mark()
            mark = len(b.log)
            b.action(STAB)
            lock.sync()
            say(f"a stab {name}", f"health {state(tag)['health']!r}", *heard(b, mark, *ALL))
            clear()
        hold(None)
        # A middle click on a part: its egg.
        beside("head")
        tag, eid = dragon(HX, HY, HZ)
        lock.run(2)
        lock.sync()
        mark = len(b.log)
        b.c.send("pick_item_from_entity", mc.varint(eid + 1) + b"\x00")
        lock.sync()
        say("a middle click on its head", *(raw[-12:] for n, raw in b.log[mark:] if n == "container_set_slot"))
        clear()

    # ------------------------------------------------------------------ shot
    UUID_B = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
    if wanted("shot"):
        put(b, 24.5, FLOOR, 8.5)
        for phase, what in ((10, "one that hovers"), (6, "one that sits"), (9, "one that is dying")):
            for part, (dx, dy, dz) in (("head", (0.0, -0.5, -6.5)), ("body", (0.0, 1.5, -0.5)), ("wing1", (4.5, 3.0, 0.0))):
                for kind, more in (("arrow", f"Owner:{UUID_B},LeftOwner:1b"), ("arrow", ""), ("snowball", f"Owner:{UUID_B},LeftOwner:1b")):
                    if phase == 9 and part != "head":
                        continue
                    tag, eid = dragon(HX, HY, HZ, phase)
                    lock.run(2)
                    at = state(tag)["pos"]
                    shot, _ = summon(kind, at[0] + dx + 4.0, at[1] + dy, at[2] + dz, "NoGravity:1b,Motion:[-1.5d,0.0d,0.0d]" + ("," + more if more else ""))
                    mark = len(a.log)
                    lock.run(4)
                    lock.sync()
                    now, flew = state(tag), data(shot)
                    say(f"{'a player' if more else 'nobody'}'s {kind} at the {part} of {what}", f"health {now['health']!r} phase {now['phase']:g}",
                        "the shot is gone" if flew is None else f"the shot is there, alight: {number(flew, 'Fire') > 0}",
                        *heard(a, mark, "sound", "damage_event"))
                    clear()

    # ------------------------------------------------------------------ potion
    if wanted("potion"):
        put(b, 24.5, FLOOR, 8.5)
        for part, (dx, dy, dz) in (("head", (0.0, 4.0, -6.5)), ("body", (0.0, 6.0, -0.5)), ("wing1", (4.5, 6.0, 0.5))):
            for kind, potion, whose in (("lingering_potion", "harming", "a player"), ("splash_potion", "strong_harming", "a player"),
                                        ("splash_potion", "strong_harming", "nobody"), ("splash_potion", "poison", "a player")):
                if kind == "splash_potion" and part == "wing1":
                    continue
                tag, eid = dragon(HX, HY, HZ)
                lock.run(2)
                at = state(tag)["pos"]
                bottle, _ = summon(kind, at[0] + dx, at[1] + dy, at[2] + dz, "Motion:[0.0d,-0.5d,0.0d],Item:{id:\"minecraft:%s\",count:1,"
                                   "components:{\"minecraft:potion_contents\":{potion:\"minecraft:%s\"}}}" % (kind, potion)
                                   + (f",Owner:{UUID_B},LeftOwner:1b" if whose == "a player" else ""))
                mark = len(a.log)
                flew = 0
                while data(bottle) is not None and flew < 30:
                    lock.run(1)
                    flew += 1
                cloud = ask("@e[type=area_effect_cloud,limit=1]")
                say(f"{whose}'s {kind} of {potion} over its {part}", f"broken in tick {flew}", f"health {state(tag)['health']!r}",
                    f"effects: {'active_effects' in (data(tag) or '')}", f"a cloud at {number(cloud, 'Pos', 3)}" if cloud else "no cloud",
                    *heard(a, mark, "damage_event", "level_event"))
                clear()
                cmd("kill @e[type=area_effect_cloud]")

    # ------------------------------------------------------------------ blast
    if wanted("blast"):
        put(b, 24.5, FLOOR, 24.5)
        for name, dx, dy, dz in (("before its head", 0.0, -1.0, -8.0), ("over its body", 0.0, 4.0, 0.0), ("at its tail", 0.0, 1.5, 9.0),
                                 ("two blocks beside a wing", 9.0, 2.0, 0.0), ("far under it", 0.0, -7.0, 0.0)):
            for phase in (10, 9):
                tag, _ = dragon(HX, HY, HZ, phase)
                lock.run(2)
                at = state(tag)["pos"]
                summon("tnt", at[0] + dx, at[1] + dy, at[2] + dz, "fuse:1s,NoGravity:1b")
                lock.run(1)
                now = state(tag)
                # (To a thousandth: a hit that is harder than the one before takes the rest, and which of its parts is hit first is
                # the order of a hash table of their numbers - Level.dragonParts -: the last bit of the sum is that order's.)
                say(f"a TNT {name} of one that {'hovers' if phase == 10 else 'is dying'}", f"health {now['health']:.3f} phase {now['phase']:g}",
                    f"moves {now['vel']}")
                clear()

    def changed(since: int) -> dict:
        """The blocks A was told of, and what each is by now."""
        out = {}
        for name, raw in a.log[since:]:
            r = mc.Reader(bytes.fromhex(raw))
            if name == "block_update":
                pos = mc.unpack_block_pos(r.u64())
                out[pos] = r.varint()
            elif name == "section_blocks_update":
                packed = r.u64()
                sx, sz, sy = packed >> 42, packed >> 20 & 0x3FFFFF, packed & 0xFFFFF
                sx, sz, sy = sx - (sx >> 21 << 22), sz - (sz >> 21 << 22), sy - (sy >> 19 << 20)
                for _ in range(r.varint()):
                    v = r.varlong()
                    out[sx * 16 + (v >> 8 & 15), sy * 16 + (v & 15), sz * 16 + (v >> 4 & 15)] = v >> 12
        return out

    # ------------------------------------------------------------------ wall
    if wanted("wall"):
        put(b, 24.5, FLOOR, 24.5)
        blocks = ["stone", "obsidian", "glass", "end_stone", "chest", "oak_log", "iron_bars", "oak_planks", "bedrock", "dirt", "water",
                  "cobweb", "fire", "light", "crying_obsidian", "diamond_block"]
        row = [(math.floor(HX) + i % 4 - 2, math.floor(HY) + i // 4, math.floor(HZ) - 1) for i in range(len(blocks))]
        for where, block in zip(row, blocks):
            cmd("setblock %d %d %d minecraft:%s strict" % (*where, block))
        cmd("setblock %d %d %d minecraft:oak_slab[waterlogged=true]" % (row[0][0], row[0][1] - 1, row[0][2]))
        lock.sync()
        mark = len(a.log)
        dragon(HX, HY, HZ)
        lock.run(1)
        lock.sync()
        events = [e for e in heard(a, mark, "level_event")]
        now = changed(mark)
        left = [f"{block}: {now.pop(where, 'stays')}" for where, block in zip(row, blocks)]
        left.append(f"what of the slab in water: {now.pop((row[0][0], row[0][1] - 1, row[0][2]), 'stays')}; and what else: {len(now)}")
        say("what it is in as it hovers", *left, *sorted(events))
        clear()
        cmd("fill %d %d %d %d %d %d minecraft:air" % (row[0][0] - 1, row[0][1] - 2, row[0][2], row[0][0] + 5, row[0][1] + 5, row[0][2]))
        lock.sync()

    # ------------------------------------------------------------------ sit
    if wanted("sit"):
        put(a, 24.5, FLOOR, 24.5)
        put(b, 9.0, FLOOR, 4.0)
        cmd(f"gamemode survival {name_b}", f"effect give {name_b} minecraft:resistance infinite 4")
        lock.sync()
        tag, _ = dragon(4.0, FLOOR + 1.0, -8.0, 3, yaw=20.0)
        rows, last = [], None
        for tick in range(1, 340):
            lock.run(1)
            now = state(tag)
            if now["phase"] != last:
                rows.append(f"tick {tick}: phase {now['phase']:g}")
                last = now["phase"]
            if now["phase"] == 6:
                rows.append(f"tick {tick}: turned {now['rot'][0]!r} at {now['pos']}")
        say("it lands beside B, who stays", *rows)
        clear()
        # Nobody is there: it looks about for five seconds, and takes off.
        cmd(f"gamemode creative {name_b}", f"effect clear {name_b}")
        lock.sync()
        tag, _ = dragon(0.5, float(FLOOR), 0.5, 6, yaw=20.0)
        rows, last = [], None
        for tick in range(1, 115):
            lock.run(1)
            now = state(tag)
            if now["phase"] != last:
                rows.append(f"tick {tick}: phase {now['phase']:g}")
                last = now["phase"]
        say("one that sits with nobody about", rows[0], rows[1] if len(rows) > 1 else "")
        clear()
        put(a, 8.5, FLOOR, 24.5)
        # A quarter of its health, as it sits.
        hold("kDiamondSword")
        for sat in (46.5, 42.5):
            struck(f"the head of one that has lost {sat} as it sat", "head", b.attack, phase=6, more=f"sitting_damage_received:{sat}f", after=0)
        hold(None)

    # ------------------------------------------------------------------ mend
    if wanted("mend"):
        put(b, 24.5, FLOOR, 8.5)
        # (It looks for the nearest one tick in ten, and is mended with every tenth of its ticks: after sixty it has found it.)
        for name, dx, dy, dz in (("a crystal twenty blocks off", 20.0, 4.0, 0.0), ("one thirty-nine to its side: its box is as wide as that", 0.0, 0.0, 39.0),
                                 ("one fifty blocks off", 0.0, 50.0, 0.0)):
            crystal, _ = summon("end_crystal", HX + dx, HY + dy, HZ + dz)
            tag, _ = dragon(HX, HY, HZ, 10, "Health:100f")
            lock.run(64)
            rows, was = [], state(tag)["health"]
            for tick in (74, 84, 94):
                lock.run(10)
                now = state(tag)["health"]
                rows.append(f"tick {tick}: {now - was:+g}")
                was = now
            cmd(f"kill {uuids[crystal][1]}")
            lock.sync()
            lock.run(20)
            say(name, *rows, f"without it: {state(tag)['health'] - was:+g}")
            clear()
        tag, _ = dragon(HX, HY, HZ, 10)
        crystal, _ = summon("end_crystal", HX, HY + 6, HZ + 12)
        lock.run(80)
        say("one that is whole", f"health {state(tag)['health']:g}")
        cmd(f"kill {uuids[crystal][1]}")
        clear()

    # ------------------------------------------------------------------ breath
    if wanted("breath"):
        put(a, 24.5, FLOOR, 24.5)
        put(b, 24.5, FLOOR, 8.5)
        for name, y, yaw in (("on the ground", float(FLOOR), 20.0), ("from twenty blocks up", FLOOR + 20.0, -130.0)):
            tag, _ = dragon(0.5, y, 0.5, 5, yaw=yaw)
            rows = []
            for tick in (9, 10, 11, 60, 199, 200, 201):
                lock.run(tick - (int(rows[-1].split(":")[0][5:]) if rows else 0))
                cloud = ask("@e[type=area_effect_cloud,limit=1]")
                if cloud:
                    cloud = re.sub(r"(UUID|Owner): \[I;[^\]]*\],? ?", "", cloud)
                    cloud = ", ".join(sorted(re.findall(r"\w+: (?:\{[^{}]*(?:\{[^{}]*\}[^{}]*)*\}|\[[^\]]*\]|[^,{}\[\]]+)", cloud[1:-1])))
                now = state(tag)
                rows.append(f"tick {tick}: phase {now['phase']:g}, " + (cloud or "no cloud"))
            say(f"its breath {name}", *rows)
            clear()
            cmd("kill @e[type=area_effect_cloud]")
        # Who stands in it.
        cmd(f"gamemode survival {name_b}")
        tag, _ = dragon(0.5, float(FLOOR), 0.5, 5, yaw=20.0)
        lock.run(9)
        put(b, 3.5, FLOOR, -8.0)
        mark = len(b.log)
        lock.run(60)
        lock.sync()
        say("B in its breath", *(f"health {struct.unpack('>f', bytes.fromhex(raw)[:4])[0]:g}" for n, raw in b.log[mark:] if n == "set_health"),
            *heard(b, mark, "damage_event"))
        clear()
        cmd("kill @e[type=area_effect_cloud]", f"gamemode creative {name_b}", f"effect give {name_b} minecraft:instant_health 1 10")
        lock.sync()
        lock.run(2)
        put(a, 8.5, FLOOR, 24.5)

    # ------------------------------------------------------------------ death
    if wanted("death"):
        hold("kDiamondSword")

        def dies(name: str, part: str, phase: int, health: int = 3, ticks: int = 201) -> None:
            beside(part)
            tag, eid = dragon(HX, HY, HZ, phase, f"Health:{health}f")
            if phase == 10:
                lock.run(2)
            lock.sync()
            mark = len(b.log)
            # (One that circles is hit before its first tick, by its own number: where it goes in it is drawn, and until then
            # its parts are where every entity is made - at (0, 0, 0).)
            b.attack(eid + 1 if phase == 10 else eid)
            lock.sync()
            now = state(tag)
            say(f"{name}: the blow", f"health {now['health']!r} phase {now['phase']:g} dying {now['death']:g}", *heard(b, mark, *ALL))
            if phase != 10:
                clear()
                return
            put(b, 24.5, FLOOR, 8.5)
            orbs, events, places = [], [], []
            for tick in range(1, ticks + 5):
                mark, seen = len(a.log), len(b.log)
                lock.run(1)
                lock.sync()
                now = state(tag)
                for n, raw in a.log[mark:]:
                    if n == "add_entity" and _type(raw) == ORB:
                        orbs.append(tick)
                events += [f"tick {tick}: {e}" for e in heard(b, seen, "level_event", "entity_event")]
                if tick % 20 == 0 or tick in (1, 2, 199):
                    places.append(f"tick {tick}: " + ("gone" if now is None else f"{now['pos']} dying {now['death']:g}"))
                if now is None:
                    places.append(f"gone with tick {tick}")
                    break
            say(f"{name}: its end", *places, *events, "orbs in the ticks " + ", ".join(str(t) for t in sorted(set(orbs))))
            clear()

        def _type(raw: str) -> int:
            r = mc.Reader(bytes.fromhex(raw))
            r.varint()
            r.take(16)
            return r.varint()

        dies("one that hovers", "head", 10)
        dies("one that circles", "body", 0, 2)
        # What its orbs are worth in all, of who dies with nobody near: summed as they lie.
        put(b, 24.5, FLOOR, 24.5)
        tag, _ = dragon(HX, FLOOR + 1.0, HZ, 10, "Health:0f,DragonDeathTime:149")
        lock.run(52)
        now = state(tag)
        worth = 0
        while orb := ask("@e[type=experience_orb,limit=1,sort=nearest]"):     # (one after another: a client is not told how many an orb is)
            worth += int(number(orb, "Value")) * int(number(orb, "Count"))
            it = "".join("%08x" % (int(n) & 0xFFFFFFFF) for n in re.search(r"UUID: \[I; (-?\d+), (-?\d+), (-?\d+), (-?\d+)\]", orb).groups())
            cmd(f"kill {it[:8]}-{it[8:12]}-{it[12:16]}-{it[16:20]}-{it[20:]}")
            lock.sync()
        say("one that a tag has dying", "gone" if now is None else f"dying {now['death']:g}", f"its orbs are worth {worth} in all")
        clear()
        # /kill: gone at once, with nothing left of it.
        put(b, 24.5, FLOOR, 8.5)
        tag, _ = dragon(HX, HY, HZ)
        lock.run(2)
        lock.sync()
        mark, seen = len(b.log), len(a.log)
        cmd(f"kill @e[tag={tag}]")
        lock.sync()
        lock.run(3)
        say("/kill", "gone" if state(tag) is None else "there", f"orbs {len(ids(seen, ORB))}", *heard(b, mark, *ALL))
        hold(None)
        clear()

    # ------------------------------------------------------------------ tag
    if wanted("tag"):
        put(b, 24.5, FLOOR, 8.5)
        for name, more in (("as it is summoned", None), ("a phase that is none", "DragonPhase:77"), ("a phase below nought", "DragonPhase:-1"),
                           ("a phase that is no number", 'DragonPhase:"3"'), ("a phase and a half", "DragonPhase:3.9d"),
                           ("what it has taken, how long it dies", "sitting_damage_received:12.5f,DragonDeathTime:7,Health:50f")):
            tag, _ = summon("ender_dragon", HX, HY, HZ, more or "")
            text = data(tag) or ""
            text = re.sub(r"UUID: \[I;[^\]]*\]", "UUID", text)
            keys = sorted(re.findall(r"\b([A-Za-z_]+): ", text))
            now = state(tag)
            say(name, "keys " + " ".join(keys), f"phase {now['phase']:g} dying {now['death']:g} taken {now['sat']!r} health {now['health']!r}")
            clear()
        # No effect takes, it does not think, and nothing it is told to ride does it ride.
        tag, _ = dragon(HX, HY, HZ, 10, "NoAI:1b,Motion:[0.5d,0.0d,0.0d]")
        cmd(f"effect give @e[tag={tag}] minecraft:levitation 10 1")
        lock.sync()
        lock.run(3)
        now = state(tag)
        say("one that does not think", f"{now['pos']} {now['vel']} {now['rot']}", f"effects: {'active_effects' in (data(tag) or '')}")
        clear()

    lock.close()
    with open(out_path, "w") as f:
        json.dump({"steps": steps, "flights": flights}, f, indent=1)
    a.c.close()
    b.c.close()
    print(f"wrote {out_path}")


def _same(x: str, y: str) -> bool:
    if x == y:
        return True
    if not (x.startswith("~") and y.startswith("~")):
        return False
    p, q = (re.findall(r"-?[0-9.]+", v) for v in (x, y))
    return len(p) == len(q) and all(abs(float(i) - float(j)) <= max(abs(float(i)), abs(float(j))) / 3 for i, j in zip(p, q))


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = (json.load(open(p)) for p in (path_ref, path_ours))
    theirs = {s["step"]: s["rows"] for s in ours["steps"]}
    differ = 0
    for s in ref["steps"]:
        mine = theirs.get(s["step"])
        if mine is not None and len(mine) == len(s["rows"]) and all(_same(x, y) for x, y in zip(s["rows"], mine)):
            continue
        differ += 1
        print(f"---- {s['step']}")
        if mine is None:
            print("  not recorded on ours")
            continue
        shown = 0
        for i in range(max(len(s["rows"]), len(mine))):
            x = s["rows"][i] if i < len(s["rows"]) else "-"
            y = mine[i] if i < len(mine) else "-"
            if not _same(x, y):
                print(f"  - {x}\n  + {y}")
                shown += 1
                if shown == 6:
                    print("  ...")
                    break
    print(f"{differ} steps differ of {len(ref['steps'])}")
    return 1 if differ or len(ref["steps"]) != len(ours["steps"]) else 0


def emit(path_ref: str, out_path: str) -> None:
    """The flights, little-endian: a u32 how many, then of each its name (a u8 and so many bytes), its phase (a u8), the wall in its
    way (a u8 whether there is one, six i32), a u32 how many states, each: Pos and Motion (six doubles), its yaw (a float)."""
    flights = json.load(open(path_ref))["flights"]
    out = struct.pack("<I", len(flights))
    for f in flights:
        name = f["name"].encode()
        out += struct.pack("<B", len(name)) + name + struct.pack("<BB6i", f["phase"], bool(f["wall"]), *(f["wall"] or [0] * 6))
        # (The tick that ended it is another phase's: the state it left is this one's all the same, but for how it was turned.)
        states = [s for s in f["states"] if s["phase"] == f["phase"] and not s["death"]]
        out += struct.pack("<I", len(states))
        for s in states:
            out += struct.pack("<6df", *s["pos"], *s["vel"], s["rot"][0])
    Path(out_path).write_bytes(out)
    print(f"{len(flights)} flights, {sum(len(f['states']) for f in flights)} states: {out_path}")


def main() -> int:
    what = sys.argv[1] if len(sys.argv) > 1 else ""
    if what == "record":
        only = next((set(x[7:].split(",")) for x in sys.argv if x.startswith("--only=")), frozenset())
        args = [x for x in sys.argv[2:] if not x.startswith("--")]
        record(int(args[0]), args[1], args[2], args[3], args[4], only)
        return 0
    if what == "diff":
        return diff(sys.argv[2], sys.argv[3])
    if what == "emit":
        emit(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else str(Path(__file__).resolve().parents[2] / "tests/unit/data/dragon_flights.bin"))
        return 0
    raise SystemExit(__doc__)


if __name__ == "__main__":
    raise SystemExit(main())
