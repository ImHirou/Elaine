# SPDX-License-Identifier: GPL-3.0-or-later
"""The guardian and the elder guardian: `compare.py mob_probe -k guardians`.

What is drawn is not compared: when one finds somebody, where it strolls to - and how it goes there is no recording either, for it
sways by its id (GuardianMoveControl: "tickCount + getId()"), which is another on each server. What is: from the beam to the burn,
and what that takes of a squid (which mends nothing by itself), on each difficulty; whom it pricks; how it flops on land and sinks in
water, to the bit; the elder's curse and its home."""
import math

import mcproto as mc

PARTS = {"guardians"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
NO_BLOW = ',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:attack_damage",base:0d}]'
MOVING, BEAM = (mc._constants("entities.hpp", "guardian")[name] for name in ("kIdMoving", "kIdAttackTarget"))
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
FLOOR = -60     # (mob_probe.FLOOR)


def record(p) -> dict:
    out = []
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at

    def begin(pool: bool, mode: str = "creative") -> None:
        """An empty plot by night - or a tank of glass on it, open above, with water three deep from (1, 0, 5) to (14, 2, 11) - and B at
        its side."""
        p.away()
        p.clear_plot()
        if pool:
            lock.console(f"fill {at((0, 0, 4))} {at((15, 2, 12))} minecraft:glass")
            lock.console(f"fill {at((1, 0, 5))} {at((14, 2, 11))} minecraft:water")
        lock.console("time set 18000")
        lock.console("difficulty normal")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        b.give(36, None)
        b.select(0)
        lock.sync()
        step(2)

    def step(ticks: int) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def wait(what, ticks: int) -> int | None:
        """The tick - of at most so many - in which `what` is so; None: it never was."""
        for tick in range(1, ticks + 1):
            step(1)
            if what():
                return tick
        return None

    def shown(eid: int, which: int, standard):
        return a.data.get(eid, {}).get(which, standard)

    def there(place: tuple, up: float = 0.0) -> tuple:
        x, y, z = w(place)
        return x + 0.5, y + up, z + 0.5

    def summon(kind: str, place: tuple, tag: str, more: str, up: float = 0.0) -> None:
        lock.console("summon minecraft:%s %r %r %r " % (kind, *there(place, up)) + f'{{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
        lock.sync()
        a.absorb()

    # ---- the beam on a squid that does not move, five blocks off
    for kind in ("guardian", "elder_guardian"):
        for difficulty, more, what in (("easy", NO_BLOW, "magic alone"), ("normal", NO_BLOW, "magic alone"), ("hard", NO_BLOW, "magic alone"),
                                       ("normal", STILL, "all of it")):
            begin(True)
            lock.console(f"difficulty {difficulty}")
            # (A name of its own: this server ticks no squid yet, so those of the steps before are still there, out of the world -
            # where vanilla's lose four points at a time - and one of them would be asked.)
            name = f"squid{len(out)}"
            summon("squid", (9, 0, 8), name, ",NoAI:1b,Health:10f", 0.5)
            (squid,) = [eid for eid in a.added[-1:]]
            eid, tag = p.summon_even(kind, *there((3, 0, 8), 0.5), more)
            del a.events[:]
            facts = {"its beam is on it": wait(lambda: shown(eid, BEAM, 0) == squid, 400) is not None}
            facts["what is said of it"] = [event for who, event in a.events if who == eid]
            facts["ticks to the burn"] = wait(lambda: p.of_tag(name, "Health") != "10.0f", 100)
            facts["what is left of the squid"] = p.of_tag(name, "Health")
            facts["it lets go"] = wait(lambda: shown(eid, BEAM, 0) == 0, 60) is not None
            facts["its goals"] = [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]
            out.append((f"{kind} burns a squid on {difficulty}: {what}", facts))
    # ---- whom it lets be: a cow, B in creative mode - and a squid within three blocks. (One that strolls without speed sways about,
    # and may get further off from the squid than that: then it is after it. So where it is is asked with every tick.)
    begin(True)
    summon("cow", (9, 0, 8), "cow", ",NoAI:1b")
    summon("squid", (5, 0, 8), "near", ",NoAI:1b", 0.5)
    squid, place = a.added[-1], there((5, 0, 8), 0.5)
    x, y, z = there((3, 0, 8), 0.5)
    eid, tag = p.summon_even("guardian", x + 0.5, y, z, STILL)
    furthest, whom = 0.0, 0
    for _ in range(100):
        step(1)
        if whom := shown(eid, BEAM, 0):
            break
        furthest = max(furthest, math.dist(p.asked(tag)["pos"], place))
    print(f"a near squid: a beam on {'it' if whom == squid else whom or 'nobody'}, {furthest:.3f} blocks off at the most")
    out.append(("a guardian lets a cow and a near squid be", {"it is after one that was near": bool(whom) and (whom != squid or furthest <= 3.0)}))

    # ---- who hits it, by what: what is left of the ten points of a cow
    begin(True)
    facts = {}
    summon("guardian", (3, 0, 8), "g", ",NoAI:1b", 0.5)
    for kind in ("mob_attack", "player_attack", "arrow", "magic", "indirect_magic", "explosion", "fireworks", "thorns", "generic"):
        summon("cow", (13, 4, 14), "cow", ",NoAI:1b")
        lock.console(f"damage @e[tag=g,limit=1] 1 minecraft:{kind} by @e[tag=cow,limit=1]")
        lock.sync()
        facts[kind] = (p.of_tag("cow", "Health"), p.of_tag("g", "Health"))
        lock.console("tp @e[tag=cow] %d -300 %d" % (p.ox, p.oz))
        step(25)
        lock.console("kill @e[tag=cow]")
        lock.sync()
    out.append(("who hits a guardian that does not move is pricked", facts))
    # ...and one that moves. (It strolls by a draw: waited for.)
    begin(True)
    summon("cow", (13, 4, 14), "cow", ",NoAI:1b")
    eid, tag = p.summon_even("guardian", *there((3, 0, 8), 0.5))
    facts = {"it goes about": wait(lambda: shown(eid, MOVING, False), 1200) is not None}
    lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:mob_attack by @e[tag=cow,limit=1]")
    lock.sync()
    facts["the cow"], facts["the guardian"] = p.of_tag("cow", "Health"), p.of_tag(tag, "Health")
    facts["it comes to rest"] = wait(lambda: not shown(eid, MOVING, False), 1200) is not None
    out.append(("who hits a guardian that moves is not", facts))
    # ...and one that was hit is off with its next look: of six, all of them within ten ticks.
    begin(True)
    herd = [p.summon_even("guardian", *there((2 + 2 * i, 0, 6 + 4 * (i % 2)), 0.5)) for i in range(6)]
    for _, tag in herd:
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:magic")
    lock.sync()
    went = set()
    for _ in range(10):
        step(1)
        went |= {eid for eid, _ in herd if shown(eid, MOVING, False)}
    out.append(("guardians that were hit are off", {"how many of six": len(went)}))

    # ---- on land: up and down to the bit, and its air
    begin(False)
    eid, tag = p.summon_even("guardian", *there((8, 0, 8)), STILL + ",OnGround:1b,Air:10s")
    facts = {}
    for tick in range(1, 31):
        step(1)
        st = p.asked(tag)
        facts[f"tick {tick}"] = st and (st["pos"][1], st["vel"][1], st["ground"])
        if tick in (1, 2, 30):
            facts[f"its air, tick {tick}"] = p.of_tag(tag, "Air")
    out.append(("a guardian flops on land", facts))
    # ---- in water: it sinks, as long as it does not stroll. (One in five begins to within these ticks: the first of five that has not.)
    begin(True)
    herd = [p.summon_even("guardian", *there((2 + 3 * i, 1, 8), 0.9), STILL + ",Air:10s") for i in range(5)]
    ways: dict = {eid: [] for eid, _ in herd}
    for _ in range(12):
        step(1)
        for eid, tag in herd:
            st = p.asked(tag)
            ways[eid].append(None if shown(eid, MOVING, False) or not st else (st["pos"][1], st["vel"][1]))
    sank = next((way for way in ways.values() if None not in way), None)
    out.append(("a guardian sinks", {"how": sank, "its air": p.of_tag(herd[0][1], "Air")}))

    # ---- the elder's curse: two of them out of reach over B, the one silent; what B is told in a minute, each time without the last
    begin(False, "survival")
    lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
    x, _, z = (math.floor(v) for v in p.park)
    high = STILL + ",NoGravity:1b"
    for tag, dx, more in (("loud", -3, ""), ("silent", 3, ",Silent:1b"), ("far", 0, "")):
        lock.console(f'summon minecraft:elder_guardian {x + dx + 0.5!r} {FLOOR + (51 if tag == "far" else 40)} {z + 0.5!r} '
                     f'{{Tags:["mp","{tag}"],PersistenceRequired:1b{high}{more}}}')
    lock.sync()
    fatigue, told, logged = mc.EFFECT["kMiningFatigue"], [], type(b).logged
    type(b).logged = logged | {"game_event"}
    try:
        for _ in range(1200):
            lock.run(1)
            events = [mc.Reader(bytes.fromhex(h)) for name, h in b.log if name == "game_event"]
            seen = [(r.u8(), r.f32()) for r in events]
            known = len(b.effects)
            a.absorb()
            b.absorb()
            given = [effect[1:] for effect in b.effects[known:] if effect[1] == fatigue]
            if seen or given:
                told.append((seen, given))
                lock.console(f"effect clear {p.name_b} minecraft:mining_fatigue")
                lock.sync()
    finally:
        type(b).logged = logged
    home = p.of_tag("loud", "home_pos")
    numbers = [int(v) for v in home.strip("[I; ]").split(",")] if home else None
    out.append(("an elder tires who is about it", {
        "what B is told": sorted(told), "how far its home reaches": p.of_tag("loud", "home_radius"),
        "its home": numbers and [v - o for v, o in zip(numbers, (x, FLOOR, z))], "it stays": p.of_tag("loud", "PersistenceRequired")}))
    p.away()
    lock.console(f"gamemode creative {p.name_b}")
    lock.console("time set 1000")
    lock.console("difficulty peaceful")
    lock.sync()
    return {"guardians": out}
