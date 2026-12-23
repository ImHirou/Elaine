# SPDX-License-Identifier: GPL-3.0-or-later
"""The cat and the ocelot (src/server/mobs/mob_felines.cpp): how each is won with a fish, what a hand does to one, on what one sits and lies
down, that a chest under it stays shut, whom each hunts and how it goes there, what one does beside whoever sleeps."""
import math
import struct

import mcproto as mc

# How one is won, what a hand does to it, a chest under one, whom each of the two hunts; on what a cat sits and lies (the long one); what it
# does beside who sleeps; how an ocelot goes and what scares it.
PARTS = {"cats", "cats_at_home", "cats_asleep", "ocelots"}

STILL = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
TAMABLE, OCELOT = mc._constants("entities.hpp", "tamable_animal"), mc._constants("entities.hpp", "ocelot")
SITS = 1
GIFTS = ("kRabbitHide", "kRabbitFoot", "kChicken", "kFeather", "kRottenFlesh", "kString", "kPhantomMembrane")
# What stands three blocks from a cat of his: a block, and what is behind it if it is a bed; and how far over the cat's floor (a cat lies
# down on no bed that is on its own: verticalSearchStart).
SEATS = (("chest", 0), ("trapped_chest", 0), ("ender_chest", 0), ("furnace[lit=true]", 0), ("furnace[lit=false]", 0), ("smoker[lit=true]", 0),
         ("red_bed", 0), ("straw_bed", 0), ("stone", 0), ("red_bed", 1), ("red_bed", 2), ("straw_bed", 2))
PREY = ("rabbit", "turtle", "turtle,Age:-24000", "chicken", "cod", "cow")


