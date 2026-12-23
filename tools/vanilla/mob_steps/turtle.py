# SPDX-License-Identifier: GPL-3.0-or-later
"""The turtle: `compare.py mob_probe -k turtle`.

How it crawls and swims after seagrass, to the bit (TurtleMoveControl draws nothing, and neither does TemptGoal); which water it goes
to, by itself and in a panic; its egg, from the love to the block; its home and its scute. Where it travels, and by which way it goes
home, is drawn: of those it is said whether."""
import math

import mcproto as mc

PARTS = {"turtle"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
QUICK = ',attributes:[{id:"minecraft:movement_speed",base:1d}]'
YOUNG = ",Age:-24000"
GOALS, PATHS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"], mc.DEBUG_SUBSCRIPTION["kEntityPaths"]
HAS_EGG, LAYING_EGG = mc.TURTLE_DATA["kHasEgg"], mc.TURTLE_DATA["kLayingEgg"]
EGGS = range(mc.BLOCK["kTurtleEgg"], mc.BLOCK["kTurtleEgg"] + 12)       # (`eggs` 1..4 by three states, `hatch` 0..2)
FLOOR = -60     # (mob_probe.FLOOR)


def record(p) -> dict:
    out = []
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    origin = w((0, 0, 0))

    def begin(*build) -> None:
        """An empty plot by day with this on it, and B at its side with nothing in its hand."""
        p.away()
        p.clear_plot()
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
        lock.console("time set 6000")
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

    def there(place: tuple, up: float = 0.0) -> tuple:
        x, y, z = w(place)
        return x + 0.5, y + up, z + 0.5

    def turtle(place: tuple, more: str = "", up: float = 0.0) -> tuple:
        eid, tag = p.summon_even("turtle", *there(place, up), more)
        for key in [key for key in a.started if key[0] == eid]:     # (an id may be one that another had: what that one was about)
            del a.started[key]
        return eid, tag

    def home(place: tuple) -> str:
        return ",home_pos:[I;%d,%d,%d]" % w(place)

    def local(pos) -> tuple | None:
        return pos and tuple(v - o for v, o in zip(pos, origin))

    def shows(eid: int, which: int) -> bool:
        return bool(a.data.get(eid, {}).get(which, False))

    def way_to(eid: int) -> tuple | None:
        """Where the path it is told to follow leads."""
        path = a.values.get((eid, PATHS))
        return local(path["target"]) if path else None

    def began(eid: int, goal: str) -> bool:
        return a.started.get((eid, goal), 0) > 0

    def states(tag: str, ticks: int, led: bool) -> dict:
        """How it goes, tick by tick - who is led until it is there: what it does of its own from then on is drawn, and so is
        whether somebody who is not led looks up at B."""
        got = {}
        for tick in range(1, ticks + 1):
            step(1)
            st = p.asked(tag)
            got[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]) if led else st["rot"][0], st["ground"])
            x, _, z = there((11, 0, 8))
            if led and (st is None or math.hypot(st["pos"][0] - x, st["pos"][2] - z) < 2.5):
                break
        return got

    # ---- led by seagrass, tick by tick: over the grass, over a block (it steps up one), and through water - at the pace it has
    # near its home, and at the one it has away from it; and a young one. (In water it is about to travel, too: it does not as long
    # as it has a way.)
    tank = (((0, 0, 4), (15, 2, 12), "glass"), ((1, 0, 5), (14, 2, 11), "water"))
    near, far = home((8, 0, 8)), home((8, 0, 60))
    for name, build, start, up, more, ticks in (
            ("over the grass", (), (2, 0, 8), 0.0, "", 100), ("over the grass, young", (), (2, 0, 8), 0.0, YOUNG, 60),
            ("over the grass, quick and askew", (), (3, 0, 3), 0.0, QUICK, 60),
            ("over a block", (((5, 0, -1), (5, 0, 16), "stone"),), (3, 0, 8), 0.0, QUICK, 60),
            ("in water near its home", tank, (4, 0, 8), 1.0, near, 24), ("in water far from its home", tank, (4, 0, 8), 1.0, far, 50),
            ("in water near its home, young", tank, (4, 0, 8), 1.0, near + YOUNG, 50),
            ("in water far from its home, young", tank, (4, 0, 8), 1.0, far + YOUNG, 50),
            ("in water, up from the bottom", tank, (4, 0, 6), 0.0, near, 24)):
        begin(*build)
        b.give(36, "kSeagrass")
        lock.console("tp %s %r %r %r" % (p.name_b, *there((11, 0, 8))))
        lock.sync()
        eid, tag = turtle(start, more if "home_pos" in more else more + near, up)
        facts = states(tag, ticks, led=True)
        facts["led"] = began(eid, "TemptGoal")
        facts["its goals"] = [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]
        out.append((f"a turtle led {name}", facts))

    # ---- to the water by itself: on which level it looks, and which of four it takes
    # A grown one, two cells wide, that comes from the east stands on the brink and does not go in: its way ends in the cell over the
    # water that is next to the one it is after, and it stands a cell east of the middle of each (Path.getEntityPosAtNode).
    pool = lambda lo, hi: (((9, lo, 2), (13, hi, 14), "water"),)      # noqa: E731
    for name, build, more, *start in (("one block deep", pool(-1, -1), ""), ("two blocks deep", pool(-2, -1), ""), ("two blocks deep, young", pool(-2, -1), YOUNG),
                              ("two blocks deep, with an egg", pool(-2, -1), ",has_egg:1b" + home((4, 0, 8))),
                              ("two blocks deep, from the east", (((3, -2, 2), (7, -1, 14), "water"),), "", (12, 0, 8)),
                              ("under a floor", (((9, -2, 2), (13, -2, 14), "water"),), ""),
                              ("on every side", tuple(((x, -2, z), (x, -1, z), "water") for x, z in ((1, 8), (7, 8), (4, 5), (4, 11))), ""),
                              ("askew", tuple(((x, -2, z), (x, -1, z), "water") for x, z in ((2, 6), (6, 10), (2, 10), (6, 6))), "")):
        begin(*build)
        start = start[0] if start else (4, 0, 8)
        eid, tag = turtle(start, QUICK + (more if "home_pos" in more else more + home(start)))
        step(3)
        facts = {"it goes": began(eid, "TurtleGoToWaterGoal"), "to": way_to(eid) if began(eid, "TurtleGoToWaterGoal") else None}
        if name.startswith("two") and "egg" not in name:
            facts.update(states(tag, 20, led=False))
            facts["in it after"] = wait(lambda: float((p.asked(tag) or {"pos": (0, 0, 0)})["pos"][1]) < FLOOR - 0.3, 120)
        out.append((f"a turtle and water {name}", facts))

    # ---- hurt: to water seven blocks off, not eight
    for off in (6, 7, 8):
        begin(((3 + off, -1, 2), (15, -1, 14), "water"))
        eid, tag = turtle((3, 0, 8), STILL + home((3, 0, 8)))
        step(4)
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:cactus")
        lock.sync()
        ran = wait(lambda: began(eid, "TurtlePanicGoal"), 38)
        # (Where it runs with no water about is drawn, and may be nowhere: it looks again as long as the blow is forty ticks old.)
        facts = {"it runs": ran if off < 8 else ran is not None}
        to = way_to(eid)
        facts["to the water"] = to is not None and to[0] >= 3 + off
        if off < 8:
            facts["to"] = to
        out.append((f"a turtle is hurt, water {off} blocks off", facts))

    # ---- two that are fed: an egg, and what comes of it
    sand = ((1, -1, 4), (7, -1, 12), "sand")
    begin(sand)
    pair = [turtle((4, 0, z), STILL + home((4, 0, 8))) for z in (7, 9)]
    lock.console("tp %s %r %r %r" % (p.name_b, *there((6, 0, 8))))
    lock.sync()
    del a.events[:]
    for eid, _ in pair:
        p.use_on(eid, "kSeagrass")
    facts = {"hearts": sorted(event for _, event in a.events), "in love": [p.of_tag(tag, "InLove") for _, tag in pair]}
    lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
    lock.sync()
    del a.events[:]
    known, dug = len(a.added), len(a.level_events)
    facts["an egg after"] = wait(lambda: any(shows(eid, HAS_EGG) for eid, _ in pair), 120)
    facts["whose"] = [shows(eid, HAS_EGG) for eid, _ in pair]
    facts["what is said of them"] = [event for eid, event in a.events if eid in (pair[0][0], pair[1][0])]
    facts["orbs"], facts["young"] = len(p.new_of("kExperienceOrb", known)), len(p.new_of("kTurtle", known))
    facts["ages and loves"] = [(p.of_tag(tag, "Age"), p.of_tag(tag, "InLove"), p.of_tag(tag, "has_egg")) for _, tag in pair]
    out.append(("two turtles fed", facts))
    laid = lambda: [local((x, y, z)) for x in range(w((0, 0, 0))[0], w((16, 0, 0))[0]) for z in range(w((0, 0, 0))[2], w((0, 0, 16))[2])     # noqa: E731
                    for y in (FLOOR,) if a.block(x, y, z) in EGGS]
    (mother, tag), = [one for one in pair if shows(one[0], HAS_EGG)] or [pair[0]]
    facts = {"it digs after": wait(lambda: shows(mother, LAYING_EGG), 40)}
    p.use_on(mother, "kSeagrass")
    facts["fed as it digs"] = p.of_tag(tag, "InLove")
    mark = len(a.heard)
    facts["it lays after"] = wait(lambda: not shows(mother, HAS_EGG), 260)
    facts["where"], facts["it digs still"] = laid(), shows(mother, LAYING_EGG)
    # (Where it stands is drawn: with an egg it is sent home whenever it has no way, though it is there - TurtleGoHomeGoal.canUse.)
    facts["seen"] = [(kind, data, kind == 2012 and local(place)) for kind, place, data in a.level_events[dug:]]
    facts["heard"] = [(sound, source, volume, 0.9 <= pitch <= 1.1) for sound, source, _, volume, pitch in a.heard[mark:]
                      if sound == mc.SOUND["kEntityTurtleLayEgg"]]
    facts["in love"] = p.of_tag(tag, "InLove")
    out.append(("it lays its egg", facts))

    # ---- who has an egg by its tag: where it lays, and in love for it
    for name, build, more in (("at home on sand", (sand,), home((4, 0, 8))), ("eight blocks from home", (sand,), home((12, 0, 8))),
                              ("ten blocks from home", (sand,), home((14, 0, 8))), ("at home on grass", (), home((4, 0, 8))),
                              ("at home on sand, young", (sand,), home((4, 0, 8)) + YOUNG),
                              ("at home on sand, its last tick of five minutes the one it lays in", (sand,), home((4, 0, 8)) + ",Age:201"),
                              ("at home on red sand", (((1, -1, 4), (7, -1, 12), "red_sand"),), home((4, 0, 8)))):
        begin(*build)
        eid, tag = turtle((4, 0, 8), STILL + ",has_egg:1b" + more)
        # (Eight blocks from its home it is on its way there meanwhile, by a way that is drawn.)
        digs = wait(lambda: shows(eid, LAYING_EGG), 12)
        facts = {"it digs after": digs, "it goes home": began(eid, "TurtleGoHomeGoal")}
        if digs and "eight" not in name:
            facts["it lays after"] = wait(lambda: not shows(eid, HAS_EGG), 260)
            facts["in love"] = p.of_tag(tag, "InLove")
        out.append((f"a turtle with an egg, {name}", facts))

    # ---- home, twelve blocks off
    begin(((12, -1, -1), (15, -1, 16), "sand"))
    eid, tag = turtle((1, 0, 8), QUICK + ",has_egg:1b" + home((13, 0, 8)))

    def is_home() -> bool:
        st, (x, _, z) = p.asked(tag), there((13, 0, 8))
        return st is not None and math.hypot(st["pos"][0] - x, st["pos"][2] - z) < 6.9
    facts = {"it is home": wait(is_home, 300) is not None, "it went home": began(eid, "TurtleGoHomeGoal")}
    facts["it is after the sand"] = began(eid, "TurtleLayEggGoal")
    out.append(("a turtle with an egg goes home", facts))

    # ---- travels: in water, not on land, not with an egg
    for name, build, up, more in (("in water", tank, 1.0, near), ("in water with an egg", tank, 1.0, near + ",has_egg:1b"), ("on land", (), 0.0, "")):
        begin(*build)
        eid, _ = turtle((8, 0, 8), more, up)
        step(20)
        out.append((f"a turtle {name}", {"it travels": began(eid, "TurtleTravelGoal")}))

    # ---- grown up: a scute - and none of one that may be bred again
    for name, age in (("young", -5), ("bred", 5)):
        begin()
        known = len(a.added)
        eid, tag = turtle((8, 0, 8), STILL + f",Age:{age}")
        facts = {"something lies there after": wait(lambda: bool(p.items_of(known)), 20), "what": p.items_of(known)}
        out.append((f"a turtle whose age ends, {name}", facts))

    # ---- its home: by a command without a tag, with one, with a place in it, and of the young one an egg makes of it
    begin()
    x, y, z = there((8, 0, 8))
    facts = {}
    lock.console("kill @e[type=turtle]")        # (who was sent away is a while in dying)
    step(22)
    lock.console(f"summon minecraft:turtle {x!r} {y!r} {z!r}")
    lock.sync()
    a.absorb()
    numbers = lambda text: text and local([int(v) for v in text.strip("[I; ]").split(",")])      # noqa: E731
    facts["without a tag"] = numbers(p.query("@e[type=turtle,limit=1]", "home_pos"))
    p.away()
    for name, more in (("with a tag", ""), ("with two numbers", ",home_pos:[I;1,2]"), ("with a list", ",home_pos:[1,2,3]"), ("with a place", ",Pos:[5.5d,-59.0d,-7.5d]")):
        _, tag = turtle((8, 0, 8), STILL + more)
        facts[name] = p.of_tag(tag, "home_pos")
    eid, _ = turtle((3, 0, 3), STILL)
    known = len(a.added)
    p.use_on(eid, "kTurtleSpawnEgg")
    facts["young ones"] = len(p.new_of("kTurtle", known))
    facts["of the young one"] = p.query("@e[type=turtle,nbt={Age:-24000},limit=1]", "home_pos")
    out.append(("the home of a turtle", facts))
    p.away()
    p.clear_plot()
    return {"turtle": out}
