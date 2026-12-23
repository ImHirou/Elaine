# SPDX-License-Identifier: GPL-3.0-or-later
"""The drowned and the zombie villager: `compare.py mob_probe -k drowned`.

How a drowned swims after who is in the water, and walks on its ground after nobody, to the bit (DrownedMoveControl draws nothing, and
its way to who does not move is the same each time it is looked for); when it throws a trident and what that is; whom it minds by day; what
it makes of what lies by it; the tick a zombie and a husk turn in, and what of them is there afterwards; a zombie villager's fight and what it
leaves when it is cured. Which water it goes to and which beach is drawn: of those it is said whether. (That it swims up is a scenario's
alone: the sea of a flat world is under it. The villager that a zombie kills, and the apple, are mob_probe's own: -k villager.)"""
import struct

import mcproto as mc

PARTS = {"drowned"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
HAT = 'head:{id:"minecraft:leather_helmet",count:1}'         # (it keeps the sun off)
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
FLAGS, POSE, LIVING = mc.DATA["kSharedFlags"], mc.DATA["kPose"], mc.DATA["kLivingEntityFlags"]
MOB_FLAGS, BABY, DROWNS = mc.MOB_DATA["kMobFlags"], mc.ZOMBIE_DATA["kBaby"], mc.ZOMBIE_DATA["kDrownedConversion"]
SWORD = ',equipment:{mainhand:{id:"minecraft:iron_sword",count:1}}'


def record(p) -> dict:
    out = []
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    # One that B has hurt: it is after B at once, and nothing is drawn for that (mob_probe.fight_part).
    HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    tank = (((0, 0, 3), (15, 4, 13), "glass"), ((1, 0, 4), (14, 4, 12), "water"))

    def begin(*build, time: int = 18000, mode: str = "creative", bot: tuple | None = None, up: float = 0.0) -> None:
        """An empty plot with this on it, by night unless it says - and B at its side, or where `bot` says, whole and with nothing
        in its hand."""
        p.away()
        p.clear_plot()
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
        lock.console(f"time set {time}")
        lock.console("difficulty normal")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %r %r" % (p.name_b, *(p.park if bot is None else there(bot, up))))
        lock.console(f"gamemode {mode} {p.name_b}")
        if mode == "survival":
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
            lock.console(f"effect give {p.name_b} minecraft:water_breathing 1000 0 true")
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

    def shown(eid: int, which: int, standard=0):
        return a.data.get(eid, {}).get(which, standard)

    def began(eid: int, goal: str) -> bool:
        return a.started.get((eid, goal), 0) > 0

    def goals(eid: int) -> list:
        return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

    def looks(eid: int) -> dict:
        """What is seen of one: that it swims, its pose, the hand it uses, its arms, that it is young or shakes."""
        return {"flags": shown(eid, FLAGS), "pose": shown(eid, POSE), "uses": shown(eid, LIVING), "arms": shown(eid, MOB_FLAGS),
                "young": shown(eid, BABY, False), "shakes": shown(eid, DROWNS, False)}

    def states(eid: int, tag: str, ticks: int, until_hit: bool = False) -> dict:
        """Where it is, how fast, and which way it is turned, tick by tick - to the one B is hit in: from there on it is pushed by B."""
        got, had = {}, b.health
        for tick in range(1, ticks + 1):
            step(1)
            st = p.asked(tag) or p.asked(tag)       # (a server that is kept waiting for a core may answer behind the sync: once more)
            got[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"], shown(eid, FLAGS))
            if until_hit and b.health is not None and had is not None and b.health < had:
                got["B is hit"] = (tick, had - b.health)
                break
            had = b.health
        return got

    # ---- how it swims: after B, who is in the water - as high as it, over it, under it, and beside a wall -, and a young one
    wall = tank + (((8, 0, 6), (8, 3, 10), "stone"),)
    for name, build, start, up, to, to_up, more in (
            ("level with it", tank, (3, 0, 8), 2.0, (12, 0, 8), 2.0, ""), ("up", tank, (3, 0, 8), 0.0, (10, 0, 8), 3.0, ""),
            ("down", tank, (3, 0, 8), 3.0, (10, 0, 8), 0.0, ""), ("askew", tank, (2, 0, 5), 1.0, (11, 0, 11), 2.0, ""),
            ("round a wall", wall, (3, 0, 8), 1.0, (12, 0, 8), 1.0, ""), ("up, young", tank, (3, 0, 8), 0.0, (10, 0, 8), 3.0, ",IsBaby:1b")):
        begin(*build, mode="survival", bot=to, up=to_up)
        eid, tag = p.summon_even("drowned", *there(start, up), HURT + more)
        facts = states(eid, tag, 80, True)
        facts["it goes for B"] = began(eid, "DrownedAttackGoal")
        facts["is seen to"] = looks(eid)
        out.append((f"a drowned swims after B, {name}", facts))
    # ---- ...and where it is after nobody it goes down to the ground, and stands there; so does one of no speed, and one with NoAI hangs
    for name, more in (("no speed", STILL), ("no mind to", ",NoAI:1b")):
        begin(*tank)
        eid, tag = p.summon_even("drowned", *there((8, 0, 8), 3.0), more)
        facts = states(eid, tag, 40)
        facts["is seen to"] = looks(eid)
        out.append((f"a drowned in water that has {name}", facts))

    # ---- on land it is a zombie: how it comes, and what it takes of B
    for kind in ("drowned", "zombie_villager"):
        begin(mode="survival", bot=(12, 0, 8))
        eid, tag = p.summon_even(kind, *there((3, 0, 8)), HURT)
        facts = states(eid, tag, 100, True)
        facts["its goals"] = goals(eid)
        out.append((f"a {kind} comes over land", facts))

    # ---- its trident: from the first tick to the third throw
    begin(mode="survival", bot=(11, 0, 8))
    lock.console(f"effect give {p.name_b} minecraft:resistance 1000 4 true")
    eid, tag = p.summon_even("drowned", *there((3, 0, 8)), HURT + STILL + ',equipment:{mainhand:{id:"minecraft:trident",count:1,'
                             'components:{"minecraft:damage":7}}}')
    known, thrown, facts = len(a.added), [], {}
    del a.heard[:]
    for tick in range(1, 126):
        step(1)
        for made in [i for i in a.added[known:] if a.mobs.get(i, (None,))[0] == mc.ENTITY_TYPE["kTrident"]]:
            thrown.append(tick)
            if len(thrown) == 1:
                place = w((0, 0, 0))
                facts["from"] = tuple(v - o for v, o in zip(a.mobs[made][1], place))
                facts["it is"] = {key: p.query("@e[type=trident,limit=1]", key) for key in ("pickup", "damage", "item", "crit", "PierceLevel")}
        known = len(a.added)
        if tick in (1, 2, 40, 41, 42):
            facts[f"it is seen to, tick {tick}"] = looks(eid)
    facts["thrown in"] = thrown
    facts["heard"] = [(source, volume, 0.83 <= pitch <= 1.26) for sound, source, _, volume, pitch in a.heard if sound == mc.SOUND["kEntityDrownedShoot"]]
    facts["it holds"] = p.of_tag(tag, "equipment.mainhand")
    facts["its goals"] = goals(eid)
    # (That it stops when the trident is gone is a line of canUse; nothing here takes one from it - there is no /item.)
    lock.console(f"gamemode creative {p.name_b}")
    lock.sync()
    facts["B may not be hurt any more: it stops after"] = wait(lambda: "DrownedTridentAttackGoal" not in p.running(eid), 10)
    facts["and is seen to"] = looks(eid)
    out.append(("a drowned throws its trident at B", facts))

    # ---- whom it minds by day
    for name, build, time in (("on land by day", (), 6000), ("in water by day", (((12, -1, 8), (12, -1, 8), "water"),), 6000), ("on land by night", (), 18000)):
        begin(*build, time=time, mode="survival", bot=(12, 0, 8), up=-1.0 if build else 0.0)
        eid, tag = p.summon_even("drowned", *there((5, 0, 8)), HURT + STILL + ",equipment:{" + HAT + "}")
        out.append((f"a drowned and B {name}", {"goes for B": wait(lambda: began(eid, "DrownedAttackGoal"), 60) is not None}))

    # ---- to the water by day, ashore by night. (Where to is drawn, and when.)
    pool = ((6, -1, 4), (11, -1, 12), "water")
    begin(pool, time=6000)
    eid, tag = p.summon_even("drowned", *there((2, 0, 8)), ",equipment:{" + HAT + "}")
    wet = lambda: (p.asked(tag) or {"pos": (0, 0, 0)})["pos"][1] < -60.3        # noqa: E731
    facts = {"goes to the water": wait(wet, 800) is not None and began(eid, "DrownedGoToWaterGoal"), "looks for a beach": began(eid, "DrownedGoToBeachGoal")}
    out.append(("a drowned on land by day", facts))
    begin(pool)
    eid, tag = p.summon_even("drowned", *there((8, 0, 8), -1.0))
    facts = {"looks for a beach": wait(lambda: began(eid, "DrownedGoToBeachGoal"), 4) is not None,
             "is ashore": wait(lambda: not wet(), 200) is not None, "goes to the water": began(eid, "DrownedGoToWaterGoal")}
    out.append(("a drowned in water by night", facts))

    # ---- what turns under water, when, and what of it is there afterwards
    NAMED = ',CustomName:"Ra",CanBreakDoors:1b,CanPickUpLoot:1b,Health:13f'
    for name, kind, more, becomes in (("a zombie", "zombie", SWORD + NAMED, "kDrowned"), ("a young zombie", "zombie", ",IsBaby:1b", "kDrowned"),
                                      ("a husk", "husk", SWORD + NAMED, "kZombie"), ("a zombie without a mind to", "zombie", ",NoAI:1b", "kDrowned"),
                                      ("a zombie villager", "zombie_villager", "", "kDrowned"), ("a drowned", "drowned", "", "kZombie")):
        begin(*tank)
        eid, tag = p.summon_even(kind, *there((8, 0, 8)), STILL + ",InWaterTime:595" + more)
        known, events = len(a.added), len(a.level_events)
        facts = {"shakes after": wait(lambda: shown(eid, DROWNS, False), 12), "its time": (p.of_tag(tag, "InWaterTime"), p.of_tag(tag, "DrownedConversionTime"))}
        if facts["shakes after"]:
            facts["turns after"] = wait(lambda: bool(p.new_of(becomes, known)), 310)
            facts["heard"] = [event for event, _, _ in a.level_events[events:]]
            for made in p.new_of(becomes, known)[:1]:
                step(2)
                facts["is seen to"] = looks(made)
                facts["wears"] = sorted((slot, stack[0], stack[1]) for slot, stack in a.worn.get(made, {}).items() if stack)
                facts["its goals"] = goals(made)
                facts["its tag"] = {key: p.of_tag(tag, key) for key in ("CustomName", "CanBreakDoors", "CanPickUpLoot", "Health", "IsBaby", "InWaterTime",
                                                                       "DrownedConversionTime", "PersistenceRequired", "LeftHanded")}
        out.append((f"{name} under water", facts))

    # ---- what it makes of what lies by it. (Not of what it was made with: a tag that says what it holds says all of it.)
    for held, found in (("netherite_axe", "trident"), ("trident", "netherite_axe"), ("trident", "trident"), ("nautilus_shell", "trident"),
                        ("air", "iron_spear"), ("air", "iron_sword"), ("air", "nautilus_shell"), ("fishing_rod", "trident")):
        begin()
        eid, tag = p.summon_even("drowned", *there((8, 0, 8)), STILL + ",CanPickUpLoot:1b" + ("" if held == "air" else f',equipment:{{mainhand:{{id:"minecraft:{held}",count:1}}}}'))
        lock.console("summon minecraft:item %r %r %r " % there((8, 0, 8)) + f'{{Tags:["mp"],Item:{{id:"minecraft:{found}",count:1}},PickupDelay:0s}}')
        lock.sync()
        step(6)
        out.append((f"a drowned with {held} finds {found}", {"holds": p.of_tag(tag, "equipment.mainhand.id"), "other": p.of_tag(tag, "equipment.offhand.id")}))

    # ---- what a zombie villager leaves as it is cured, and what stays on it; and what it says of itself by then
    begin()
    more = (',NoAI:1b,ConversionTime:2,Xp:7,equipment:{head:{id:"minecraft:iron_helmet",count:1,components:{"minecraft:enchantments":{"minecraft:binding_curse":1}}},'
            'feet:{id:"minecraft:iron_boots",count:1}},drop_chances:{head:2.0f,feet:2.0f},VillagerData:{type:"minecraft:snow",profession:"minecraft:mason",level:2}')
    known, tag = len(a.added), "cured"
    # (Of any id: one that summon_even throws away would be cured where it threw it.)
    lock.console("summon minecraft:zombie_villager %r %r %r " % there((8, 0, 8)) + f'{{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
    lock.sync()
    step(3)
    made = p.new_of("kVillager", known)
    facts = {"villagers": len(made), "leaves": p.items_of(known), "wears": sorted(slot for slot, stack in a.worn.get(made[0], {}).items() if stack) if made else None}
    facts.update({key: p.of_tag(tag, key) for key in ("Inventory", "Xp", "VillagerData")})
    out.append(("a zombie villager with a curse on its head is cured", facts))
    begin()
    p.away()
    lock.console("difficulty peaceful")
    return {"drowned": out}
