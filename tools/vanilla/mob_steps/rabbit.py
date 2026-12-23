# SPDX-License-Identifier: GPL-3.0-or-later
"""The rabbit: what it is told to be, how it hops - tick by tick, on the flat and up a block -, what makes one a killer and how that
one leaps, and what it eats of a garden (src/server/mobs/mob_rabbit.cpp)."""
import re

import mcproto as mc

PARTS = {"rabbit"}

TYPE = mc._constants("entities.hpp", "rabbit")["kType"]
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out: list = []
    x, y, z = w((2, 0, 8))

    def begin() -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console("time set 18000")
        lock.console(f"gamemode creative {p.name_b}")
        b.give(36, None)
        b.select(0)
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()
        a.absorb()

    def went(tag: str, eid: int, ticks: int) -> list:
        """Of each tick: where it is and how it moves, whether it stands, and what was told and heard of its hop."""
        rows = []
        for _ in range(ticks):
            events, sounds = len(a.events), len(a.sounds)
            lock.run(1)
            a.absorb()
            hops = [event for who, event in a.events[events:] if who == eid and event == 1]
            rows.append([p.of_tag(tag, "Pos"), p.of_tag(tag, "Motion"), p.of_tag(tag, "OnGround"), len(hops),
                         a.sounds[sounds:].count(mc.SOUND["kEntityRabbitJump"])])
        return rows

    # ---- its goals, and a killer's; what a tag's number makes of it
    for name, more in (("a rabbit", ",RabbitType:1"), ("a killer", ",RabbitType:99")):
        begin()
        eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5, more + ',attributes:[{id:"minecraft:movement_speed",base:0d}]')
        lock.run(2)
        a.absorb()
        out.append((f"the goals of {name}", {"goals": [(priority, goal) for priority, _, goal in a.values.get((eid, GOALS)) or []]}))
    for said in ("0", "5", "6", "98", "99", "100", "-1", "3.9d", "4b", '"4"', "2147483647"):
        begin()
        eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5, f",NoAI:1b,RabbitType:{said}")
        out.append((f"RabbitType:{said}", {"tag": p.of_tag(tag, "RabbitType"), "shown": a.data.get(eid, {}).get(TYPE),
                                           "name": p.of_tag(tag, "CustomName"), "carrots": p.of_tag(tag, "MoreCarrotTicks"),
                                           "armor": p.query(f"@e[tag={tag},limit=1]", 'attributes[{id:"minecraft:armor"}].base')}))
    for kind in (1, 99):
        begin()
        eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5, f",NoAI:1b,RabbitType:{kind}")
        out.append((f"what one of kind {kind} has attributes of", {"names": sorted(re.findall(r'"minecraft:(\w+)"', p.of_tag(tag, "attributes") or ""))}))
    begin()
    eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5, ',NoAI:1b,RabbitType:99,CustomName:"Toast"')
    out.append(("a killer of another name", {"name": p.of_tag(tag, "CustomName")}))

    # ---- how it hops after a carrot: on the flat, up a block, through water, a young one
    ways = {"on the flat": ([], ""), "up a block": ([((5, 0, 7), (8, 0, 9), "stone")], ""), "a young one": ([], ",Age:-24000"),
            "in water": ([((3, -1, 6), (7, -1, 10), "water")], ""), "in soul sand": ([((3, -1, 6), (7, -1, 10), "soul_sand")], ""),
            "in honey": ([((3, -1, 6), (7, -1, 10), "honey_block")], "")}
    for name, (build, more) in ways.items():
        begin()
        for low, high, block in build:
            lock.console(f"fill {at(low)} {at(high)} minecraft:{block}")
        b.give(36, "kCarrot")
        lock.console(f"tp {p.name_b} {x + 8.5!r} {y + (1 if name == 'up a block' else 0)} {z + 0.5!r}")
        lock.sync()
        eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5, ",RabbitType:1" + more)
        if name == "in water":      # (whether it swims up in a tick is drawn: FloatGoal)
            rows = went(tag, eid, 200)
            facts = {"is across": float(rows[-1][0].strip("[]").split(",")[0].rstrip("d")) > x + 5.0}
        else:
            facts = {"tick by tick": went(tag, eid, 70)}
        out.append((f"after a carrot, {name}", facts))

    # ---- a killer that a wolf has just hurt: how it gets there, and what it does to it
    begin()
    lock.console(f'summon minecraft:wolf {x + 6.5!r} {y} {z + 0.5!r} {{Tags:["mp","prey"],NoAI:1b,PersistenceRequired:1b}}')
    lock.sync()
    who = p.of_tag("prey", "UUID")
    eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5,
                             f",RabbitType:99,OnGround:1b,last_hurt_by_mob:{who},ticks_since_last_hurt_by_mob:1")
    rows, health = went(tag, eid, 30), []
    for _ in range(40):
        lock.run(1)
        health.append(p.of_tag("prey", "Health"))
    out.append(("a killer after a wolf", {"tick by tick": rows, "the wolf's health": health}))

    # ---- whom one runs from. (Whether a look finds a place to run to is drawn - one that is at the ground's height, of fifteen, in ten
    # tries: one time in two. Thirty looks of one that has no speed, and strays no farther than its hops push it.)
    for mob, off in (("wolf", 8.0), ("wolf", 12.0), ("zombie", 3.0), ("zombie", 6.0), ("slime", 3.0), ("fox", 3.0), ("creeper", 3.0)):
        for kind in (1, 99):
            begin()
            lock.console(f'summon minecraft:{mob} {x + 0.5 + off!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b}}')
            eid, tag = p.summon_even("rabbit", x + 0.5, float(y), z + 0.5,
                                     f',RabbitType:{kind},attributes:[{{id:"minecraft:movement_speed",base:0d}}]')
            ran = set()
            for _ in range(60):
                lock.run(1)
                a.absorb()
                ran |= set(p.running(eid))
            out.append((f"a {mob} {off:g} off from one of kind {kind}", {"runs": "RabbitAvoidEntityGoal" in ran}))

    # ---- a garden: what it eats of it, standing at it with no speed
    for age, more in ((7, ""), (6, ""), (0, ""), (7, ",MoreCarrotTicks:100000"), (7, ",MoreCarrotTicks:-5")):
        begin()
        lock.console(f"setblock {at((2, -1, 8))} minecraft:farmland[moisture=7]")
        lock.console(f"setblock {at((2, 0, 8))} minecraft:carrots[age={age}]")
        lock.sync()
        eid, tag = p.summon_even("rabbit", x + 0.5, y - 0.0625, z + 0.5, ',attributes:[{id:"minecraft:movement_speed",base:0d}]' + more)
        a.absorb()
        mark, rows = len(a.level_events), []
        for _ in range(6):
            lock.run(1)
            a.absorb()
            rows.append(a.block(x, y, z) - mc.BLOCK["kCarrots"])
        out.append((f"carrots of the age {age}{more}", {"tick by tick": rows, "seen": [(kind, data) for kind, _, data in a.level_events[mark:]]}))
    begin()
    return {"rabbit": out}