def record(p) -> dict:
    lock, a, b, w, at, of_tag = p.lock, p.a, p.b, p.w, p.at, p.of_tag
    x, y, z = w((6, 0, 8))
    HIS = ",OnGround:1b,Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    HIS_STILL = HIS + STILL.replace(",OnGround:1b", "")
    parts = {part: [] for part in sorted(PARTS) if part in p.only or not p.only & PARTS}
    out: list = []

    def begin(stands: tuple = (4, 0, 8)) -> None:
        """The plot, empty, by night; B on it, who has everything and holds nothing."""
        p.away()
        lock.console("kill @e[type=cat]")       # (down there: @e finds no dead, and one that sat on a chest would sit on it for a second more)
        p.clear_plot()
        lock.console(f"fill {at((-1, -1, -1))} {at((14, -1, 14))} minecraft:stone")
        lock.console("time set 18000")
        lock.console("difficulty normal")
        lock.console(f"gamemode creative {p.name_b}")
        bx, by, bz = w(stands)
        lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r} 0 0")
        b.give(36, None)
        b.select(0)
        lock.sync()
        lock.run(2)
        a.absorb()
        b.absorb()
        del a.sounds[:], a.events[:]

    def made(mob: str, more: str, dx: float = 0.0, dz: float = 0.0) -> tuple:
        """...and no other of its kind: one of his that is thrown into the void lives there for a hundred ticks, and in the first of them is
        back beside him (FollowOwnerGoal) - and on his bed, where only one lies (spaceIsOccupied)."""
        eid, tag = p.summon_even(mob, x + 0.5 + dx, float(y), z + 0.5 + dz, more)
        lock.console(f"kill @e[type={mob},tag=!{tag}]")
        lock.sync()
        a.absorb()
        return eid, tag

    def shows(eid: int, accessor: int, otherwise=0):
        return a.data.get(eid, {}).get(accessor, otherwise)

    def events(eid: int) -> list:
        got = [event for who, event in a.events if who == eid]
        del a.events[:]
        return got

    def click(cell: tuple, face: int = 1) -> None:
        b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w(cell)) + mc.varint(face) + struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" +
                 mc.varint(1))
        lock.sync()
        a.absorb()
        b.absorb()

    def signal(cell: tuple) -> str | None:
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get block {at(cell)} OutputSignal"))
        lock.sync()
        for kind, data in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.data.block.query":
                    return "".join(str(x.get("text", "") if isinstance(x, dict) else x) for x in [said["with"][-1], *said["with"][-1].get("extra", [])])
        return None

    if "cats" in parts:
        # ---- a fish, until it is his: every one of them hearts or smoke
        state = lambda tag: {key: of_tag(tag, key) for key in ("Sitting", "Health", "CollarColor", "InLove", "PersistenceRequired")}      # noqa: E731
        begin()
        eid, tag = made("cat", STILL)
        p.asked(tag)        # (the first question of all may be answered behind the next)
        facts, seen = {"wild": {**state(tag), "Owner": of_tag(tag, "Owner")}}, set()
        for _ in range(60):
            p.use_on(eid, "kCod")
            seen |= set(events(eid))
            if 7 in seen:
                break
        facts.update({"answers are of": sorted(seen | {6}), "his": {**state(tag), "is his": of_tag(tag, "Owner") is not None}})
        out.append(("a stray and fish", facts))

        # ---- his hand on it, thing by thing: what it is then
        for name, more, items in (("a whole one", "", ("kCod", None, None, "kStick", "kSalmon", "kBlueDye", "kBlueDye", "kRedDye", "kCookedCod")),
                                  ("one that is hurt", ",Health:3f", ("kCod", "kSalmon", "kTropicalFish", "kCod", "kCod", "kCod", "kCod")),
                                  ("a kitten", ",Age:-24000", ("kBlueDye", None, "kCod", "kGoldenDandelion"))):
            for whose in ("his", "nobody's he knows"):
                begin()
                eid, tag = made("cat", (HIS_STILL if whose == "his" else HIS_STILL.replace("Owner:[I;", "Owner:[I;9,9,9,9],Was:[I;")) + more)
                lock.run(1)
                a.absorb()
                del a.events[:], a.heard[:]
                rows = {}
                for i, item in enumerate(items):
                    p.use_on(eid, item)
                    rows[f"{i}: {item}"] = [state(tag), of_tag(tag, "Age"), events(eid), [h[3:] for h in a.heard if h[0] == mc.SOUND["kEntityCatEat"]]]
                    del a.heard[:]
                out.append((f"{name}, {whose}", rows))

        # ---- a comparator that a chest with a cat on it is put before: it looks when something beside it changes
        for name, more in (("a stray that stands", ",NoAI:1b"), ("his that sits", HIS + ",NoAI:1b,Sitting:1b"), ("his that stands", HIS + ",NoAI:1b")):
            begin()
            lock.console(f"setblock {at((9, 0, 9))} minecraft:comparator[facing=north]")
            lx, ly, lz = w((9, 0, 8))
            p.summon_even("cat", lx + 0.5, ly + 0.875, lz + 0.5, more)
            lock.console(f'setblock {at((9, 0, 8))} minecraft:chest[facing=west]{{Items:[{{Slot:0b,id:"minecraft:stone",count:64}}]}}')
            lock.run(4)
            out.append((f"a chest under {name}", {"signal": signal((9, 0, 9))}))

        # ---- whom each hunts, of its own
        for mob, name, more in (("cat", "a stray", STILL), ("cat", "his", HIS_STILL), ("ocelot", "an ocelot", STILL)):
            for who in PREY:
                begin((0, 0, 0))
                eid, tag = made(mob, more)
                kind, _, its = who.partition(",")
                lock.console(f'summon minecraft:{kind} {x + 4.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,OnGround:1b,PersistenceRequired:1b,Silent:1b'
                             f'{"," + its if its else ""}}}')
                lock.sync()
                ran = False
                for _ in range(150):
                    lock.run(2)
                    a.absorb()
                    if ran := "OcelotAttackGoal" in p.running(eid):
                        break
                out.append((f"{name} and a {who}", {"hunts": ran}))
        parts["cats"], out = out, []

    if "cats_at_home" in parts:
        # ---- on what it sits down, and lies; whether it is seen there within ten seconds
        for seat, up in SEATS:
            for whose, more in (("his", HIS), ("a stray", STILL)):
                begin((0, 0, 8))
                if "bed" in seat:
                    for step in range(up):      # (stairs to it: a block, then two)
                        lock.console(f"fill {at((9 - up + step, 0, 8))} {at((9 - up + step, step, 8))} minecraft:stone")
                    lock.console(f"setblock {at((9, up, 8))} minecraft:{seat}[facing=east]")
                    lock.console(f"setblock {at((10, up, 8))} minecraft:{seat}[facing=east,part=head]")
                else:
                    lock.console(f"setblock {at((9, 0, 8))} minecraft:{seat}")
                eid, tag = made("cat", more)
                sat = lay = False
                for _ in range(300):
                    lock.run(1)
                    a.absorb()
                    sat = sat or bool(shows(eid, TAMABLE["kFlags"]) & SITS)
                    lay = lay or bool(shows(eid, mc.CAT_DATA["kIsLying"]))
                    if sat or lay:
                        break
                out.append((f"{whose} by a {seat}{f', {up} up' if up else ''}", {"sits": sat, "lies": lay, "told to": of_tag(tag, "Sitting")}))
        parts["cats_at_home"], out = out, []

    if "cats_asleep" in parts:
        # ---- beside whoever sleeps
        lock.console("gamerule minecraft:players_sleeping_percentage 101")
        lay = eased = False
        brought = None
        for _ in range(12):
            begin()
            lock.console(f"setblock {at((5, 0, 9))} minecraft:red_bed[facing=south]")
            lock.console(f"setblock {at((5, 0, 10))} minecraft:red_bed[facing=south,part=head]")
            lock.sync()
            click((5, 0, 9))
            eid, tag = made("cat", HIS, 2.0, 1.0)
            for _ in range(100):
                lock.run(1)
                a.absorb()
                lay, eased = lay or bool(shows(eid, mc.CAT_DATA["kIsLying"])), eased or bool(shows(eid, mc.CAT_DATA["kRelaxStateOne"]))
            known = len(a.added)
            lock.console("time set 100")
            lock.run(6)
            a.absorb()
            if found := p.items_of(known):
                brought = found
                break
        out.append(("his, while he sleeps", {"at ease": eased, "lies": lay, "brings one of its gifts": brought is not None and len(brought) == 1 and
                                             brought[0] in GIFTS}))
        lock.console("gamerule minecraft:players_sleeping_percentage 100")
        lock.console("time set 18000")
        lock.sync()
        parts["cats_asleep"], out = out, []

    if "ocelots" in parts:
        # ---- how it goes there: by how far it is off, what is seen of it. (Whether it leaps the last blocks is drawn: it is let try again.)
        far_off, near_by = set(), set()
        for _ in range(8):
            begin((0, 0, 0))
            lx, ly, lz = w((13, 0, 8))
            lock.console(f'summon minecraft:chicken {lx + 0.5!r} {ly} {lz + 0.5!r} {{Tags:["mp"],NoAI:1b,OnGround:1b,PersistenceRequired:1b,Silent:1b}}')
            eid, tag = p.summon_even("ocelot", w((1, 0, 8))[0] + 0.5, float(y), z + 0.5, ",OnGround:1b")
            for _ in range(200):
                lock.run(1)
                a.absorb()
                if "OcelotAttackGoal" in p.running(eid):
                    break
            for _ in range(300):
                lock.run(1)
                a.absorb()
                pos = p.asked(tag)["pos"]
                far = math.hypot(pos[0] - lx - 0.5, pos[2] - lz - 0.5)
                sprints = bool(shows(eid, mc.DATA["kSharedFlags"]) & 0x08)
                if far < 3.0:
                    break
                if far > 4.5:
                    far_off.add((shows(eid, mc.DATA["kPose"]) == mc.POSE["kCrouching"], sprints))
                elif far < 3.7:
                    near_by.add(sprints)
            if True in near_by:
                break
        out.append(("an ocelot that goes for a chicken", {"further than four blocks off, crouches, sprints": sorted(far_off),
                                                          "nearer, sprints": True in near_by}))

        # ---- an ocelot and a fish: who turns scares it; from three blocks off it is only a fish
        begin()
        b.give(36, "kCod")
        b.select(0)
        lock.sync()
        eid, tag = made("ocelot", STILL)
        rows = []
        for yaw, ticks in ((0, 20), (4, 6), (40, 6), (4, 90), (4, 30)):
            b.c.send("move_player_rot", struct.pack(">ffB", yaw, 0, 1))
            lock.sync()
            lock.run(ticks)
            a.absorb()
            rows.append([yaw, ticks, "OcelotTemptGoal" in p.running(eid)])
        out.append(("an ocelot that is held a fish", {"turned to, for, comes": rows}))
        for name, dx in (("near", 0.0), ("three blocks off", 1.1)):
            begin()
            eid, tag = made("ocelot", STILL, dx)
            seen = set()
            for _ in range(60):
                b.give(36, "kCod")
                b.select(0)
                lock.sync()
                lock.run(4)         # (it is tempted: what use_on gives and takes is seen by no tick)
                b.c.send("interact", mc.interact(eid))
                lock.sync()
                a.absorb()
                seen |= set(events(eid))
                if seen & {41, 18}:
                    break
            out.append((f"an ocelot fed from {name}", {"answers are of": sorted(seen | {40} if 41 in seen else seen), "trusts": of_tag(tag, "Trusting")}))
        parts["ocelots"], out = out, []
    return parts
