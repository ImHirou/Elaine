# SPDX-License-Identifier: GPL-3.0-or-later
"""The sulfur cube (src/server/mobs/mob_sulfur_cube.cpp). -k sulfur_cube: all of it; or a part of it:
  sulfur_tags     its sizes, its age, its first hop, what it leaves, who sits on it
  sulfur_blocks   what each block makes of it, a hand with this and that, whom it burns, breath and frost
  sulfur_kicks    how each is hit, pushed and shot at, flies, falls and bounces
  sulfur_fluids   how each lies in water and in lava
  sulfur_damage   what hurts it: each kind of damage there is
  sulfur_fuse     what lights one, and what becomes of it
  sulfur_goals    how it goes to a block, and to who holds one
Where one hops is drawn; a ball does nothing that is."""
import math
import struct

import mcproto as mc

PARTS = {"sulfur_cube", "sulfur_tags", "sulfur_blocks", "sulfur_kicks", "sulfur_fluids", "sulfur_damage", "sulfur_fuse", "sulfur_goals"}
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]

SIZE = mc._constants("entities.hpp", "abstract_cube_mob")["kIdSize"]
FUSE = mc.SULFUR_CUBE_DATA["kMaxFuse"]
BABY = mc.AGEABLE_DATA["kBaby"]
BODY = mc.EQUIPMENT_SLOT["kBody"]
STANDS = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
# A block of each archetype.
BLOCKS = {"bouncy": "oak_planks", "explosive": "tnt", "fast_flat": "sponge", "fast_sliding": "packed_ice", "high_resistance": "soul_sand",
          "hot": "magma_block", "light": "white_wool", "regular": "dirt", "slow_bouncy": "stone", "slow_flat": "iron_block",
          "slow_sliding": "mycelium", "sticky": "honeycomb_block"}
