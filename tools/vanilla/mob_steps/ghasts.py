# SPDX-License-Identifier: GPL-3.0-or-later
"""A ghast and a happy ghast, step by step: when one is heard, opens its mouth and shoots, at whom, and what its own fireball does to it;
what a hand, a rider, a player that stands on it, leads, clouds and its age make of the other. Nothing pushes them (FLYING_SPEED nought)
where a step does not say so: where they drift to is drawn."""
import struct

import mcproto as mc

PARTS = {"ghast", "happyghast"}

HANGS = ',attributes:[{id:"minecraft:flying_speed",base:0d}]'
NO_SPEED = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
HARNESS = ',equipment:{body:{id:"minecraft:red_harness",count:1}}'
GHAST, HAPPY = mc._constants("entities.hpp", "ghast"), mc._constants("entities.hpp", "happy_ghast")
BABY, HEALTH = mc.AGEABLE_DATA["kBaby"], mc.DATA["kHealth"]
WARNS, SHOOTS = 1015, 1016
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
BODY = mc.EQUIPMENT_SLOT["kBody"]


def record(p) -> dict:
    a, b, lock, w, at = p.a, p.b, p.lock, p.w, p.at
    wanted = lambda part: part in p.only or not p.only & PARTS      # noqa: E731
    owner_b = ",LeftOwner:1b,Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def stands(place: tuple, turned: str = "-90 0") -> None:
        x, y, z = w(place)
        lock.console(f"tp {p.name_b} {x + 0.5!r} {y!r} {z + 0.5!r} {turned}")
        lock.sync()

    def begin(place: tuple | None = None, mode: str = "survival") -> None:
        """A plot with nothing on it, and B whole and with nothing in its hands: at `place`, or beside the plot."""
        p.away()
        p.clear_plot()
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"clear {p.name_b}")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 9 true")
        if place is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            stands(place)
        lock.sync()
        step(2)
        for told_of in (a.sounds, a.heard, a.events, a.level_events, a.sat):
            del told_of[:]

    def made(kind: str, place: tuple, more: str = "") -> tuple:
        """One with its feet in the middle of a cell: its id, and a tag of its own."""
        p.summoned[0] += 1
        tag = f"mw{p.summoned[0]}"
        x, y, z = w(place)
        known = len(a.added)
        lock.console(f'summon minecraft:{kind} {x + 0.5!r} {y!r} {z + 0.5!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
        lock.sync()
        a.absorb()
        (eid,) = p.new_of("k" + "".join(word.capitalize() for word in kind.split("_")), known)
        return eid, tag

    def shown(eid: int, what: int) -> bool:
        return a.data.get(eid, {}).get(what, False)

    def wait(what, ticks: int) -> int | None:
        for tick in range(1, ticks + 1):
            step()
            if what():
                return tick
        return None

    def heard(*names: str) -> list:
        """Of these sounds those that were heard since it was last asked: (its name, source, volume, pitch)."""
        ids = {mc.SOUND_IDS[name]: name for name in names}
        got = [(ids[sound], source, volume, pitch) for sound, source, _, volume, pitch in a.heard if sound in ids]
        del a.heard[:]
        return got

    def feet(tag: str) -> list:
        return [round(float(v.strip().rstrip("d")), 6) for v in (p.of_tag(tag, "Pos") or "[]").strip("[]").split(",") if v]

    def beside(tag: str) -> list:
        """Where it is, from the corner of the plot on: the plots of two servers need not be the same one."""
        return [round(v - o, 6) for v, o in zip(feet(tag), w((0, 0, 0)))]

    def ghast_part() -> list:
        out = []
        lock.console("difficulty normal")
        begin()
        eid, tag = made("ghast", (12, 3, 8), HANGS)
        step()
        out.append(("as it is made", {"ExplosionPower": p.of_tag(tag, "ExplosionPower"), "charging": shown(eid, GHAST["kIsCharging"]),
                                      "is": beside(tag)}))
        # ---- a shot, by the tick, from the one it is heard in on
        begin((1, 0, 8))
        eid, tag = made("ghast", (12, 3, 8), HANGS + ",Rotation:[90f,0f],ExplosionPower:0b")
        out.append(("it is after B", {"heard": wait(lambda: any(e[0] == WARNS for e in a.level_events), 600) is not None}))
        line, mouth, known = [], shown(eid, GHAST["kIsCharging"]), len(a.added)
        del a.level_events[:]
        first = hit = None
        for tick in range(1, 72):
            step()
            # (As it comes: a player heals with every loop of the server, in a game that stands too, and those are not counted here.)
            if hit is None and b.health is not None and b.health < 20.0:
                hit = 20.0 - b.health
            line += [(tick, kind) for kind, _, _ in a.level_events]
            del a.level_events[:]
            if shown(eid, GHAST["kIsCharging"]) != mouth:
                mouth = not mouth
                line.append((tick, "its mouth is " + ("open" if mouth else "shut")))
            for ball in p.new_of("kFireball", known):
                known = len(a.added)
                line.append((tick, "a fireball"))
                if first is None:
                    first = ([round(v - o, 3) for v, o in zip(a.mobs[ball][1], w((0, 0, 0)))], [round(v, 3) for v in a.motion[ball]])
        out.append(("...and shoots", {"tick by tick": line, "the first": first, "B is hit for": hit}))
        # ---- behind a wall it loses of the shot what it had, a tick a tick
        begin((1, 0, 8))
        made("ghast", (12, 3, 8), HANGS + ",Rotation:[90f,0f],ExplosionPower:0b")
        came = wait(lambda: any(e[0] == WARNS for e in a.level_events), 600) is not None
        wall = f"fill {at((6, 0, 5))} {at((6, 8, 11))}"
        for what, ticks in (("stone", 4), ("air", 0)):
            lock.console(f"{wall} {what}")
            lock.sync()
            step(ticks)
        del a.level_events[:]
        line = []
        for tick in range(1, 20):
            step()
            line += [(tick, kind) for kind, _, _ in a.level_events]
            del a.level_events[:]
        out.append(("four ticks behind a wall", {"heard before": came, "tick by tick": line}))
        # ---- how much higher B may be, or lower
        for name, high in (("five blocks over B", 5), ("four", 4), ("four under B", 0)):
            begin((1, 4 if high == 0 else 0, 8))
            if high == 0:
                lock.console(f"setblock {at((1, 3, 8))} stone")
                stands((1, 4, 8))
            made("ghast", (12, high, 8), HANGS + ",ExplosionPower:0b")
            out.append((f"a ghast {name}", {"is after B": wait(lambda: any(e[0] == WARNS for e in a.level_events), 150 if high == 5 else 600) is not None}))
        # ---- a fireball at it
        for name, more, sent in (("nobody's", "", ""), ("B's", "", owner_b), ("B's, and nothing hurts it", ",Invulnerable:1b", owner_b)):
            begin()
            eid, tag = made("ghast", (11, 2, 8), HANGS + more)
            step(2)
            known = len(a.added)
            del a.events[:]
            x, y, z = w((5, 4, 8))
            lock.console(f'summon minecraft:fireball {x + 0.5!r} {y + 0.2!r} {z + 0.5!r} {{Tags:["mp"],Motion:[1d,0d,0d],acceleration_power:0d,ExplosionPower:0b{sent}}}')
            lock.sync()
            step(8)
            # (As A was told it: nobody finds by a selector who is dying. One that has all its health need not be told of it.)
            out.append((f"a fireball, {name}", {"health": a.data.get(eid, {}).get(HEALTH, 10.0), "events": [event for who, event in a.events if who == eid],
                                                "discs": p.items_of(known).count("kMusicDiscTears"), "fireballs": len(p.new_of("kFireball", known))}))
        return out

    def happy_part() -> list:
        out = []
        lock.console("difficulty normal")
        still = lambda eid: shown(eid, HAPPY["kStaysStill"])            # noqa: E731
        goggles = lambda: heard("entity.happy_ghast.harness_goggles_down", "entity.happy_ghast.harness_goggles_up")       # noqa: E731

        # ---- its tag, by what it is
        for name, more in (("a happy ghast", ""), ("one with a harness", HARNESS), ("a ghastling", ",Age:-24000"), ("one that is still", ",still_timeout:7")):
            begin()
            eid, tag = made("happy_ghast", (8, 1, 8), HANGS + more)
            step()
            out.append((f"{name}, as it is made", {"radius": p.of_tag(tag, "home_radius"), "still": p.of_tag(tag, "still_timeout"), "shown": still(eid),
                                                   "worn": (a.worn.get(eid) or {}).get(BODY)}))

        # ---- a hand: the harness, and who gets on
        begin((4, 0, 8), "creative")
        eid, tag = made("happy_ghast", (8, 0, 8), HANGS + ",Rotation:[0f,0f]")
        step(62)        # (it counts down what it stays still for from its sixty-first tick on - and ticks as the game stands, with B on it)
        for name, item in (("nothing on it", None), ("a harness", "kRedHarness"), ("the harness on", None), ("shears, under B", "kShears")):
            del a.sat[:]
            p.use_on(eid, item)
            step()
            out.append((f"a hand: {name}", {"worn": (a.worn.get(eid) or {}).get(BODY), "on it": [len(on) for who, on in a.sat if who == eid],
                                            "goggles": goggles(), "still": still(eid)}))
        x, y, z = feet(tag)
        for name, to in (("up", (0.0, 0.5, 0.0)), ("up and on", (0.5, 1.0, 0.0)), ("off, and down", (0.0, 0.0, 0.25))):
            b.c.send("move_vehicle", struct.pack(">dddffB", x + to[0], y + to[1], z + to[2], 0.0, 0.0, False))
            lock.sync()
            step()
            now = feet(tag)
            out.append((f"B flies it {name}", {"by": [round(v - o, 6) for v, o in zip(now, (x, y, z))]}))
        lock.console(f"tp {p.name_b} {x!r} {y + 4.25!r} {z + 0.25!r}")          # (off it, and onto it)
        lock.sync()
        step()
        out.append(("B is off it, and on it", {"goggles": goggles(), "still": still(eid), "for": p.of_tag(tag, "still_timeout")}))
        stands((0, 0, 0))
        out.append(("B has gone", {"goes again in": wait(lambda: not still(eid), 80)}))
        stands((4, 0, 8))
        p.use_on(eid, "kShears")
        step()
        out.append(("shears, with nobody on it", {"worn": (a.worn.get(eid) or {}).get(BODY), "radius": p.of_tag(tag, "home_radius")}))

        # ---- by a dispenser: a grown one, not a young one
        for name, more in (("a dispenser and a harness", ""), ("...before a ghastling", ",Age:-24000")):
            begin()
            eid, tag = made("happy_ghast", (8, 0, 8), HANGS + more)
            step(2)
            place = (5 if not more else 7, 0, 8)
            lock.console(f'setblock {at(place)} dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:red_harness",count:1}}]}}')
            lock.console(f"setblock {at((place[0], 1, 8))} redstone_block")
            lock.sync()
            step(6)
            out.append((name, {"worn": (a.worn.get(eid) or {}).get(BODY), "radius": p.of_tag(tag, "home_radius")}))

        # ---- who is over it: it holds still, and is ground to stand on
        begin(None, "creative")
        eid, tag = made("happy_ghast", (8, 2, 8), HANGS + ",Rotation:[30f,0f]")
        step(62)
        for name, over in (("half a block over it", (8, 6.5, 8)), ("two blocks over it", (8, 8.0, 8)), ("beside its top", (10.6, 6.0, 8)), ("beyond that", (11.1, 6.0, 8))):
            stands(over)
            step()
            out.append((f"B {name}", {"still": still(eid), "turned": p.of_tag(tag, "Rotation[0]"), "is": beside(tag)}))
            stands((0, 0, 0))
            out.append((f"...B gone from {name}", {"in": wait(lambda: not still(eid), 80) if still(eid) else None}))
        stands((8, 6.5, 9))
        step(2)
        pig, pig_tag = made("pig", (8, 9, 7), NO_SPEED)
        step(25)
        stood = beside(pig_tag)[1:2], p.of_tag(pig_tag, "OnGround")
        stands((0, 0, 0))
        step(10)
        held = beside(pig_tag)[1:2]
        step(3)
        out.append(("a pig on it", {"stood": stood, "ten ticks on": held, "and then it fell": beside(pig_tag)[1] < held[0]}))

        # ---- an item at rest where one comes to stay: as its tag says, and as B gets off it
        for name, more in (("as it is made", ",still_timeout:500"), ("as B gets off it", HARNESS)):
            begin((4, 0, 8), "creative")
            x, y, z = w((8, 0, 8))
            lock.console(f'summon minecraft:item {x + 0.75!r} {y!r} {z + 0.5!r} {{Tags:["mp","lies"],Item:{{id:"minecraft:stone",count:1}},'
                         f'PickupDelay:32767s,Motion:[0d,0d,0d]}}')
            lock.sync()
            step(60)
            lay = beside("lies")
            eid, tag = made("happy_ghast", (8, 0, 8), HANGS + more)
            rode = None
            if more == HARNESS:
                step(2)
                p.use_on(eid, None)
                step(10)
                rode = {"on it": [len(on) for who, on in a.sat if who == eid][-1:], "lies as it lay": beside("lies") == lay}
                lock.console(f"ride {p.name_b} dismount")
                lock.sync()
            step(5)
            out.append((f"an item in it, {name}", {"while it is ridden": rode, "lies as it lay": beside("lies") == lay}))

        # ---- leads: a cow, which one lead holds, and a camel, which four do
        for kind, who in (("cow", "7,7,7,7"), ("camel", "8,8,8,8")):      # (the first is dying yet as the second is made)
            begin()
            eid, tag = made("happy_ghast", (4, 1, 8), HANGS + f",UUID:[I;{who}]")
            made(kind, (11, 0, 8), NO_SPEED + f",leash:{{UUID:[I;{who}]}}")
            step(4)
            leads = shown(eid, HAPPY["kIsLeashHolder"])
            lock.console(f"kill @e[type=minecraft:{kind}]")
            lock.sync()
            out.append((f"it leads a {kind}", {"shown": leads, "no more in": wait(lambda: not shown(eid, HAPPY["kIsLeashHolder"]), 20) if leads else None}))

        # ---- its health: in the clouds, under them, over them; and in half a minute
        for name, high in (("just under the clouds", 188.3), ("its top in them", 188.4), ("its feet in them", 196.3), ("over them", 196.4)):
            begin()
            eid, tag = made("happy_ghast", (8, high - w((0, 0, 0))[1], 8), HANGS + ",Health:5f")
            step(40)
            out.append((f"{name}, forty ticks", {"health": p.of_tag(tag, "Health")}))
        step(559)
        before = p.of_tag(tag, "Health")
        step()
        out.append(("over them, half a minute", {"health": (before, p.of_tag(tag, "Health"))}))

        # ---- what each says when it is hurt (getVoicePitch is 1: nothing of it is drawn)
        for name, more in (("a happy ghast", ""), ("a ghastling", ",Age:-24000")):
            begin()
            eid, tag = made("happy_ghast", (8, 1, 8), HANGS + more)
            step(2)
            heard()
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:generic")
            lock.sync()
            step()
            out.append((f"{name} is hurt", {"heard": heard("entity.happy_ghast.hurt", "entity.ghastling.hurt"), "health": p.of_tag(tag, "Health")}))

        # ---- under water
        for name, more in (("a happy ghast", ""), ("a ghastling", ",Age:-24000")):
            begin()
            lock.console(f"fill {at((3, 0, 3))} {at((11, 8, 11))} glass")
            lock.console(f"fill {at((4, 1, 4))} {at((10, 7, 10))} water")
            eid, tag = made("happy_ghast", (7, 1, 7), more + ",NoAI:1b")
            step(40)
            out.append((f"{name} under water", {"air": p.of_tag(tag, "Air")}))

        # ---- what it comes for, and what it does not
        for name, more in (("a happy ghast", ""), ("one with a harness", HARNESS)):
            begin((2, 0, 8), "creative")
            eid, tag = made("happy_ghast", (12, 1, 8), HANGS + more)
            for item in (None, "kWhiteHarness", "kSnowball", "kWheat"):
                b.give(36, item)
                b.select(0)
                lock.sync()
                step(4)
                out.append((f"{name}: {item} in the hand", {"runs": [goal for goal in p.running(eid) if goal != "RandomFloatAroundGoal"]}))
            b.give(36, None)

        # ---- a ghastling's Brain, and that it is gone as it grows up
        begin((2, 0, 8), "creative")
        eid, tag = made("happy_ghast", (12, 1, 8), HANGS + ",Age:-60")
        step(25)
        told = a.values.get((eid, BRAINS)) or {}
        out.append(("a ghastling thinks", {"activities": told.get("activities"), "memories": [line.partition(": ")[0] for line in told.get("memories", [])],
                                           "goals": [goal for _, _, goal in a.values.get((eid, GOALS)) or []], "young": shown(eid, BABY)}))
        grown = wait(lambda: not shown(eid, BABY), 60)
        step(3)
        told = a.values.get((eid, BRAINS)) or {}
        out.append(("...and grows up", {"in": grown, "goals": [goal for _, _, goal in a.values.get((eid, GOALS)) or []],
                                        "remembers": [line for line in told.get("memories", []) if not line.endswith(": -")], "radius": p.of_tag(tag, "home_radius")}))
        begin((4, 0, 8), "creative")
        eid, tag = made("happy_ghast", (7, 1, 8), HANGS + ",Age:-24000")
        step(20)
        before = int(p.of_tag(tag, "Age"))
        p.use_on(eid, "kSnowball")
        out.append(("a ghastling is fed", {"older by": int(p.of_tag(tag, "Age")) - before}))
        return out

    found = {}
    if wanted("ghast"):
        found["ghast"] = ghast_part()
    if wanted("happyghast"):
        found["happyghast"] = happy_part()
    p.away()
    lock.console(f"gamemode survival {p.name_b}")
    lock.console("difficulty peaceful")
    lock.sync()
    return found
