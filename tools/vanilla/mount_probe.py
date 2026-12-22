#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A pig, a strider and a camel: ridden, and a strider by itself. Record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py mount_probe                  # both servers, both recordings, the diff
    tools/vanilla/compare.py mount_probe -k lava          # only that part: lava, jockeys, pig, stick, strider, camel, dash, husk
    mount_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    mount_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode), A an operator who asks, B who rides. The game stands still
(pace.py) but for the ticks a step asks for. What carries a player is no frozen entity (TickRateManager.isEntityFrozen): it has a
tick with every loop of the server, and how many loops a step takes is nobody's to say. So of what is ridden is asked what comes
of a step once it has come to rest, and nothing is counted; what is counted is of what nobody rides.

  lava      a strider with no speed of its own, and so none of its mind's: let fall onto lava, thrown along it, off it onto stone,
            let go deep in it, in lava that flows, under a roof of lava - where it is and how fast, tick by tick, as `/data get
            entity` shows it (the shortest decimals that name the doubles: the state bit for bit), what it is hurt by, whether it
            shivers and how fast it could go. (Its way over lava by itself: mob_probe.py -k walk -k paths -k strider.)
  jockeys   four hundred and eighty striders as /summon makes them: how many have a zombified piglin on them, how many a young
            one, and what one of each has on, holds and is saved with.
  pig       clicks on a pig: bare, saddled, by who sneaks, by who holds a carrot; who is told that B sits on it and where that puts
            B; how it turns and where it is as B's client says, step by step; where B gets off - in the open, between walls, in a pit
            -, and what is left of it on a pig that dies.
  stick     a carrot on a stick: whether the pig runs, and for how long at the least and the most; what the stick wears, in
            survival and in creative; used again while it runs; one at its end, with a name and enchantments; the wrong stick.
  strider   a strider that carries B over lava, onto land and back, and what is told of its shivering; its food in a hand.
  camel     A and B on one camel: who sits in front, who steers, who is told what; a saddle by a hand that would else get on; one
            that lies, with B on it who looks about and presses forward.
  dash      START_RIDING_JUMP by who steers and by who does not, with no saddle, with a power of nought, of one that lies: what is
            told and heard; and how long until it is ready again, counted once nobody sits on it.
  steered   what the client of who steers is told while it rides, step by step for sixty: of a pig, a strider on lava, a camel, a horse;
            most of all what would set its mount back or brake it.
  husk      a camel husk: a hand, its food, a cactus, its dash, that it is kept.

