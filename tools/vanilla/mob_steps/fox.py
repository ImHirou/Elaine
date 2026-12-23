# SPDX-License-Identifier: GPL-3.0-or-later
"""The fox (src/server/mobs/mob_fox.cpp): what of a tag it reads, what it eats and when, what it takes up and spits out, who keeps it
awake, whom it runs from, what falls out of its mouth, and what its young has of whoever bred it."""
import struct

import mcproto as mc

PARTS = {"fox"}

STILL = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
FOX = mc._constants("entities.hpp", "fox")
SLEEPS = 32
KEYS = ("Trusted", "Sleeping", "Type", "Sitting", "Crouching", "CanPickUpLoot")


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out = []
    x, y, z = w((8, 0, 8))
    names = {mc.SOUND[name]: name for name in ("kEntityFoxSpit", "kEntityFoxEat", "kEntityFoxBite")}
    ID = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))

    def of_tag(tag: str, path: str) -> str | None:
        """What an operator is told of a key that is always there: if there is no answer yet - on a machine with much to do one comes behind
        the sync, and would be taken for the next key's -, it is let come, and the question asked again."""
        for _ in range(4):
            if (told := p.of_tag(tag, path)) is not None:
                return told
            lock.sync()
            a.absorb()
        return None

    def step(ticks: int = 1) -> None:
        lock.run(ticks)
        a.absorb()
        b.absorb()

    def begin(night: bool = True, stands: tuple | None = None, mode: str = "creative") -> None:
        """The plot, empty; B with nothing in the hand, on it or beside it."""
        p.away()
        p.clear_plot()
        lock.console(f"time set {18000 if night else 6000}")
        lock.console("difficulty normal")
        lock.console(f"gamemode {mode} {p.name_b}")
        bx, by, bz = w(stands) if stands else (p.park[0] - 0.5, p.park[1], p.park[2] - 0.5)
        lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        b.give(36, None)
        b.select(0)
        lock.sync()
        step(3)
        del a.sounds[:], a.events[:], a.takes[:]

    def fox(more: str = "", dx: float = 0.0, dz: float = 0.0) -> tuple:
        return p.summon_even("fox", x + 0.5 + dx, float(y), z + 0.5 + dz, more)

    def lies(item: str, count: int = 1) -> None:
        lock.console(f'summon minecraft:item {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],Item:{{id:"minecraft:{item}",count:{count}}}}}')
        lock.sync()

    def mouth(eid: int):
        return (a.worn.get(eid) or {}).get(0)

    def heard() -> list:
        got = sorted(names[s] for s in a.sounds if s in names)
        del a.sounds[:]
        return got

    def shown(eid: int) -> dict:
        data = a.data.get(eid, {})
        return {"colour": data.get(FOX["kType"], 0), "flags": data.get(FOX["kFlags"], 0),
                "trusts": (data.get(FOX["kTrustedId0"]), data.get(FOX["kTrustedId1"]))}

    # ---- a tag
    begin()
    for name, more in (("nothing", ""), ("white", ',Type:"snow"'), ("a colour that is none", ',Type:"blue"'), ("a colour in capitals", ',Type:"SNOW"'),
                       ("it sleeps", ",Sleeping:1b"), ("it sits and creeps", ",Sitting:1b,Crouching:1b"), ("it picks up", ",CanPickUpLoot:1b"),
                       ("one it trusts", ",Trusted:[[I;1,2,3,4]]"), ("three", ",Trusted:[[I;1,2,3,4],[I;5,6,7,8],[I;9,10,11,12]]"),
                       ("one that is none among them", ',Trusted:[[I;1,2,3,4],"x",[I;5,6,7,8]]'), ("too short a one", ",Trusted:[[I;1,2,3],[I;5,6,7,8]]"),
                       ("no list", ',Trusted:"x"')):
        eid, tag = fox(",NoAI:1b" + more)
        step()
        out.append((f"a tag: {name}", {**{key: of_tag(tag, key) for key in KEYS}, **shown(eid)}))
        p.away()

    # ---- what it has in its mouth, tick by tick: when it is another
    for item in ("sweet_berries", "honey_bottle", "chorus_fruit", "stick", "milk_bucket"):
        begin()
        eid, tag = fox(STILL + f',equipment:{{mainhand:{{id:"minecraft:{item}",count:2}}}}')
        step(550)
        early = [event for who, event in a.events if (who, event) == (eid, 45)]
        had, changed = mouth(eid), None
        for tick in range(551, 611):
            step()
            if mouth(eid) != had:
                changed = tick
                break
        # (EntityEvent.TELEPORT: where it is by then is drawn, and may be too far from A for A to hear it.)
        out.append((f"in its mouth: {item}", {"chews before the 550th": len(early), "another in tick": changed, "then": mouth(eid),
                                              "teleported": (eid, 46) in a.events}))

    # ---- what it takes up
    for name, held, item, count, more in (("with nothing", None, "stick", 3, ""), ("bread for a stick", "stick", "bread", 3, ""),
                                          ("a stick for a stick", "stick", "dirt", 1, ""), ("bread for bread", "apple", "bread", 1, ""),
                                          ("milk for a stick", "stick", "milk_bucket", 1, ""), ("one that picks up nothing", None, "bread", 1, "no")):
        begin()
        had = f',equipment:{{mainhand:{{id:"minecraft:{held}"}}}}' if held else ""
        eid, tag = fox(STILL + had + ("" if more else ",CanPickUpLoot:1b") + ",Rotation:[0f,0f]")
        step(3)
        known = len(a.added)
        del a.takes[:], a.sounds[:]
        lies(item, count)
        step(2)
        out.append((f"takes up: {name}", {"has": mouth(eid), "took": [n for _, who, n in a.takes if who == eid], "lies there": p.items_of(known),
                                          "heard": heard(), "its chances": of_tag(tag, "drop_chances")}))

    # ---- it dies
    for name, more in (("grown", ""), ("a young one", ",Age:-24000")):
        begin()
        eid, tag = fox(STILL + more + ',equipment:{mainhand:{id:"minecraft:emerald"}}')
        step(3)
        known = len(a.added)
        lock.console(f"kill @e[tag={tag}]")
        lock.sync()
        step()
        out.append((f"it dies: {name}", {"falls": [i for i in p.items_of(known) if i == "kEmerald"]}))

    # ---- it sleeps, or does not: with who is about it (a hundred and fifty ticks: seventy looks and some)
    for name, night, roof, about in (("under a roof", False, True, None), ("in the open", False, False, None), ("by night", True, True, None),
                                     ("a hen", False, True, "chicken"), ("a rabbit", False, True, "rabbit"), ("a cow", False, True, "cow"),
                                     ("a fox", False, True, "fox"), ("a zombie", False, True, "zombie"), ("a wild wolf", False, True, "wolf"),
                                     ("a stand", False, True, "armor_stand"), ("a slime", False, True, "slime")):
        begin(night)
        if roof:
            lock.console(f"fill {at((5, 3, 5))} {at((11, 3, 11))} minecraft:stone")
        eid, tag = fox(STILL)
        if about:       # (seven blocks off: nearer than four it leaps at a hen or a rabbit whatever its speed, and has it dead by a draw)
            lock.console(f'summon minecraft:{about} {x + 7.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,Silent:1b}}')
        lock.sync()
        slept = False
        for _ in range(16):
            step(10)
            slept = slept or bool(a.data.get(eid, {}).get(FOX["kFlags"], 0) & SLEEPS)
        out.append((f"it sleeps: {name}", {"slept": slept}))

    # ---- whom it runs from
    for name, mode, other, more in (("a survivor", "survival", None, ""), ("one it trusts", "survival", None, f",Trusted:[{ID}]"),
                                    ("one who has everything", "creative", None, ""), ("a polar bear", "creative", "polar_bear", ""),
                                    ("a wild wolf", "creative", "wolf", ""), ("a cat", "creative", "cat", "")):
        begin(stands=(4, 0, 8) if other is None else None, mode=mode)
        eid, tag = fox(STILL + more)
        if other:
            lock.console(f'summon minecraft:{other} {x - 3.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,Silent:1b}}')
            lock.sync()
        ran = False
        for _ in range(60):
            step()
            ran = ran or "AvoidEntityGoal" in p.running(eid)
        out.append((f"it runs from: {name}", {"runs": ran}))

    # ---- its young: of two that B fed
    begin(stands=(4, 0, 8))
    pair = [fox(STILL + ',Type:"snow"', 0.0, dz) for dz in (-0.75, 0.75)]
    known = len(a.added)
    for eid, _ in pair:
        p.use_on(eid, "kSweetBerries")
    kits = []
    for _ in range(200):
        step()
        kits = p.new_of("kFox", known)
        if kits:
            break
    out.append(("bred", {"young": len(kits), "trusts": [shown(eid)["trusts"][0] == mc.offline_uuid(p.name_b) for eid in kits],
                         "and nobody else": [shown(eid)["trusts"][1] for eid in kits], "colour": [shown(eid)["colour"] for eid in kits],
                         "its parents trust": [of_tag(tag, "Trusted") for _, tag in pair]}))
    begin()
    return {"fox": out}
