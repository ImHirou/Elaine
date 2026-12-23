# SPDX-License-Identifier: GPL-3.0-or-later
"""A giant: a monster that wants nothing. That it is told to have no goals, that it stands where it is put, whoever is there and whoever
hits it, and what its tag says of it. (How it falls, burns and drowns: physics_probe.py.)"""
import mcproto as mc

PARTS = {"giant"}


def record(p) -> dict:
    lock, a, b, w, of_tag = p.lock, p.a, p.b, p.w, p.of_tag
    GOALS, PATHS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"], mc.DEBUG_SUBSCRIPTION["kEntityPaths"]
    p.away()
    p.clear_plot()
    lock.console("time set 18000")
    lock.console("difficulty normal")
    bx, by, bz = w((11, 0, 8))
    lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
    lock.console(f"gamemode survival {p.name_b}")
    lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
    lock.sync()
    lock.run(2)
    b.absorb()
    x, y, z = w((5, 0, 8))
    had = b.health
    eid, tag = p.summon_even("giant", x + 0.5, float(y), z + 0.5, ",OnGround:1b")
    lock.run(100)
    a.absorb()
    st = p.asked(tag)
    facts = {"goals": a.values.get((eid, GOALS)), "path": a.values.get((eid, PATHS)),
             "is off by": [v - o for v, o in zip(st["pos"], (x + 0.5, y, z + 0.5))], "turned": st["rot"],
             "keeps": {key: of_tag(tag, key) for key in ("Health", "CanPickUpLoot", "LeftHanded")}}
    lock.console(f"damage @e[tag={tag},limit=1] 5 minecraft:player_attack by {p.name_b}")
    lock.run(60)
    a.absorb()
    b.absorb()
    st = p.asked(tag)
    facts.update({"hit": of_tag(tag, "Health"), "is off by then": [v - o for v, o in zip(st["pos"], (x + 0.5, y, z + 0.5))], "B has": b.health - had})
    lock.console(f"gamemode creative {p.name_b}")
    p.away()
    lock.console("difficulty peaceful")
    return {"giant": [("one before B", facts)]}
