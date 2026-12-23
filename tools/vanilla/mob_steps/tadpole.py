# SPDX-License-Identifier: GPL-3.0-or-later
"""A tadpole, step by step (src/server/mobs/mob_tadpole.cpp): what its Brain and its goals are, how it grows and what frog it is then, what a
hand does to it, how it flops on land."""
import re

import mcproto as mc

PARTS = {"tadpole"}

BRAINS, GOALS = mc.DEBUG_SUBSCRIPTION["kBrains"], mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]


def record(p) -> dict:
    a, b, lock, w, at = p.a, p.b, p.lock, p.w, p.at
    out: list = []

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def begin(*build, mode: str = "creative", stands: tuple | None = None) -> None:
        p.away()
        p.clear_plot()
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
        lock.console("time set 18000")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"clear {p.name_b}")
        if stands is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = w(stands)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r}")
        b.select(0)
        lock.sync()
        step(2)
        del a.sounds[:]

    TANK = (((3, 0, 5), (9, 3, 11), "glass"), ((4, 0, 6), (8, 2, 10), "water"))

    def tadpole(where: tuple, more: str = "") -> tuple:
        x, y, z = w(where)
        return p.summon_even("tadpole", x + 0.5, float(y), z + 0.5, more)

    begin(*TANK)
    eid, tag = tadpole((6, 1, 8))
    step(25)
    d = a.values.get((eid, BRAINS)) or {}
    out.append(("a tadpole", {"health": (d.get("health"), d.get("max_health")), "activities": d.get("activities"),
                              "keys": [line.partition(": ")[0] for line in d.get("memories", [])],
                              "goals": sorted((prio, name) for prio, _, name in a.values.get((eid, GOALS)) or []),
                              "tag": {key: p.of_tag(tag, key) for key in ("Age", "AgeLocked", "FromBucket", "ForcedAge", "PersistenceRequired")}}))

    # ---- what grows, and into what: in which tick, what the frog is, where it stands
    for name, build, where, more in (
            ("in a tank", TANK, (6, 1, 8), ",NoAI:1b,Age:23995"), ("in a tank, with a name", TANK, (6, 1, 8), ',NoAI:1b,Age:23995,CustomName:"Tad",Silent:1b'),
            ("in a cell too low for a frog", (((5, 0, 7), (7, 1, 9), "stone"), ((6, 0, 8), (6, 0, 8), "stone_slab[type=top,waterlogged=true]")), (6, 0, 8), ",NoAI:1b,Age:23995"),
            ("that is kept young", TANK, (6, 1, 8), ",NoAI:1b,Age:23995,AgeLocked:1b")):
        begin(*build)
        eid, tag = tadpole(where, more)
        was, known, ages = p.of_tag(tag, "Pos"), len(a.added), []
        for tick in range(1, 9):
            step()
            ages.append(p.of_tag(tag, "Age"))
            if eid not in a.mobs:
                break
        facts = {"ages": ages if eid in a.mobs else ages[:-1], "is a frog in": tick if eid not in a.mobs else None}
        if eid not in a.mobs:
            frog = f"@e[type=frog,tag={tag},limit=1]"
            facts.update({key: p.query(frog, key) for key in ("variant", "Age", "PersistenceRequired", "NoAI", "Silent", "CustomName", "Health")})
            facts["moved"] = p.query(frog, "Pos") != was
            leap = re.search(r'long_jump_cooling_down"?: \{value: (\d+)\}', p.query(frog, "Brain") or "")
            facts["leaps in 100 to 140"] = bool(leap) and 100 <= int(leap[1]) <= 140
            facts["heard"] = a.sounds.count(mc.SOUND["kEntityTadpoleGrowUp"])
        out.append((f"a tadpole {name} grows", facts))

    # ---- a hand: what it takes, how old it is then, and what is left in the hand
    begin(mode="survival", stands=(4, 0, 8))
    eid, tag = tadpole((6, 0, 8), ",NoAI:1b,Age:1010")
    facts = {}
    for i, item in enumerate(("cod", "slime_ball", "slime_ball", "golden_dandelion", "slime_ball", "golden_dandelion", "water_bucket")):
        lock.console(f"clear {p.name_b}")
        lock.console(f"give {p.name_b} minecraft:{item}")
        lock.sync()
        b.c.send("interact", mc.interact(eid))
        lock.sync()
        facts[f"{i}, {item}"] = (p.of_tag(tag, "Age"), p.of_tag(tag, "AgeLocked"), p.query(p.name_b, "Inventory"))
        a.absorb()
    out.append(("a tadpole and a hand", facts))

    # ---- on land: how high it is, tick by tick, and how often it is heard
    for more in ("", ",NoAI:1b"):
        begin()
        eid, tag = tadpole((6, 0, 8), more)
        rows = []
        for _ in range(24):
            step()
            st = p.asked(tag)
            rows.append(st and (st["pos"][1], st["vel"][1], st["ground"]))
        out.append((f"a tadpole on land{more}", {"height, speed up, on the ground": rows, "flops": a.sounds.count(mc.SOUND["kEntityTadpoleFlop"])}))
    begin()
    return {"tadpole": out}
