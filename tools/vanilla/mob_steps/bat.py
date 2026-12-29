# SPDX-License-Identifier: GPL-3.0-or-later
"""The bat: how long one hangs and what makes it let go, where it hangs, what a tag says of it, that it flies
(src/server/mobs/mob_bat.cpp). Where it flies is drawn."""
import math

import mcproto as mc

PARTS = {"bat"}

LIFTOFF = 1025          # LevelEvent.SOUND_BAT_LIFTOFF


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    x, y, z = w((8, 2, 8))

    def begin(roof: str = "stone") -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.console(f"setblock {at((8, 3, 8))} minecraft:{roof}")
        lock.sync()
        a.absorb()

    def bat(more: str = ",BatFlags:1b", high: float = 0.0) -> str:
        return p.summon_even("bat", x + 0.5, y + high, z + 0.5, more)[1]

    def after(tag: str, ticks: int, events: int) -> dict:
        lock.run(ticks)
        a.absorb()
        return {"flags": p.of_tag(tag, "BatFlags"), "takes off": [v[1:] for v in a.level_events[events:] if v[0] == LIFTOFF]}

    # ---- what a tag says
    for said in (None, "0b", "1b", "3b", "-1b", "257", "true"):
        begin()
        tag = bat(",NoAI:1b" + (f",BatFlags:{said}" if said else ""))
        out.append((f"a bat whose flags are {said}", {"flags": p.of_tag(tag, "BatFlags")}))

    # ---- where it hangs, from wherever in its block it was put: with an AI, and without
    for more in ("", ",NoAI:1b"):
        for high in (0.0, 0.05, 0.4):
            begin()
            tag = bat(",BatFlags:1b" + more, high)
            lock.run(3)
            state = p.asked(tag)
            out.append((f"a bat put {high} up its block{more}", {"height": state and state["pos"][1] - y, "speed": state and state["vel"]}))

    # ---- what it hangs from
    for roof in ("stone", "glass", "oak_leaves", "oak_slab[type=top]", "redstone_block", "ice", "soul_sand", "air"):
        begin(roof)
        tag, events = bat(), len(a.level_events)
        out.append((f"a bat under {roof}", after(tag, 1, events)))

    # ---- who wakes it: a player as near as that, whatever it is given; one that watches; the block; a hit
    for off in (3.0, 3.4, 3.6, 5.0):
        for mode in ("creative", "survival", "spectator"):
            begin()
            tag, events = bat(), len(a.level_events)
            lock.console(f"gamemode {mode} {p.name_b}")
            lock.console(f"tp {p.name_b} {x + 0.5 + off!r} {y - 2} {z + 0.5!r}")
            lock.sync()
            out.append((f"a bat and a player in {mode}, {off} beside it", after(tag, 2, events)))
    begin()
    tag, events = bat(), len(a.level_events)
    lock.run(5)
    lock.console(f"setblock {at((8, 3, 8))} minecraft:air")
    out.append(("a bat whose block goes", after(tag, 1, events)))
    for more in ("", ",Invulnerable:1b"):
        begin()
        tag, events = bat(",BatFlags:1b" + more), len(a.level_events)
        lock.run(2)
        lock.console(f"damage @e[tag={tag},limit=1] 1")
        lock.sync()
        a.absorb()
        out.append((f"a bat that is hit{more}", {**after(tag, 0, events), "health": p.of_tag(tag, "Health")}))

    # ---- it flies: where, is drawn - that it does, no further in a tick than it can, and that nothing hurts it
    begin("air")
    tag = bat(",BatFlags:0b", 3.0)
    been, fast, last = set(), True, None
    for _ in range(200):
        lock.run(1)
        state = p.asked(tag)
        if state is None:
            break
        if last:
            fast = fast and math.dist(state["pos"], last) < 1.0
        last = state["pos"]
        been.add(tuple(round(v) for v in last))
    out.append(("a bat that flies", {"goes about": len(been) > 5, "no faster": fast, "health": p.of_tag(tag, "Health"),
                                     "has fallen": last is not None and p.asked(tag)["fall"] > 0.0}))     # (how far, by where it flew)
    p.away()
    return {"bat": out}
