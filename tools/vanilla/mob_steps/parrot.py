# SPDX-License-Identifier: GPL-3.0-or-later
"""The parrot: what it is told to be, what a hand does to it, and who sits on a player's shoulders - when, what is shown and kept of
them, and what takes them off in which tick (src/server/mobs/mob_parrot.cpp, src/server/mobs/shoulders.cpp)."""
import re
import struct
import uuid

import mcproto as mc

PARTS = {"parrot"}

LEFT, RIGHT = (mc._constants("entities.hpp", "player")[k] for k in ("kShoulderParrotLeft", "kShoulderParrotRight"))
VARIANT = mc._constants("entities.hpp", "parrot")["kVariant"]
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out: list = []
    x, y, z = w((6, 0, 8))
    HERS = ",Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))

    def begin(mode: str = "creative", place: tuple | None = None) -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console("time set 18000")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *(place or p.park)))
        lock.sync()
        b.c.send("move_player_status_only", b"\x01")     # (it stands on the ground: nothing sits down on who does not)
        lock.sync()
        a.absorb()
        b.absorb()

    def shown() -> list:
        """What A is told sits on B, and what B is."""
        a.absorb()
        b.absorb()
        return [[bot.data.get(b.entity_id, {}).get(side) for side in (LEFT, RIGHT)] for bot in (a, b)]

    def kept(side: str) -> str | None:
        return p.query(p.name_b, f"ShoulderEntity{side}.UUID")

    # ---- its goals; its coats
    begin()
    eid, tag = p.summon_even("parrot", x + 0.5, float(y), z + 0.5, STILL)
    lock.run(2)
    a.absorb()
    out.append(("its goals", {"goals": [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]}))
    for said in ("-1", "0", "4", "5", "99", "3.9d", "7b", '"3"', "2147483647"):
        begin()
        eid, tag = p.summon_even("parrot", x + 0.5, float(y), z + 0.5, f",NoAI:1b,Variant:{said}")
        out.append((f"Variant:{said}", {"tag": p.of_tag(tag, "Variant"), "shown": a.data.get(eid, {}).get(VARIANT)}))

    # ---- a hand: its owner's, a stranger's, with and without seeds; a cookie
    for whose, more in (("B's", HERS), ("nobody's", ""), ("a stranger's", ",Owner:[I;1,2,3,4]"), ("B's in the air", HERS + ",NoGravity:1b")):
        begin()
        eid, tag = p.summon_even("parrot", x + 0.5, y + (1.0 if "air" in whose else 0.0), z + 0.5, STILL + more)
        lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 2.5!r}")
        lock.run(3)
        # (One that is not on the ground is flying, and does not sit down for a hand: on a busy machine a plot begins to tick late.)
        for _ in range(20 if "air" not in whose else 0):
            if p.of_tag(tag, "OnGround") == "1b":
                break
            lock.run(1)
        facts = {}
        for item in (None, "kWheatSeeds" if more else None, None):
            p.use_on(eid, item)
            facts[f"{len(facts)}: {item}"] = p.of_tag(tag, "Sitting")
        lock.run(2)
        a.absorb()
        facts["sits"] = "SitWhenOrderedToGoal" in p.running(eid)      # (whether it looks at B besides is drawn)
        out.append((f"a hand on {whose}", facts))
    for mode in ("creative", "survival"):
        for more in ("", ",Invulnerable:1b", HERS):
            begin(mode)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 2.5!r}")
            eid, tag = p.summon_even("parrot", x + 0.5, float(y), z + 0.5, STILL + more)
            lock.run(3)
            mark = len(a.events)
            p.use_on(eid, "kCookie")
            out.append((f"a cookie in {mode}{more and more.split(':')[0]}", {
                "health": p.of_tag(tag, "Health"), "effect": p.of_tag(tag, "active_effects[0].id"),
                "for": p.of_tag(tag, "active_effects[0].duration"), "events": [event for who, event in a.events[mark:] if who == eid]}))

    # ---- its egg on it, and two of them
    begin()
    eid, tag = p.summon_even("parrot", x + 0.5, float(y), z + 0.5, STILL)
    known = len(a.added)
    p.use_on(eid, "kParrotSpawnEgg")
    out.append(("its egg on it", {"young": len(p.new_of("kParrot", known))}))

    # ---- on a shoulder: when it goes there, and what is shown and kept of it
    def lands(more: str = "", limit: int = 110) -> tuple:
        """A parrot of B's where B stands, and the tick of its own it is gone in."""
        eid, tag = p.summon_even("parrot", x + 0.5, float(y), z + 0.5, STILL + HERS + more)
        its = p.of_tag(tag, "UUID")
        for tick in range(1, limit + 1):
            lock.run(1)
            a.absorb()
            if eid not in a.mobs:
                return tick, its
        return None, its

    stood = (x + 0.5, y, z + 0.5)
    begin("survival", stood)
    first, one = lands(",Variant:3")
    facts = {"first sits in tick": first, "shown": shown(), "is it": kept("Left") == one, "right": kept("Right"),
             "Variant": p.query(p.name_b, "ShoulderEntityLeft.Variant"), "id": p.query(p.name_b, "ShoulderEntityLeft.id")}
    keys = p.query(p.name_b, "ShoulderEntityLeft") or ""
    # (NoGravity is there or not by whether it wanted to fly somewhere as it sat down, which is drawn: FlyingMoveControl.)
    facts["keys"] = sorted(set(re.findall(r'[{,] ?"?([A-Za-z_]+)"?:', keys)) - {"NoGravity"})
    second, two = lands(",Variant:0")
    facts.update({"second in tick": second, "shown then": shown(), "is it the second": kept("Right") == two})
    third, _ = lands(",Variant:1", 112)
    facts["third in tick"] = third
    out.append(("three of B's", facts))

    for name, more in (("told to sit", ",Sitting:1b"), ("on a lead", ",leash:{UUID:[I;1,2,3,4]}")):
        begin("survival", stood)
        out.append((f"one that is {name}", {"tick": lands(more, 104)[0]}))

    # ---- what takes it off, and when: so many ticks behind its sitting down
    for wait in (18, 19, 20, 21, 22):
        begin("survival", stood)
        _, one = lands()
        lock.run(wait)
        known = len(a.added)
        lock.console(f"damage {p.name_b} 1")
        lock.sync()
        out.append((f"a hit {wait} ticks later", {"off": len(p.new_of("kParrot", known)), "shown": shown()}))

    def falls() -> None:
        for up in (1.2, 0.8, 0.4):
            b.c.send("move_player_pos", struct.pack(">dddB", stood[0], y + up, stood[2], 0))
            b.tick_end()        # (two places in one tick of a client are a kick)

    does = {"a fall": falls,
            "water": lambda: lock.console(f"setblock {at((6, 0, 8))} minecraft:water"),
            "powder snow": lambda: lock.console(f"setblock {at((6, 0, 8))} minecraft:powder_snow"),
            "a cobweb": lambda: lock.console(f"setblock {at((6, 0, 8))} minecraft:cobweb"),
            "being creative": lambda: lock.console(f"gamemode creative {p.name_b}"),
            "a spectator": lambda: lock.console(f"gamemode spectator {p.name_b}"),
            "a hit in peace": lambda: (lock.console("difficulty peaceful"), lock.console(f"damage {p.name_b} 5 minecraft:mob_attack by @e[tag=hits,limit=1]")),
            "a hit of nothing": lambda: lock.console(f"damage {p.name_b} 0")}
    for reason, do in does.items():
        begin("survival", stood)
        lock.console(f'summon minecraft:cow {x + 4.5!r} {y} {z + 0.5!r} {{Tags:["mp","hits"],NoAI:1b,PersistenceRequired:1b}}')
        _, one = lands(",Variant:2")
        lock.run(30)
        known = len(a.added)
        do()
        lock.sync()
        facts = {"at once": len(p.new_of("kParrot", known))}
        lock.run(1)
        a.absorb()
        off = p.new_of("kParrot", known)
        facts["a tick later"] = len(off)
        facts["shown"] = shown()
        if off:
            high = a.mobs[off[0]][1][1] - y
            # (Of who falls: over where the server's own travel took them, which lies under where the client is, by how much goes by
            # the loops of the server the three moves came in.)
            facts["how high"] = round(high, 3) if reason != "a fall" else 0.4 + 0.3 - 1e-6 <= high < 0.4 + 0.7 - 0.078
            it = str(uuid.UUID(bytes=a.uuids[off[0]]))      # (one of an earlier step may still be falling out of the world)
            facts["is it"] = p.query(it, "UUID") == one
            facts["whose"] = p.query(it, "Owner") == p.query(p.name_b, "UUID")
            facts["Variant"] = p.query(it, "Variant")
        out.append((f"taken off by {reason}", facts))

    # ---- after a mob that stands: whom it goes after, and from how far
    for mob, off in (("cow", 6.0), ("cow", 9.0), ("parrot", 6.0), ("armor_stand", 6.0)):
        begin()
        lock.console(f'summon minecraft:{mob} {x + 0.5 + off!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b}}')
        eid, tag = p.summon_even("parrot", x + 0.5, float(y), z + 0.5, STILL)
        ran = set()
        for _ in range(6):
            lock.run(1)
            a.absorb()
            ran |= set(p.running(eid))
        out.append((f"a {mob} {off:g} off", {"after it": "FollowMobGoal" in ran}))
    begin()
    return {"parrot": out}