A row that begins with "~" is of what is drawn, or of loops: two numbers in it are the same within a third.
"""
from __future__ import annotations

import json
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
from dragon_probe import _NUM, _plain, diff  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from swing_probe import Hands, _sound_names  # noqa: E402

FLOOR = -60
LOGGED = {"system_chat", "add_entity", "remove_entities", "entity_event", "damage_event", "sound", "set_entity_data", "set_passengers",
          "swing_animation", "move_vehicle", "disconnect", "set_entity_motion", "teleport_entity", "entity_position_sync", "rotate_head",
          "move_entity_pos", "move_entity_pos_rot", "move_entity_rot", "update_attributes", "player_position", "set_health"}
# What sets back, or brakes, what a client moves by itself: of its own mount it passes over what says where that is (move_entity_*,
# entity_position_sync: ClientPacketListener asks isLocalInstanceAuthoritative), and takes each of these.
SETS_BACK = {"set_entity_motion", "teleport_entity", "move_vehicle", "player_position", "set_passengers"}
SADDLED = 'equipment:{saddle:{id:"minecraft:saddle",count:1}}'
STILL = 'attributes:[{id:"minecraft:movement_speed",base:0d}]'
FORWARD, SNEAK = 1, 0x20
# What is told of them, by class: (accessor, what it is called here).
SHOWN = {"kPig": {mc.PIG_DATA["kBoostTime"]: "boost"}, "kStrider": {mc.STRIDER_DATA["kBoostTime"]: "boost", mc.STRIDER_DATA["kSuffocating"]: "shivers"},
         "kCamel": {mc.CAMEL_DATA["kDash"]: "dash"}, "kCamelHusk": {mc.CAMEL_DATA["kDash"]: "dash"}}


class Bot(Hands):
    logged = LOGGED


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    lock = Lockstep(console_of(console))
    steps: list[dict] = []
    section = ["setup"]
    a, b = Bot(port, name_a), Bot(port, name_b)
    a.begin(lock)
    b.begin(lock)
    made = [0]
    SOUNDS, DAMAGE = _sound_names(), mc.load_registry("damage_type")
    names = {a.entity_id: "A", b.entity_id: "B"}        # who is who, by number
    kinds: dict[int, str] = {}

    def wanted(part: str) -> bool:
        section[0] = part
        return not only or part in only

    def say(name: str, *rows) -> None:
        steps.append({"step": f"{section[0]}: {name}", "rows": [str(r) for r in rows]})
        print(f"{section[0]}: {name}: {len(rows)} rows")

    def cmd(*lines: str) -> None:
        for line in lines:
            lock.console(line)

    # ---- what an operator is told
    uuids: dict[str, tuple[str, str]] = {}          # tag -> its UUID as a tag has it, as a command does
    ours = zlib.crc32((name_a + name_b).encode()) & 0x7FFFFFFF

    def ask(whom: str, path: str = "") -> str | None:
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get entity {uuids[whom][1] if whom in uuids else whom}" + (f" {path}" if path else "")))
        lock.sync()
        for kind, raw in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(raw)).nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                    return _plain(said["with"][-1])
        return None

    def speed(whom: str) -> str:
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"attribute {uuids[whom][1]} minecraft:movement_speed get"))
        lock.sync()
        for kind, raw in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(raw)).nbt()
                if isinstance(said, dict) and said.get("translate", "").startswith("commands.attribute."):
                    return _plain(said["with"][-1]) if isinstance(said["with"][-1], (str, dict)) else repr(said["with"][-1])
        return "nothing"

    def number(text: str, key: str, n: int = 1):
        m = re.search(r"\b" + key + r": " + (r"\[" + ", ".join([_NUM] * n) + r"\]" if n > 1 else _NUM), text)
        return None if not m else [float(g) + 0.0 for g in m.groups()] if n > 1 else float(m.group(1)) + 0.0

    def state(whom: str) -> str:
        """Where it is, how fast, whether on the ground, how far it has fallen, its health."""
        text = ask(whom)
        if text is None:
            return "gone"
        return (f"at {number(text, 'Pos', 3)} moving {number(text, 'Motion', 3)} ground {number(text, 'OnGround')} "
                f"fallen {number(text, 'fall_distance')} health {number(text, 'Health')}")

    def place(whom: str) -> str:
        text = ask(whom)
        return "gone" if text is None else f"at {number(text, 'Pos', 3)} turned {number(text, 'Rotation', 2)}"

    def feet(whom: str = name_b) -> str:
        return f"at {number(ask(whom) or '', 'Pos', 3)}"

    def hand(whom: str = name_b) -> str:
        """What is in its hand; the number of a stack that says no more is left out."""
        return re.sub(r"\s+", " ", ask(whom, "SelectedItem") or "nothing")

    # ---- what is there
    ids: dict[str, int] = {}        # tag -> its number

    def mount(what: str, x: float, y: float, z: float, more: str = "", kept: bool = True) -> str:
        """Something that is ridden: its name here. `kept`: PersistenceRequired."""
        made[0] += 1
        tag = f"mt{made[0]}"
        mark = len(a.log)
        uuids[tag] = f"[I;{ours},{made[0]},1,{made[0]}]", f"{ours:08x}-{made[0] >> 16:04x}-{made[0] & 0xFFFF:04x}-0000-0001{made[0]:08x}"
        cmd(f'summon minecraft:{what} {x!r} {y!r} {z!r} {{Tags:["mt","{tag}"],UUID:{uuids[tag][0]},PersistenceRequired:{int(kept)}b{"," + more if more else ""}}}')
        lock.sync()
        kind = "k" + "".join(w.capitalize() for w in what.split("_"))
        for eid, etype in shown(mark):
            if etype == mc.ENTITY_TYPE[kind]:
                names[eid], kinds[eid], ids[tag] = what, kind, eid
        if tag not in ids:
            raise SystemExit(f"{section[0]}: nobody was shown the {what} that was summoned")
        return tag

    by_id: dict[int, str] = {}      # number -> UUID, as a command names it

    def shown(since: int) -> list[tuple[int, int]]:
        out = []
        for name, raw in a.log[since:]:
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(raw))
                eid, who = r.varint(), r.take(16).hex()
                by_id[eid] = "-".join(who[i:j] for i, j in ((0, 8), (8, 12), (12, 16), (16, 20), (20, 32)))
                out.append((eid, r.varint()))
        return out

    def told(bot, since: int, sounds: bool = True) -> list[str]:
        """Who sits on whom, what is shown of what is ridden, whose arm swings, what is heard and what is refused, in order."""
        out = []
        for name, raw in bot.log[since:]:
            r = mc.Reader(bytes.fromhex(raw))
            if name == "set_passengers":
                on = r.varint()
                out.append(f"on {names.get(on, '?')}: {[names.get(r.varint(), '?') for _ in range(r.varint())]}")
            elif name == "set_entity_data":
                eid = r.varint()
                for accessor, (_, value) in mc.read_entity_data(r).items():
                    if accessor in SHOWN.get(kinds.get(eid, ""), {}):
                        what = SHOWN[kinds[eid]][accessor]
                        out.append(f"{names[eid]} {what} " + (str(value) if what != "boost" else f"{140 <= value <= 980}"))
            elif name == "swing_animation":
                out.append(f"{names.get(r.varint(), '?')} swings hand {r.varint()}")
            elif name == "entity_event":
                eid = r.i32()
                out.append(f"{names.get(eid, '?')} event {r.take(1)[0]}")
            elif name == "damage_event":
                out.append(f"{names.get(r.varint(), '?')} hurt by {DAMAGE[r.varint()]}")
            elif name == "move_vehicle":
                out.append(f"put back to {[r.f64() for _ in range(3)]}")
            elif name == "sound" and sounds:
                holder = r.varint()
                sound = SOUNDS[holder - 1] if holder else r.str()
                source, at = r.varint(), [r.i32() / 8 for _ in range(3)]
                if ".ambient" not in sound and ".step" not in sound:
                    out.append(f"sound {sound} source {source} at {at} volume {r.f32():.2f}")
        return out

    # The plot: sixteen blocks square, its corner at (8, -60, 8).
    def clear(floor: str = "stone") -> None:
        cmd("kill @e[tag=mt]", "kill @e[type=item]", "kill @e[type=experience_orb]", "kill @e[type=zombified_piglin]", "kill @e[type=strider]")
        cmd("fill 6 -63 6 26 -62 26 minecraft:dirt", f"fill 6 -61 6 26 -61 26 minecraft:{floor}", "fill 6 -60 6 26 -52 26 minecraft:air")
        lock.sync()
        lock.run(21)        # (what dies lies for twenty)
        cmd("kill @e[type=item]")
        lock.run(1)

    def put(bot, x: float, y: float, z: float, yaw: float = 0.0, pitch: float = 0.0) -> None:
        cmd(f"tp {bot.name} {x!r} {y!r} {z!r} {yaw} {pitch}")
        lock.sync()
        lock.chunks(bot)
        lock.sync()

    def rest(loops: int = 6) -> None:
        for _ in range(loops):
            lock.mark()

    def click(bot, tag: str, crouched: bool = False, hand_: int = 0) -> None:
        bot.c.send("interact", mc.interact(ids[tag], hand_, crouched))
        lock.sync()
        rest()

    def look(bot, yaw: float, pitch: float) -> None:
        bot.rot = (yaw, pitch)
        bot.c.send("move_player_rot", struct.pack(">ffB", yaw, pitch, 1))
        lock.sync()
        rest()

    def drive(bot, x: float, y: float, z: float, ground: bool = True) -> None:
        """What the client of who steers says of what it sits on."""
        bot.c.send("move_vehicle", struct.pack(">dddffB", x, y, z, *bot.rot, ground))
        lock.sync()

    def press(bot, keys: int) -> None:
        bot.c.send("player_input", bytes([keys]))
        lock.sync()
        rest()

    def off(bot) -> None:
        press(bot, SNEAK)
        press(bot, 0)

    def dash(bot, power: int) -> None:
        bot.c.send("player_command", mc.varint(bot.entity_id) + mc.varint(3) + mc.varint(power))

    cmd("gamerule minecraft:spawn_mobs false", "gamerule minecraft:natural_health_regeneration false", "difficulty normal", "time set 18000",
        "gamerule minecraft:advance_weather false", "weather clear", f"op {name_a}", f"gamemode creative {name_a}", f"gamemode creative {name_b}")
    put(a, 14.5, FLOOR, 3.5)
    put(b, 16.5, FLOOR, 3.5)
    lock.run(120)       # (a camel that has stood for a while, or lain, in a game that is younger than that)

    # ------------------------------------------------------------------ lava
    def falls(name: str, x: float, y: float, z: float, more: str, ticks: int, *build: str) -> None:
        clear()
        cmd(*(f"fill {line}" for line in build))
        lock.sync()
        mark = len(a.log)
        tag = mount("strider", x, y, z, STILL + ("," + more if more else ""))
        rows = [state(tag)]
        for _ in range(ticks):
            lock.run(1)
            rows.append(state(tag))
        say(name, *(f"tick {i}: {row}" for i, row in enumerate(rows)), *told(a, mark, sounds=False))

    if wanted("lava"):
        POOL = "10 -62 10 22 -61 22 minecraft:lava"
        falls("onto lava, from three blocks up", 16.5, -57.0, 16.5, "", 30, POOL)
        falls("onto lava, from ten: whether that hurts", 16.5, -50.0, 16.5, "", 40, POOL)
        falls("onto lava, from ten and a half", 16.5, -49.5, 16.5, "", 40, POOL)
        falls("thrown along it", 12.5, -60.5, 16.5, "Motion:[0.6d,0d,0.2d]", 40, POOL)
        falls("thrown up from it", 12.5, -60.5, 16.5, "Motion:[0.1d,0.5d,0d]", 40, POOL)
        falls("thrown off it, against its rim and over", 20.5, -60.5, 16.5, "Motion:[0.9d,0.45d,0d]", 40, POOL)
        falls("deep in it", 16.5, -62.0, 16.5, "", 120, POOL)
        falls("deep in it, and thrown down", 16.5, -60.7, 16.5, "Motion:[0d,-0.8d,0d]", 120, POOL)
        falls("in lava with lava over it", 16.5, -60.0, 16.5, "", 80, "14 -61 14 18 -57 18 minecraft:stone", "15 -60 15 17 -58 17 minecraft:lava")
        falls("in lava that flows", 16.5, -60.0, 16.5, "", 60, "14 -61 14 18 -59 18 minecraft:stone", "15 -60 15 17 -59 17 minecraft:lava[level=3]")
        falls("on stone: it shivers", 16.5, -60.0, 16.5, "", 5)
        # With a speed of its own: what that is, on stone and in lava.
        for name, more in (("without a mind", "NoAI:1b"), ("with one", "")):
            clear()
            tag = mount("strider", 16.5, -60.0, 16.5, more)
            rows = [f"as it is made {speed(tag)}"]
            for tick in range(1, 3):
                lock.run(1)
                rows.append(f"tick {tick}: {speed(tag)}")
            say(f"how fast it could go, {name}", *rows)

    # ------------------------------------------------------------------ jockeys
    if wanted("jockeys"):
        clear()
        carried: dict[str, set] = {"zombified_piglin": set(), "strider": set()}
        facts: dict[str, list] = {}
        striders = 0
        for _ in range(12):
            cmd("gamerule minecraft:spawn_mobs true")       # (ServerLevel.isSpawningMonsters: else no piglin is made)
            mark = len(a.log)
            for i in range(40):
                cmd(f"summon strider {9.5 + i % 8} -60 {9.5 + i // 8}")
            lock.sync()
            rest(3)
            types = dict(shown(mark))
            striders += 40
            for name, raw in a.log[mark:]:
                if name != "set_passengers":
                    continue
                r = mc.Reader(bytes.fromhex(raw))
                on = r.varint()
                who = [r.varint() for _ in range(r.varint())]
                for kind in carried:
                    if who and types.get(who[0]) == mc.ENTITY_TYPE["k" + "".join(w.capitalize() for w in kind.split("_"))]:
                        carried[kind].add(by_id[on])
                        if kind not in facts and types.get(on) == mc.ENTITY_TYPE["kStrider"]:
                            pair, sits = by_id[on], by_id[who[0]]
                            text = ask(sits) or ""
                            facts[kind] = [f"{key}: {ask(pair, key)}" for key in ("equipment", "drop_chances", "Age")] + [
                                f"its rider's {key}: {ask(sits, key)}" for key in ("equipment", "Age", "Passengers")] + [
                                f"its rider is young or not: {'IsBaby' in text}"]
            cmd("gamerule minecraft:spawn_mobs false", "kill @e[type=strider]", "kill @e[type=zombified_piglin]")
            lock.sync()
            lock.run(21)
        say("of so many", f"striders {striders}", *(f"~ with a {kind} on it {len(those)}" for kind, those in carried.items()))
        for kind, rows in facts.items():
            say(f"one with a {kind}", *rows)

    # ------------------------------------------------------------------ pig
    def open_ground(floor: str = "stone") -> None:
        clear(floor)
        put(b, 14.5, FLOOR, 16.5, -90.0, 0.0)
        b.give(36, None)
        b.select(0)
        lock.sync()

    if wanted("pig"):
        for name, more, holds, crouched in (("bare", "", None, False), ("saddled", SADDLED, None, False), ("saddled, B sneaks", SADDLED, None, True),
                                            ("saddled, B holds a carrot", SADDLED, "kCarrot", False), ("saddled, B holds a stick", SADDLED, "kStick", False),
                                            ("saddled and young", SADDLED + ",Age:-24000", None, False)):
            open_ground()
            tag = mount("pig", 16.5, -60.0, 16.5, "NoAI:1b,Rotation:[30f,0f]" + ("," + more if more else ""))
            b.give(36, holds)
            lock.sync()
            seen, own = len(a.log), len(b.log)
            click(b, tag, crouched)
            say(f"a click: {name}", *told(a, seen), "to B:", *told(b, own), "B " + feet(), place(tag))
            off(b)
        # Steered, step by step.
        open_ground()
        tag = mount("pig", 16.5, -60.0, 16.5, SADDLED)
        b.give(36, "kCarrotOnAStick")
        lock.sync()
        click(b, tag)
        rows = []
        for yaw, pitch in ((90.0, 40.0), (-135.5, -60.0), (359.0, 90.0), (0.0, 0.0)):
            look(b, yaw, pitch)
            rows.append(f"B looks to {yaw} {pitch}: {place(tag)}")
        seen = len(b.log)
        x = 16.5
        for i in range(10):
            x += 0.05 * i
            drive(b, x, -60.0, 16.5 + 0.03 * i)
            rows.append(f"step {i}: {state(tag)} B {feet()}")
        rest(20)
        say("steered", *rows, f"and stays: {state(tag)}", *told(b, seen))
        # Into a wall, up a step, off an edge; and further than anybody goes in a tick.
        cmd("fill 20 -60 14 20 -59 20 minecraft:stone")
        lock.sync()
        rows = []
        for what, at in (("into a wall", (20.5, -60.0, 16.8)), ("back", (18.5, -60.0, 16.8)), ("up", (18.5, -59.5, 16.8)), ("a hundred blocks off", (118.5, -60.0, 16.8))):
            mark = len(b.log)
            drive(b, *at)
            rest()
            rows.append(f"{what}: {state(tag)} {told(b, mark)}")
        off(b)
        say("where it cannot go", *rows)
        # Off again.
        for name, build in (("in the open", ()), ("between walls", ("15 -60 15 17 -58 17 minecraft:glass", "16 -60 16 16 -58 16 minecraft:air")),
                            ("a wall behind it", ("14 -60 14 15 -57 18 minecraft:stone",)),
                            ("in a pit", ("15 -61 15 17 -61 17 minecraft:air", "15 -62 15 17 -62 17 minecraft:air")),
                            ("beside lava", ("17 -61 14 19 -61 18 minecraft:lava",)),
                            ("on a slab under a roof", ("12 -60 12 20 -60 20 minecraft:stone_slab", "12 -58 12 20 -58 20 minecraft:stone"))):
            for yaw in (0.0, 90.0, 200.0):
                open_ground()
                tag = mount("pig", 16.5, -60.0, 16.5, f"NoAI:1b,Rotation:[{yaw}f,0f],{SADDLED}")
                click(b, tag)
                cmd(*(f"fill {line}" for line in build))
                lock.sync()
                mark = len(b.log)
                off(b)
                say(f"off, {name}, the pig turned to {yaw:g}", "B " + feet(), *told(b, mark, sounds=False))
        open_ground()
        tag = mount("pig", 16.5, -60.0, 16.5, SADDLED)
        click(b, tag)
        mark = len(a.log)
        cmd(f"kill {uuids[tag][1]}")
        lock.sync()
        rest(60)
        say("it dies under B", *told(a, mark), "B " + feet())

    # ------------------------------------------------------------------ stick
    def stick(name: str, kind: str, item: str, mode: str = "survival", again: bool = False) -> None:
        clear()
        put(b, 14.5, FLOOR, 16.5, -90.0, 0.0)
        b.select(0)
        cmd(f"clear {name_b}", f"gamemode {mode} {name_b}", f"give {name_b} {item}")
        lock.sync()
        tag = mount(kind, 16.5, -60.0, 16.5, SADDLED)
        click(b, tag)
        seen, own = len(a.log), len(b.log)
        b.use()
        lock.sync()
        rest()
        rows = [*told(a, seen, sounds=False), "to B:", *told(b, own), hand()]
        if again:
            seen = len(a.log)
            b.use()
            lock.sync()
            rest()
            rows += ["again:", *told(a, seen, sounds=False), hand()]
        say(name, *rows)
        off(b)
        cmd(f"clear {name_b}", f"gamemode creative {name_b}")
        lock.sync()

    if wanted("stick"):
        stick("a carrot, a pig", "pig", "carrot_on_a_stick", again=True)
        stick("a carrot, a pig, creative", "pig", "carrot_on_a_stick", mode="creative")
        stick("a fungus, a strider", "strider", "warped_fungus_on_a_stick", again=True)
        stick("a carrot, a strider", "strider", "carrot_on_a_stick")
        stick("a fungus, a pig", "pig", "warped_fungus_on_a_stick")
        stick("a carrot with six uses left", "pig", "carrot_on_a_stick[damage=19]")
        stick("...with seven, and a name", "pig", 'carrot_on_a_stick[damage=18,custom_name="Rosie",enchantments={"minecraft:mending":1}]')
        stick("one that does not wear", "pig", "carrot_on_a_stick[unbreakable={}]")
        # (How long it runs is drawn: 140 to 980 ticks.)
        clear()
        put(b, 14.5, FLOOR, 16.5, -90.0, 0.0)
        b.give(36, "kCarrotOnAStick")
        b.select(0)
        lock.sync()
        ticks = []
        for _ in range(24):
            tag = mount("pig", 16.5, -60.0, 16.5, SADDLED)
            click(b, tag)
            mark = len(a.log)
            b.use()
            lock.sync()
            for name, raw in a.log[mark:]:
                if name == "set_entity_data":
                    r = mc.Reader(bytes.fromhex(raw))
                    if r.varint() == ids[tag]:
                        ticks += [value for accessor, (_, value) in mc.read_entity_data(r).items() if accessor == mc.PIG_DATA["kBoostTime"]]
            off(b)
            cmd("tp @e[tag=mt] 200 -300 200")
            lock.sync()
        say("how long it is to run", f"{len(ticks)} of 24", f"all of them from 140 to 980: {all(140 <= t <= 980 for t in ticks)}",
            f"~ on the average {sum(ticks) / max(len(ticks), 1):.0f}")

    # ------------------------------------------------------------------ strider
    if wanted("strider"):
        clear()
        cmd("fill 14 -62 12 22 -61 20 minecraft:lava")
        put(b, 12.5, FLOOR, 16.5, -90.0, 0.0)
        b.give(36, "kWarpedFungusOnAStick")
        b.select(0)
        lock.sync()
        tag = mount("strider", 12.9, -60.0, 14.5, SADDLED)
        seen = len(a.log)
        click(b, tag)
        rows = [place(tag), "B " + feet(), *told(a, seen)]
        x, y = 12.9, -60.0
        for i in range(22):
            x += 0.25
            y = -60.5 if 14.2 < x < 22.8 else -60.0
            seen = len(a.log)
            drive(b, x, y, 14.5)
            rows.append(f"step {i}: {state(tag)} {told(a, seen, sounds=False)}")
        rest(20)
        rows.append(f"and stays: {state(tag)}")
        seen = len(a.log)
        b.use()
        lock.sync()
        rows += told(a, seen, sounds=False)
        off(b)
        say("over lava", *rows, "off it: B " + feet())
        for name, holds in (("a warped fungus", "kWarpedFungus"), ("nothing", None)):
            clear()
            put(b, 14.5, FLOOR, 16.5, -90.0, 0.0)
            b.give(36, holds)
            b.select(0)
            lock.sync()
            tag = mount("strider", 16.5, -60.0, 16.5, f"NoAI:1b,{SADDLED}")
            seen = len(a.log)
            click(b, tag)
            say(f"a hand with {name}", *told(a, seen), f"InLove {ask(tag, 'InLove')}")
            off(b)
        # (Its eyes in lava: nobody gets on.)
        clear()
        cmd("fill 15 -60 15 17 -58 17 minecraft:lava", "fill 14 -60 14 14 -57 18 minecraft:glass")
        put(b, 13.0, FLOOR, 16.5, -90.0, 0.0)
        b.give(36, None)
        tag = mount("strider", 16.0, -60.0, 16.5, f"NoAI:1b,{SADDLED}")
        lock.run(1)
        seen = len(a.log)
        click(b, tag)
        say("under lava", *told(a, seen))
        off(b)

    # ------------------------------------------------------------------ camel
    def now() -> int:
        """The game's tick."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str("time query gametime"))
        lock.sync()
        for kind, raw in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(raw)).nbt()
                if isinstance(said, dict) and said.get("translate", "").startswith("commands.time.query"):
                    return int(_plain(said["with"][-1]) if isinstance(said["with"][-1], (str, dict)) else said["with"][-1])
        raise SystemExit("no answer to /time query")

    def beside(*bots) -> None:
        for i, bot in enumerate(bots):
            put(bot, 14.0, FLOOR, 15.5 + i, -90.0, 0.0)
            bot.give(36, None)
            bot.select(0)
        lock.sync()

    def camel(more: str = "", lies: int | None = None, kind: str = "camel", kept: bool = True) -> str:
        """One that has stood for sixty ticks, or has lain for so many."""
        last = now() - 60 if lies is None else lies - now()
        return mount(kind, 16.5, -60.0, 16.5, f"LastPoseTick:{last}L,OnGround:1b,Rotation:[0f,0f]" + ("," + more if more else ""), kept)

    if wanted("camel"):
        clear()
        beside(a, b)
        tag = camel(SADDLED)
        for bot, name in ((b, "B"), (a, "A")):
            mark = len(b.log)
            click(bot, tag)
            say(f"{name} gets on", *told(b, mark), "A " + feet(name_a), "B " + feet(), place(tag))
        rows = []
        for bot, name, yaw in ((b, "B", 90.0), (a, "A", -120.0)):
            look(bot, yaw, 30.0)
            rows.append(f"{name} looks to {yaw}: {place(tag)}")
        for bot, name in ((a, "A"), (b, "B")):
            drive(bot, 17.0, -60.0, 16.5)
            rest()
            rows.append(f"{name} drives: {place(tag)}")
        mark = len(b.log)
        off(b)
        rows += [*told(b, mark), "B " + feet(), "A " + feet(name_a)]
        look(a, 45.0, 0.0)
        rows.append(f"A looks to 45: {place(tag)}")
        off(a)
        say("two of them", *rows)
        for name, more, holds in (("a saddle in the hand", "", "kSaddle"), ("a saddle, and it has one", SADDLED, "kSaddle"), ("young, a saddle", "Age:-24000", "kSaddle"),
                                  ("young, nothing", "Age:-24000", None), ("no saddle on it", "", None)):
            clear()
            beside(b)
            put(a, 14.5, FLOOR, 3.5)
            tag = camel("NoAI:1b" + ("," + more if more else ""))
            b.give(36, holds)
            lock.sync()
            mark = len(a.log)
            click(b, tag)
            look(b, 60.0, 20.0)
            say(f"a hand: {name}", *told(a, mark), place(tag), f"it wears {ask(tag, 'equipment')} {ask(tag, 'drop_chances')}", hand())
            off(b)
        # One that lies. (Whether it gets up as B presses forward: Camel.tickRidden asks "controller.zza > 0".)
        clear()
        beside(b)
        tag = camel(SADDLED, lies=60)
        before = ask(tag, "LastPoseTick")
        click(b, tag)
        look(b, 120.0, 40.0)
        rows = [f"B looks to 120: {place(tag)}", "B " + feet()]
        press(b, FORWARD)
        rest(120)
        rows.append(f"forward: its clock has changed: {ask(tag, 'LastPoseTick') != before}")
        press(b, 0)
        off(b)
        say("one that lies", *rows, "B " + feet())

    # ------------------------------------------------------------------ dash
    def dashes(name: str, power: int = 50, more: str = SADDLED, lies: int | None = None, kind: str = "camel") -> None:
        clear()
        beside(b)
        tag = camel(more, lies, kind)
        click(b, tag)
        mark = len(a.log)
        dash(b, power)
        lock.sync()
        rest(60)            # (it is over, and ready again, well before that)
        # (With no saddle nobody steers it, and where it strolls to is drawn.)
        say(name, *told(a, mark), *([place(tag)] if SADDLED in more else []))
        off(b)

    if wanted("dash"):
        dashes("by who steers")
        dashes("with a power of nought", power=0)
        dashes("...of one", power=1)
        dashes("of a hundred and more", power=250)
        dashes("without a saddle", more="")
        dashes("of one that lies", lies=60)
        # By who sits behind.
        clear()
        beside(a, b)
        tag = camel(SADDLED)
        click(a, tag)
        click(b, tag)
        mark = len(a.log)
        dash(b, 50)
        lock.sync()
        rest(20)
        say("by who sits behind", *told(a, mark))
        off(b)
        off(a)
        put(a, 14.5, FLOOR, 3.5)
        # Counted: B is off it in the packet behind the one that has it dash, and it stands still from then on.
        clear()
        beside(b)
        tag = camel(SADDLED + ",NoAI:1b")
        click(b, tag)
        mark = len(a.log)
        b.c.send_together(("player_command", mc.varint(b.entity_id) + mc.varint(3) + mc.varint(50)), ("player_input", bytes([SNEAK])))
        lock.sync()
        ends = ready = None
        for tick in range(1, 80):
            lock.run(1)
            now_told = told(a, mark)
            if ends is None and "camel dash False" in now_told:
                ends = tick
            if ready is None and any("dash_ready" in row for row in now_told):
                ready = tick
                break
        press(b, 0)
        say("counted", f"~ it ends after {ends} ticks" if ends and ends > 3 else "it ends at once", f"~ and is ready after {ready}")

    # ------------------------------------------------------------------ steered
    if wanted("steered"):
        for what, holds, y, more in (("pig", "kCarrotOnAStick", -60.0, ""), ("strider", "kWarpedFungusOnAStick", -60.5, ""),
                                     ("camel", None, -60.0, f"LastPoseTick:{now() - 60}L"), ("horse", None, -60.0, "Tame:1b")):
            clear()
            if what == "strider":
                cmd("fill 10 -62 10 24 -61 22 minecraft:lava")
            put(b, 9.5, FLOOR, 14.5, -90.0, 0.0)
            b.give(36, holds)
            b.select(0)
            lock.sync()
            tag = mount(what, 12.5, y, 14.5, f"{SADDLED},OnGround:1b" + ("," + more if more else ""))
            own = ids[tag]
            mark = len(b.log)
            click(b, tag)
            mounted = [name for name, raw in b.log[mark:] if name in SETS_BACK and (name in ("move_vehicle", "player_position")
                       or mc.Reader(bytes.fromhex(raw)).varint() in (own, b.entity_id))]
            mark = len(b.log)
            for i in range(60):
                b.rot = (-90.0 + i / 2.0, 5.0)
                b.c.send("move_player_rot", struct.pack(">ffB", *b.rot, 0))
                b.c.send("move_vehicle", struct.pack(">dddffB", 12.5 + 0.11 * i, y, 14.5 + 0.03 * i, b.rot[0], 2.5, True))
                b.tick_end()
                lock.mark()
            rest(6)
            told_of, back = {}, []
            for name, raw in b.log[mark:]:
                r = mc.Reader(bytes.fromhex(raw))
                if name in ("move_vehicle", "player_position"):
                    back.append(f"{name} {raw}")
                    continue
                if name in ("system_chat", "sound", "disconnect", "set_health", "damage_event", "entity_event", "remove_entities", "add_entity"):
                    continue
                if r.varint() not in (own, b.entity_id):
                    continue
                told_of[name] = told_of.get(name, 0) + 1
                if name in SETS_BACK:
                    back.append(f"{name} {raw}")
            # (Which of the moves say how it is turned as well goes by where a loop falls between two updates: they are one here.)
            kinds_told = sorted({"moves" if name.startswith("move_entity") else name for name in told_of})
            say(f"a {what}", f"as B gets on: {mounted}", f"then: {kinds_told}", f"what sets it back: {back}", state(tag))
            print("  counts", told_of)
            off(b)

    # ------------------------------------------------------------------ husk
    if wanted("husk"):
        for name, holds, more in (("nothing in the hand", None, SADDLED), ("a rabbit's foot, whole", "kRabbitFoot", SADDLED),
                                  ("a rabbit's foot, hurt", "kRabbitFoot", SADDLED + ",Health:10f"),
                                  ("a cactus", "kCactus", SADDLED), ("a saddle", "kSaddle", "")):
            clear()
            beside(b)
            tag = camel("NoAI:1b" + ("," + more if more else ""), kind="camel_husk", kept=False)
            b.give(36, holds)
            lock.sync()
            mark = len(a.log)
            click(b, tag)
            say(f"a hand: {name}", *told(a, mark), f"kept {ask(tag, 'PersistenceRequired')} health {ask(tag, 'Health')} it wears {ask(tag, 'equipment')}")
            off(b)
        dashes("its dash", kind="camel_husk")

    clear("grass_block")
    lock.close()
    Path(out_path).write_text(json.dumps({"steps": steps}, indent=1))
    print(f"{len(steps)} steps -> {out_path}")


def main() -> int:
    what = sys.argv[1] if len(sys.argv) > 1 else ""
    if what == "record":
        only = next((set(x[7:].split(",")) for x in sys.argv if x.startswith("--only=")), frozenset())
        args = [x for x in sys.argv[2:] if not x.startswith("--")]
        record(int(args[0]), args[1], args[2], args[3], args[4], only)
        return 0
    if what == "diff":
        return diff(sys.argv[2], sys.argv[3])
    raise SystemExit(__doc__)


if __name__ == "__main__":
    raise SystemExit(main())