MAKES = ("knockback_resistance", "explosion_knockback_resistance", "bounciness", "friction_modifier", "air_drag_modifier")
HEARD = {mc.SOUND[name]: name for name in mc.SOUND if "SulfurCube" in name or name == "kEntityTntPrimed"}


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    x, y, z = w((8, 0, 5))
    x, z = x + 0.5, z + 0.5
    here = (math.floor(x), y, math.floor(z))

    def begin(mode: str = "creative") -> None:
        # (One of size two that dies leaves two behind, who are taken as well; and nothing that burns down goes off meanwhile.)
        lock.console("gamerule tnt_explodes false")
        for _ in range(2):
            lock.console("kill @e[type=!player]")
            lock.run(21)
        p.away()
        p.clear_plot()
        lock.console("gamerule tnt_explodes true")
        lock.console("difficulty normal")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()
        a.absorb()
        b.absorb()

    def comes(off: float = 2.5, pitch: float = 10.0) -> None:
        """B so far north of it, who looks at it: within reach, and not so near that it is pushed (1.3)."""
        lock.console(f"tp {p.name_b} {x!r} {y} {z - off!r} 0.0 {pitch}")
        lock.sync()

    def goes_away() -> None:
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()

    def cube(more: str = "", up: float = 0.0, block: str | None = None) -> tuple:
        holds = f',equipment:{{body:{{id:"minecraft:{block}"}}}}' if block else ""
        return p.summon_even("sulfur_cube", x, y + up, z, more + holds)

    def answer(line: str) -> tuple:
        """What A is told of a command: the message, and its last argument if that is a number."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(line))
        for _ in range(5):      # (on a machine with much to do a vanilla server answers later than that: mob_probe.query)
            lock.sync()
            if said := [mc.Reader(bytes.fromhex(data)).nbt() for kind, data in a.log[mark:] if kind == "system_chat"]:
                break
        said = [m.get("extra", [m])[0] if isinstance(m, dict) and "translate" not in m else m for m in said]      # (a failure is wrapped)
        if len(said) != 1 or not isinstance(said[0], dict):
            return (str(said), None)
        last = (said[0].get("with") or [None])[-1]
        return said[0].get("translate"), float(last) if isinstance(last, (int, float)) else None

    def makes(tag: str) -> dict:
        return {name: answer(f"attribute @e[tag={tag},limit=1] minecraft:{name} get")[1] for name in MAKES}

    def is_(eid: int, tag: str) -> dict:
        a.absorb()
        has = a.data.get(eid, {})
        return {"shown": has.get(SIZE, 1), "young": bool(has.get(BABY, False)), "its fuse is shown as": has.get(FUSE, -1),
                **{path: p.of_tag(tag, path) for path in ("Size", "Age", "Health", "fuse", "pickup_timer", "from_bucket", "wasOnGround")},
                "max_health": p.of_tag(tag, 'attributes[{id:"minecraft:max_health"}].base'),
                "movement_speed": p.of_tag(tag, 'attributes[{id:"minecraft:movement_speed"}].base')}

    def cubes_since(known: int) -> list:
        """Those that were shown since - up here: one that `summon_even` threw out of the world leaves two behind, too, down there."""
        return [eid for eid in p.new_of("kSulfurCube", known) if a.mobs[eid][1][1] > y - 8]

    def heard(mark: int) -> list:
        a.absorb()
        return [(HEARD[s], source, volume, pitch if volume == 1.0 else None) for s, source, _, volume, pitch in a.heard[mark:] if s in HEARD]

    def goes(tag: str, ticks: int, by: int = 1) -> list:
        """Where it is and how fast, tick by tick, from where it was put."""
        rows = []
        for _ in range(ticks // by):
            lock.run(by)
            state = p.asked(tag)
            rows.append(state and (state["pos"][0] - x, state["pos"][1] - y, state["pos"][2] - z, *state["vel"], state["ground"]))
        return rows

    def sulfur_tags(out: list) -> None:
        # ---- what a tag says of its size, its age, its fuse
        for more in ("", ",Size:0", ",Size:1", ",Size:3", ",Size:200", ",Size:-7", ",Age:-24000", ",Size:1,Age:-24000", ",Size:0,Health:2f",
                     ",fuse:7", ",fuse:0", ",fuse:-5", ",fuse:2147483647", ",pickup_timer:9", ",pickup_timer:-9", ",from_bucket:1b", ',fuse:"4"'):
            begin()
            eid, tag = cube(",NoAI:1b" + more)
            facts = {"at once": is_(eid, tag)}
            lock.run(4)
            facts["after four ticks"] = is_(eid, tag)
            out.append((f"a tag of a sulfur cube{more}", facts))
        begin()
        known = len(a.added)
        for i in range(24):
            lock.console(f"summon minecraft:sulfur_cube {x - 7 + i % 8 * 2!r} {y} {z + i // 8 * 2!r}")
        lock.sync()
        a.absorb()
        out.append(("two dozen of them", {"sizes": sorted(a.data.get(eid, {}).get(SIZE, 1) for eid in cubes_since(known))}))

        # ---- how it grows up, tick by tick
        begin()
        eid, tag = cube(",NoAI:1b,Size:0,Age:-5,Health:1f")
        rows = []
        for _ in range(8):
            lock.run(1)
            facts = is_(eid, tag)
            rows.append((facts["Size"], facts["Age"], facts["Health"], facts["young"]))
        out.append(("one that grows up", {"Size, Age, Health, young": rows}))

        # ---- its first hop: nothing of it is drawn but the pitches it is heard with
        for size in (1, 2):
            begin()
            _, tag = cube(f",Size:{size - 1}{STANDS}")
            mark = len(a.heard)
            rows = goes(tag, 24)
            out.append((f"one of size {size} hops", {"way": [row and (row[1], row[4]) for row in rows], "heard": heard(mark)}))

        # ---- what it leaves: two young ones and its block; one of size one none
        for more, block in ((",Size:1", "stone"), (",Size:1", None), (",Size:0", "stone"), (",Size:3", None), (",Size:1,fuse:900", "stone")):
            begin()
            _, tag = cube(",NoAI:1b" + more, block=block)
            known = len(a.added)
            lock.console(f"kill @e[tag={tag}]")
            lock.run(19)
            a.absorb()
            early = len(cubes_since(known))
            lock.run(1)
            a.absorb()
            parts = cubes_since(known)
            spots = sorted(tuple(round(v - o, 5) for v, o in zip(a.mobs[eid][1], (x, y, z))) for eid in parts)
            out.append((f"one{more} with {block} dies", {
                "early": early, "where": spots, "sizes": [a.data.get(eid, {}).get(SIZE, 1) for eid in parts],
                "young": [bool(a.data.get(eid, {}).get(BABY, False)) for eid in parts], "Age": p.query("@e[type=sulfur_cube,limit=1]", "Age"),
                "holds": p.query("@e[type=sulfur_cube,limit=1]", "equipment.body.id")}))

        # ---- who sits on it, and who holds it
        for size in (1, 2):
            begin()
            cube(f",NoAI:1b,Size:{size - 1},Passengers:[{{id:\"minecraft:chicken\",NoAI:1b,Tags:[\"mp\",\"sits\"]}}]", block="stone")
            lock.run(1)
            state = p.asked("sits")
            out.append((f"a chicken on one of size {size}", {"height": state and state["pos"][1] - y}))
        for block in ("stone", None):
            begin()
            eid, tag = cube(",Size:1,NoAI:1b", block=block)
            comes()
            p.use_on(eid, "kLead")
            a.absorb()
            out.append((f"a lead for one with {block}", {"it is led": a.links.get(eid, 0) == b.entity_id}))

    def sulfur_blocks(out: list) -> None:
        # ---- what each block makes of it, and that it lies there; what one that is of none does
        for name, block in {**BLOCKS, "none": "diamond", "carved_pumpkin": "carved_pumpkin"}.items():
            begin()
            eid, tag = cube(",Size:1", block=block)
            # (Not before it has ticked: vanilla gives nobody what he wears ahead of that, where a tag's is on at once here.)
            lock.run(3)
            a.absorb()
            there = p.asked(tag)
            facts = {"after three ticks": makes(tag), "its goals": sorted(n for _, _, n in a.values.get((eid, GOALS)) or [])}
            lock.run(80)
            a.absorb()
            facts["it lies there"] = p.asked(tag) == there
            comes()
            p.use_on(eid, "kShears")
            facts["shorn"] = makes(tag)
            lock.run(1)
            a.absorb()
            facts |= {"a tick later": makes(tag), "its goals then": sorted(n for _, _, n in a.values.get((eid, GOALS)) or []),
                      "pickup_timer": p.of_tag(tag, "pickup_timer")}
            out.append((f"{name}: {block}", facts))

        # ---- one block for another, by a hand: at once, and a tick later; what it takes and what not
        begin()
        eid, tag = cube(",Size:1,NoAI:1b")
        comes()
        facts = {}
        for item in ("kStone", "kStone", "kWhiteWool", "kDiamond", "kCarvedPumpkin", "kTnt", "kShears"):
            known, mark = len(a.added), len(a.heard)
            p.use_on(eid, item)
            now = {"at once": makes(tag), "heard": heard(mark), "lies there": p.items_of(known), "drop_chances": p.of_tag(tag, "drop_chances"),
                   "over its feet": sorted(round(a.mobs[i][1][1] - y, 6) for i in p.new_of("kItem", known))}
            lock.run(1)
            facts[f"{len(facts)}: {item}"] = now | {"a tick later": makes(tag), "in it": p.of_tag(tag, "equipment.body.id")}
        out.append(("a hand with this and that", facts))

        # ---- whom a hot one burns: a cow and a cart that it lies in, and B beside it
        for other in ("cow", "zombie", "blaze", "armor_stand"):
            begin()
            _, tag = p.summon_even(other, x + 0.5, y, z, STANDS if other != "armor_stand" else "")
            cube(",Size:1", block="magma_block")
            lock.run(5)
            out.append((f"a {other} in a hot one", {"Health": p.of_tag(tag, "Health")}))
        # (Who plays ticks in a game that stands still, too: what a hit takes is told, and that another follows.)
        lock.console("gamerule minecraft:natural_health_regeneration false")
        begin("survival")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 9")
        lock.run(61)
        cube(",Size:1,NoAI:1b", block="magma_block")
        b.absorb()
        mark = len(b.healths)
        lock.console(f"tp {p.name_b} {x!r} {y} {z - 1.1!r} 0.0 0.0")
        lock.sync()
        lock.run(25)
        b.absorb()
        told = [20.0, *b.healths[mark:]]
        took = [was - now for was, now in zip(told, told[1:]) if now < was]
        out.append(("B beside a hot one", {"each hit takes": sorted(set(took)), "and another follows": len(took) > 1}))
        goes_away()
        lock.console("gamerule minecraft:natural_health_regeneration true")

        # ---- breath and frost
        for block in ("stone", None):
            begin()
            lock.console(f"fill {at((6, 0, 3))} {at((10, 3, 7))} minecraft:glass")
            lock.console(f"fill {at((7, 0, 4))} {at((9, 2, 6))} minecraft:water")
            _, tag = cube(",Size:1,NoAI:1b", block=block)
            lock.run(12)
            facts = {"Air": p.of_tag(tag, "Air")}
            begin()
            lock.console(f"setblock {here[0]} {here[1]} {here[2]} minecraft:powder_snow")
            _, tag = cube(",NoAI:1b", block=block)
            lock.run(12)
            out.append((f"one with {block} in water and in powder snow", {**facts, "TicksFrozen": p.of_tag(tag, "TicksFrozen")}))

    def sulfur_kicks(out: list) -> None:
        # ---- how each is kicked: what a blow gives it, and where that takes it - over the grass, up to a slab, against a wall
        for name, block in BLOCKS.items():
            low = (("kIronSword", 0.0, 27.0),) if name in ("slow_bouncy", "bouncy") else ()
            for weapon, yaw, pitch in ((None, 0.0, 0.0), ("kDiamondSword", 4.0, 21.0), *low):
                begin()
                lock.console(f"fill {at((0, 0, 10))} {at((15, 0, 10))} minecraft:stone_slab")
                lock.console(f"fill {at((0, 0, 14))} {at((15, 6, 14))} minecraft:stone")
                eid, tag = cube(",Size:1", block=block)
                lock.run(3)
                b.give(36, weapon) if weapon else b.give(36, None)
                b.select(0)
                lock.console(f"tp {p.name_b} {x!r} {y} {z - 3.0!r} {yaw} {pitch}")
                lock.sync()
                lock.run(16)        # (its arm rests)
                before, mark = p.asked(tag), len(a.heard)
                b.c.send("attack", mc.varint(eid))
                b.c.send("punch", b"")
                lock.sync()
                after = p.asked(tag)
                facts = {"given": before and after and tuple(n - o for n, o in zip(after["vel"], before["vel"])), "Health": p.of_tag(tag, "Health")}
                goes_away()
                facts["way"] = goes(tag, 60, 2)
                facts["heard"] = heard(mark)
                b.give(36, None)
                out.append((f"{name} is hit by {weapon or 'a fist'}, {yaw} aside and {pitch} down", facts))
        # ...from two blocks over it, and from as near as it is pushed (by nothing: B stands)
        for where, (dy, dz, pitch) in {"over it": (2, -2.0, 45.0), "beside it": (0, -1.2, 40.0)}.items():
            begin()
            eid, tag = cube(",Size:1", block="white_wool")
            if dy:
                lock.console(f"fill {here[0]} {y} {math.floor(z + dz)} {here[0]} {y + dy - 1} {math.floor(z + dz)} minecraft:stone")
            lock.console(f"tp {p.name_b} {x!r} {y + dy} {z + dz!r} 0.0 {pitch}")
            lock.sync()
            lock.run(16)
            before = p.asked(tag)
            b.c.send("attack", mc.varint(eid))
            b.c.send("punch", b"")
            lock.sync()
            after = p.asked(tag)
            given = before and after and tuple(n - o for n, o in zip(after["vel"], before["vel"]))
            out.append((f"a blow from {where}", {"given": given and tuple(round(v, 7) for v in given)}))

        # ---- who walks into it: how often B is counted while the game stands is nobody's to say, and each time gives the same
        for name, block in BLOCKS.items():
            begin()
            eid, tag = cube(",Size:1", block=block)
            lock.run(3)
            lock.console(f"tp {p.name_b} {x!r} {y} {z - 1.4!r} 0.0 0.0")
            lock.sync()
            b.c.send("client_tick_end", b"")
            b.c.send("client_tick_end", b"")
            lock.sync()
            before, mark = p.asked(tag), len(a.heard)
            b.c.send("move_player_pos", struct.pack(">dddB", x, float(y), z - 1.2, 1))
            lock.sync()
            b.c.send("client_tick_end", b"")
            b.c.send("client_tick_end", b"")
            lock.sync()
            after = p.asked(tag)
            given = before and after and tuple(n - o for n, o in zip(after["vel"], before["vel"]))
            # ("(known speed * 2.0) * 0.3f", of a step of a fifth of a block, by what it resists)
            once = max(0.0, 1.0 - makes(tag)["knockback_resistance"]) * 0.4 * 0.30000001192092896
            times = round(given[2] / once) if given else 0
            out.append((f"B walks into {name}", {
                "pushes it": times >= 1, "each time by": given and times and (given[0], round(given[1] / times, 7), round(given[2] / times, 7)),
                "heard": heard(mark)}))

        # ---- how each falls, bounces and comes to lie
        for name, block in BLOCKS.items():
            begin()
            _, tag = cube(",Size:1", up=6.0, block=block)
            mark = len(a.heard)
            out.append((f"{name} falls", {"way": [row and (row[1], row[4], row[6]) for row in goes(tag, 90, 1)], "heard": heard(mark)}))

    def sulfur_fluids(out: list) -> None:
        # ---- how each lies in water and in lava, three blocks deep, under the open sky
        for fluid in ("water", "lava"):
            for name, block in {**BLOCKS, "none": "diamond"}.items():
                begin()
                lock.console(f"fill {at((6, 0, 3))} {at((10, 4, 7))} minecraft:glass")
                lock.console(f"fill {at((7, 0, 4))} {at((9, 4, 6))} minecraft:air")
                lock.console(f"fill {at((7, 0, 4))} {at((9, 2, 6))} minecraft:{fluid}")
                tough = ',Health:500f,attributes:[{id:"minecraft:max_health",base:500d}]'
                _, tag = cube(",Size:1" + tough, up=1.0, block=block)
                rows = [row and (row[1], row[4]) for row in goes(tag, 80, 2)]
                out.append((f"{name} in {fluid}", {"height, speed": rows, "Air": p.of_tag(tag, "Air"), "Health": p.of_tag(tag, "Health")}))

    def sulfur_damage(out: list) -> None:
        # ---- what hurts it, with a block in it and with none: each kind of damage there is
        kinds = sorted(mc.DAMAGE_TYPE)
        px, _, pz = w((0, 0, 0))
        for block in ("stone", None):       # (all of them at once, two blocks apart: none has an AI)
            begin()
            holds = f',equipment:{{body:{{id:"minecraft:{block}"}}}}' if block else ""
            for i, _ in enumerate(kinds):
                lock.console(f"summon minecraft:sulfur_cube {px + 0.5 + i % 8 * 2!r} {y} {pz + 0.5 + i // 8 * 2!r} "
                             f'{{Tags:["mp","d{i}"],NoAI:1b,Size:1{holds}}}')
            lock.run(2)
            for i, kind in enumerate(kinds):
                before = p.asked(f"d{i}")
                said = answer(f"damage @e[tag=d{i},limit=1] 3 {kind}")[0]
                after = p.asked(f"d{i}")
                # (From nowhere it is thrown any way: how far says the root.)
                given = before and after and (round(math.hypot(after["vel"][0] - before["vel"][0], after["vel"][2] - before["vel"][2]), 9),
                                              after["vel"][1] - before["vel"][1])
                out.append((f"{kind} on one with {block}", {"said": said, "Health": p.of_tag(f"d{i}", "Health"), "given": given}))
        # ...and an arrow and a snowball, which are somebody's: nobody's here
        for shot, more in (("arrow", ""), ("snowball", ""), ("arrow", ",Fire:200s"), ("small_fireball", "")):
            for block in ("tnt", "stone"):
                begin()
                eid, tag = cube(",Size:1", block=block)
                lock.run(3)
                lock.console(f'summon minecraft:{shot} {x!r} {y + 0.5!r} {z - 1.6!r} {{Tags:["mp"],Motion:[0.0d,0.0d,1.5d]{more}}}')
                lock.sync()
                lock.run(2)
                state = p.asked(tag)
                facts = is_(eid, tag)
                out.append((f"a {shot}{more} at one with {block}", {
                    "vel": state and tuple(round(v, 6) for v in state["vel"]), "Health": facts["Health"], "fuse": facts["fuse"],
                    "shown": facts["its fuse is shown as"]}))

    def sulfur_fuse(out: list) -> None:
        # ---- what lights one: whether, how long its fuse is, and when it is over
        def burns_down(name: str, light, short: bool = False, more: str = "", first: str = "tnt") -> None:
            begin()
            eid, tag = cube(",Size:1,NoAI:1b" + more, block=first)
            comes()
            lock.run(3)
            mark = len(a.heard)
            light(eid, tag)
            facts = {"at once": is_(eid, tag), "heard": heard(mark)}
            lock.run(1)
            facts["a tick later"] = is_(eid, tag)
            if short:       # (a draw in thirty: 15 .. 44)
                for state in ("at once", "a tick later"):
                    left = facts[state]
                    for key in ("fuse", "its fuse is shown as"):
                        left[key] = left[key] is not None and 14 <= int(left[key]) <= 44
            goes_away()
            ticks = 1
            while ticks < 130 and p.of_tag(tag, "fuse") is not None:
                lock.run(1)
                ticks += 1
            a.absorb()
            facts |= {"it is over after": ticks if not short else 15 <= ticks <= 45, "the ground is gone": a.block(here[0], y - 1, here[2]) == 0}
            known = len(a.added)
            lock.run(25)
            a.absorb()
            facts["it leaves"] = [p.items_of(known), len(cubes_since(known))]
            out.append((f"lit by {name}", facts))

        def by_hand(item: str):
            return lambda eid, tag: p.use_on(eid, item)

        def by_command(line: str):
            return lambda eid, tag: (lock.console(line % tag), lock.sync(), a.absorb())

        burns_down("flint and steel", by_hand("kFlintAndSteel"))
        burns_down("a fire charge", by_hand("kFireCharge"))
        burns_down("fire", by_command("damage @e[tag=%s,limit=1] 1 minecraft:in_fire"))
        burns_down("an explosion", by_command("damage @e[tag=%s,limit=1] 1 minecraft:explosion"), short=True)
        burns_down("a firework", by_command("damage @e[tag=%s,limit=1] 1 minecraft:fireworks"), short=True)
        burns_down("a creeper's", by_command("damage @e[tag=%s,limit=1] 1 minecraft:player_explosion"), short=True)
        burns_down("lightning", by_command("damage @e[tag=%s,limit=1] 1 minecraft:lightning_bolt"))
        for block, where in (("redstone_block", (0, 0, -1)), ("redstone_block", (0, 1, 0)), ("stone_pressure_plate", (0, 0, 0)),
                             ("lever[face=floor,powered=true]", (0, 0, 0)), ("observer[powered=true,facing=south]", (0, 0, 0))):
            spot = " ".join(str(h + d) for h, d in zip(here, where))
            burns_down(f"{block} at {where}", lambda eid, tag, spot=spot, block=block: (
                lock.console(f"setblock {spot} minecraft:{block}"), lock.sync(), a.absorb()))
        flint = 'Items:[{Slot:0b,id:"minecraft:flint_and_steel",count:1}]'
        burns_down("a dispenser", lambda eid, tag: (
            lock.console(f"setblock {here[0]} {here[1]} {here[2] - 1} minecraft:dispenser[facing=south]{{{flint}}}"),
            lock.console(f"setblock {here[0] - 1} {here[1]} {here[2] - 1} minecraft:redstone_block"), lock.run(5), a.absorb()))
        # ...a tag, whatever is in it: what is lit burns down, and goes off if that can
        burns_down("a tag", lambda eid, tag: None, more=",fuse:9")
        burns_down("a tag, with stone in it", lambda eid, tag: None, more=",fuse:9", first="stone")
        # ...and the rules: without tnt_explodes it is lit by nobody, and one that is lit is just gone; without mob_griefing it breaks nothing
        begin()
        eid, tag = cube(",Size:1,NoAI:1b", block="tnt")
        comes()
        lock.run(3)
        lock.console("gamerule tnt_explodes false")
        p.use_on(eid, "kFlintAndSteel")
        facts = {"a hand": is_(eid, tag)["fuse"]}
        lock.console(f"setblock {here[0]} {here[1]} {here[2] - 1} minecraft:redstone_block")
        lock.run(2)
        facts["a signal"] = is_(eid, tag)["fuse"]
        out.append(("lit by nobody", facts))
        for rule in ("tnt_explodes", "mob_griefing"):
            begin()
            eid, tag = cube(",Size:1,NoAI:1b,fuse:4", block="tnt")
            lock.console(f"gamerule {rule} false")
            lock.run(5)
            a.absorb()
            out.append((f"it is over without {rule}", {"there": p.of_tag(tag, "fuse"), "the ground is gone": a.block(here[0], y - 1, here[2]) == 0}))
            lock.console(f"gamerule {rule} true")

        # ---- one that is lit: what a hand does to it, a blow, a stab, another block of a dispenser's
        begin()
        eid, tag = cube(",Size:1,NoAI:1b,fuse:400", block="stone")
        comes()
        lock.run(3)
        facts = {}
        for item in ("kShears", "kDirt", "kBucket", "kFlintAndSteel", "kNameTag", "kLead"):
            p.use_on(eid, item)
            facts[item] = (p.of_tag(tag, "equipment.body.id"), p.of_tag(tag, "Health"), p.of_tag(tag, "leash") is not None)
        b.give(36, "kIronSpear")
        b.select(0)
        comes(3.0, 21.0)
        for name, more in (("lit", None), ("not lit", ",Size:1,NoAI:1b,Invulnerable:1b")):
            if more:
                lock.console(f"tp @e[tag={tag}] {x!r} {y} {z + 8.0!r}")
                _, tag = cube(more, block="stone")
            lock.run(30)
            before, mark = p.asked(tag), len(b.sounds)
            b.c.send("player_action", mc.varint(8) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))      # STAB
            lock.sync()
            b.absorb()
            after = p.asked(tag)
            facts[f"a stab at one {name}"] = {"hits": mc.SOUND["kItemSpearHit"] in b.sounds[mark:],
                                             "given": before and after and tuple(round(n - o, 6) for n, o in zip(after["vel"], before["vel"]))}
        b.give(36, None)
        out.append(("one that is lit, and a hand", facts))

    def sulfur_goals(out: list) -> None:
        # ---- a block that lies about: whether it is after it, and that it comes to have it; and who holds one
        for name, more, item, count in (("a grown one", ",Size:1", "stone", 3), ("a young one", ",Size:0,Age:-24000", "stone", 3),
                                        ("a grown one", ",Size:1", "diamond", 1), ("one with a block", ",Size:1", "stone", 3),
                                        ("one that has just been shorn", ",Size:1,pickup_timer:200", "stone", 3)):
            begin()
            lock.console(f'summon minecraft:item {x!r} {y} {z + 5.0!r} {{Tags:["mp","lies"],Item:{{id:"minecraft:{item}",count:{count}}},'
                         "PickupDelay:0s}")
            eid, tag = cube(more, block="dirt" if name == "one with a block" else None)
            lock.run(6)
            a.absorb()
            after = "SulfurCubeSearchForItemsGoal" in p.running(eid)
            for _ in range(60):
                lock.run(10)
                if p.of_tag(tag, "equipment.body.id") == f'"minecraft:{item}"':
                    break
            a.absorb()
            out.append((f"{name} and {count} of {item}", {
                "is after it": after, "has it": p.of_tag(tag, "equipment.body.id"), "left": p.of_tag("lies", "Item.count"),
                "drop_chances": p.of_tag(tag, "drop_chances"), "stays": p.of_tag(tag, "PersistenceRequired")}))
        for name, more, item in (("a grown one", ",Size:1", "kStone"), ("a grown one", ",Size:1", "kSlimeBall"),
                                 ("a young one", ",Size:0,Age:-24000", "kSlimeBall"), ("a young one", ",Size:0,Age:-24000", "kStone")):
            begin()
            b.give(36, item)
            b.select(0)
            eid, tag = cube(more)
            lock.console(f"tp {p.name_b} {x!r} {y} {z + 6.0!r}")
            lock.sync()
            lock.run(8)
            a.absorb()
            after = "SulfurCubeTemptGoal" in p.running(eid)
            near = 9.0
            for _ in range(60 if after else 0):
                lock.run(10)
                if state := p.asked(tag):
                    near = min(near, math.hypot(state["pos"][0] - x, state["pos"][2] - z - 6.0))
            b.give(36, None)
            out.append((f"{name} and B with {item}", {"is after B": after, "comes": near < 1.6}))
        # ...and food: a young one is so much older by a slime ball
        begin()
        eid, tag = cube(",NoAI:1b,Size:0,Age:-24000")
        comes()
        facts = {}
        for item in ("kSlimeBall", "kStone", "kBucket", "kGoldenDandelion", "kSlimeBall"):
            p.use_on(eid, item)
            facts[f"{len(facts)}: {item}"] = [p.of_tag(tag, path) for path in ("Age", "ForcedAge", "AgeLocked", "equipment")]
        out.append(("a young one and a hand", facts))

    found: dict = {}
    for part in (sulfur_tags, sulfur_blocks, sulfur_kicks, sulfur_fluids, sulfur_damage, sulfur_fuse, sulfur_goals):
        if not p.only & PARTS or p.only & {"sulfur_cube", part.__name__}:
            part(found.setdefault(part.__name__, []))
    begin()
    return found
