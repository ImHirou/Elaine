# SPDX-License-Identifier: GPL-3.0-or-later
"""The vex (src/server/mobs/mob_vex.cpp): how long one lives that was called, what a tag says of it, how it charges - through what is in
its way -, how it hits, and whom its owner sets it on. When it charges and where it goes meanwhile is drawn: a charge is recorded from
the tick it begins in, of one that hung still until then."""
import re
import struct

import mcproto as mc

PARTS = {"vex"}

FLAGS = mc._constants("entities.hpp", "vex")["kFlags"]


def _ints(uuid: bytes) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", uuid)


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    x, y, z = w((12, 2, 8))
    x, z = x + 0.5, z + 0.5
    hurt = ",last_hurt_by_mob:" + _ints(bytes.fromhex(mc.offline_uuid(p.name_b))) + ",ticks_since_last_hurt_by_mob:1"

    def begin(b_at: tuple | None = None) -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console(f"gamemode {'survival' if b_at else 'creative'} {p.name_b}")
        lock.console("tp %s %r %r %r" % (p.name_b, *(b_at or p.park)))
        lock.console(f"effect clear {p.name_b}")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 10 true")
        lock.sync()
        a.absorb()

    def says(tag: str, *keys: str) -> list:
        """What its tag has under each of these, out of one answer; it is asked again where a server did not answer."""
        whole = next((got for got in (p.of_tag(tag, "") for _ in range(3)) if got), "")
        found = (re.search(rf"\b{key}: (\[[^]]*\]|[^,}}]+)", whole) for key in keys)
        return [m and m.group(1) for m in found]

    # ---- what a tag says, and its time
    for said in ("", ",life_ticks:3", ",life_ticks:0", ",life_ticks:-5", ",life_ticks:25", ",life_ticks:2147483647", ',life_ticks:"5"',
                 ",life_ticks:3.9d", ",bound_pos:[I;1,2,3]", ",bound_pos:[1,2,3]", ",bound_pos:[I;1,2]", ",owner:[I;1,2,3,4]", ",owner:[I;1]",
                 ",NoGravity:0b"):
        begin()
        _, tag = p.summon_even("vex", x, float(y), z, ",NoAI:1b" + said)
        rows = []
        for ticks in (0, 1, 1, 1, 1, 21, 1, 20):
            lock.run(ticks)
            rows.append(says(tag, "Health", "life_ticks", "bound_pos", "owner", "NoGravity"))
        out.append((f"a vex of a tag that says{said or ' nothing'}", {"after": rows}))
    # ...one that nobody called: made with a sword that it never drops.
    begin()
    lock.console(f"summon minecraft:vex {x!r} {y} {z!r}")
    lock.sync()
    lock.run(1)
    out.append(("a vex without a tag", {key: p.query("@e[type=vex,limit=1]", key) for key in (
        "equipment.mainhand.id", "drop_chances", "life_ticks", "bound_pos", "owner", "NoGravity", "Health")}))

    # ---- a charge: at B, over nothing and through a wall - tick by tick from where it hung
    def charge(build: tuple, more: str = "") -> dict | None:
        """One that charges before it has gone anywhere else (it draws which it does first), or None. In water it swims up, in four ticks
        of five by a draw (FloatGoal): there it is what is left of its speed forwards that is told, of as many ticks as it goes in and
        is in it whatever it drew."""
        wet = any(block == "water" for _, _, block in build)
        begin((x - 7, y - 2, z))
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
            if block == "water":
                lock.run(80)        # (It runs as far as it goes first: when the vex sets out is drawn, and what pushes it is not to be.)
        eid, tag = p.summon_even("vex", x, float(y), z, hurt + ",NoGravity:1b" + more)
        for _ in range(12):
            lock.run(1)
            a.absorb()
            state = p.asked(tag)
            if a.data.get(eid, {}).get(FLAGS, 0) & 1:
                break
            if state is None or state["pos"][0] != x or state["pos"][2] != z:
                return None
        else:
            return None
        rows = []
        for _ in range(30):
            state = p.asked(tag)
            if state is None:
                break
            rows.append([state["pos"][0] - x, state["pos"][1] - y, state["pos"][2] - z, *state["vel"], state["rot"][0], a.data.get(eid, {}).get(FLAGS, 0)])
            if not a.data.get(eid, {}).get(FLAGS, 0) & 1:
                # (Whom it hit is thrown back when their client says so, a tick sooner or later, and shoves it as it moves off: where it
                # is counts, not how fast it still is.)
                rows[-1] = rows[-1][:3] + rows[-1][7:]
                break
            if wet and len(rows) == 12:
                break
            lock.run(1)
            a.absorb()
            p.b.absorb()
        if wet:
            was = [0.0] + [row[0] for row in rows]
            return {"keeps of its speed": [round(row[3] / (row[0] - x0), 6) for x0, row in zip(was, rows)]}
        # (Behind the tick its charge ends in it goes where it draws.)
        return {"tick by tick": rows, "B's health": p.b.health}

    for name, build, more in (("over nothing", (), ""), ("through a wall", (((8, 0, 4), (8, 5, 12), "stone"),), ""),
                              ("through water", (((7, 0, 6), (9, 4, 10), "water"),), ""),
                              ("with a sword", (), ',equipment:{mainhand:{id:"minecraft:iron_sword"}}')):
        got = next((g for g in (charge(build, more) for _ in range(40)) if g), None)
        out.append((f"a vex that charges {name}", got or {"charges": False}))

    # ---- whom its owner is after
    for whose in ("its", "nobody's"):
        begin()
        cow_id, _ = p.summon_even("cow", x - 8, float(y - 2), z, ",NoAI:1b")
        zombie_id, _ = p.summon_even("zombie", x, float(y - 2), z, ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}],last_hurt_by_mob:'
                                     + _ints(a.uuids[cow_id]) + ",ticks_since_last_hurt_by_mob:1")
        eid, _ = p.summon_even("vex", x, float(y + 2), z, f",owner:{_ints(a.uuids[zombie_id])}" if whose == "its" else "")
        # (Which of its goals for a target runs is not told: VexChargeAttackGoal is, of one that has a target - by a draw of one in
        # four every other tick that it is not on its way somewhere: hardly ever none in two hundred ticks.)
        charges = False
        for _ in range(100):
            lock.run(2)
            a.absorb()
            charges = "VexChargeAttackGoal" in p.running(eid)
            if charges:
                break
        out.append((f"a vex and a zombie that is after a cow: {whose}", {"charges": charges}))

    # ---- it keeps to its block (and where it is there, is drawn)
    begin()
    bx, by, bz = w((8, 4, 8))
    _, tag = p.summon_even("vex", bx + 0.5, float(by), bz + 0.5, f",bound_pos:[I;{bx},{by},{bz}]")
    near, moved = True, set()
    for _ in range(60):
        lock.run(5)
        state = p.asked(tag)
        if state is None:
            break
        px, py, pz = state["pos"]
        near = near and abs(px - bx - 0.5) < 10 and abs(py - by - 0.5) < 8 and abs(pz - bz - 0.5) < 10
        moved.add((px // 1, py // 1, pz // 1))
    out.append(("a vex about its block", {"near": near, "moves": len(moved) > 12}))
    begin()
    return {"vex": out}
