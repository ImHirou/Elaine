# SPDX-License-Identifier: GPL-3.0-or-later
"""The frostbite, what becomes one, and its ball of ice: `compare.py mob_probe -k frostbite`.

When it throws and how often by the difficulty, what that is and does; at which distance it comes near instead, and that it throws at who
is near and cannot be reached; what its blow leaves; how it goes through powder snow, to the bit, beside a zombie; the tick a zombie, a husk
and a drowned turn in there, and what of them is there afterwards; and how hard a ball of ice hits by how fast it is. Which way a ball goes
is drawn: of those that are thrown the tick is said and where from."""
import re
import struct

import mcproto as mc

PARTS = {"frostbite"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
BALL = ',equipment:{mainhand:{id:"minecraft:ice_ball",count:1}}'
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
MOB_FLAGS, BABY = mc.MOB_DATA["kMobFlags"], mc.ZOMBIE_DATA["kBaby"]
FREEZES, DROWNS = mc.ZOMBIE_DATA["kFrostbiteConversion"], mc.ZOMBIE_DATA["kDrownedConversion"]


def record(p) -> dict:
    out = []
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    # One that B has hurt: it is after B at once, and nothing is drawn for that (mob_probe.fight_part).
    HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))

    def begin(*build, bot: tuple | None = None, up: float = 0.0, hard: str = "normal", hurts: bool = True) -> None:
        """An empty plot with this on it, by night - and B where `bot` says, whole, and to be hurt if it says so."""
        p.away()
        p.clear_plot()
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
        lock.console("time set 18000")
        lock.console(f"difficulty {hard}")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        lock.console("tp %s %r %r %r" % (p.name_b, *(p.park if bot is None else there(bot, up))))
        if bot is not None:
            lock.console(f"gamemode survival {p.name_b}")
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
            if not hurts:
                lock.console(f"effect give {p.name_b} minecraft:resistance 1000 4 true")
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

    def goals(eid: int) -> list:
        return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

    def balls(known: int) -> list:
        return [i for i in a.added[known:] if a.mobs.get(i, (None,))[0] == mc.ENTITY_TYPE["kIceBall"]]

    # ---- how often it throws, by the difficulty and by how far off B is
    for hard, far in (("normal", 8), ("normal", 12), ("hard", 8), ("easy", 8)):
        begin(bot=(1 + far, 0, 8), hard=hard, hurts=False)
        eid, tag = p.summon_even("frostbite", *there((1, 0, 8)), HURT + STILL + BALL)
        known, thrown, facts = len(a.added), [], {}
        del a.heard[:]
        for tick in range(1, 200):
            step(1)
            for made in balls(known):
                thrown.append(tick)
                if len(thrown) == 1:
                    facts["from"] = tuple(v - o for v, o in zip(a.mobs[made][1], w((0, 0, 0))))
                    facts["it is"] = p.query("@e[type=ice_ball,limit=1]", "Item")
            known = len(a.added)
            if len(thrown) == 4:
                break
        facts["thrown in"] = thrown
        facts["heard"] = [(source, volume, 0.33 <= pitch <= 0.5) for sound, source, _, volume, pitch in a.heard if sound == mc.SOUND["kEntityFrostbiteThrow"]]
        facts["its arms"] = shown(eid, MOB_FLAGS)
        facts["it holds"] = p.of_tag(tag, "equipment.mainhand")
        facts["its goals"] = goals(eid)
        out.append((f"a frostbite throws at B, {far} blocks off, {hard}", facts))

    # ---- what it does about B so near: comes, or throws. Without a ball it comes; from below who stands on a post it throws.
    post = ((5, 0, 8), (5, 2, 8), "stone")
    for name, build, bot, up, more in (("two blocks off", (), (4, 0, 8), 0.0, BALL), ("four blocks off", (), (6, 0, 8), 0.0, BALL),
                                       ("six blocks off", (), (8, 0, 8), 0.0, BALL), ("six blocks off, with nothing", (), (8, 0, 8), 0.0, ""),
                                       ("on a post", (post,), (5, 0, 8), 3.0, BALL)):
        begin(*build, bot=bot, up=up, hurts=False)
        eid, tag = p.summon_even("frostbite", *there((2, 0, 8)), HURT + STILL + more)
        step(30)
        out.append((f"a frostbite and B {name}", {"runs": sorted(p.running(eid)), "arms": shown(eid, MOB_FLAGS)}))

    # ---- its blow
    for name, more in (("nothing in its hand", ""), ("a ball in its hand", BALL)):
        begin(bot=(4, 0, 8))
        eid, tag = p.summon_even("frostbite", *there((3, 0, 8)), HURT + STILL + more)
        had, hits, facts = b.health, [], {}
        for tick in range(1, 90):
            step(1)
            if b.health is not None and had is not None and b.health < had:
                hits.append((tick, had - b.health))
                if len(hits) == 1:
                    # (A player's effects run on while the game stands still: how much of it is gone is this probe's own pace.)
                    left = p.query(p.name_b, "active_effects") or ""
                    spans = [int(v) for v in re.findall(r"duration: (\d+)", left)]
                    facts["B has"] = re.findall(r'id: "([^"]+)"', left), bool(spans) and 0 < spans[0] <= 60
            had = b.health
        facts["hits"] = hits
        out.append((f"a frostbite hits B with {name}", facts))
    # (...and to the tick, of who stands still with the game.)
    begin()
    struck = "struck"       # (of whatever id: it has no thoughts. An UUID is had once.)
    lock.console("summon minecraft:villager %r %r %r {Tags:[mp,struck],NoAI:1b,PersistenceRequired:1b,UUID:[I;7,7,7,7]}" % there((4, 0, 8)))
    p.summon_even("frostbite", *there((3, 0, 8)), ",OnGround:1b,last_hurt_by_mob:[I;7,7,7,7],ticks_since_last_hurt_by_mob:1" + STILL)
    facts = {"hit in tick": wait(lambda: p.of_tag(struck, "active_effects") is not None, 60)}
    facts |= {key: p.of_tag(struck, key) for key in ("active_effects", "Health", "TicksFrozen")}
    out.append(("a frostbite hits a villager", facts))

    # ---- through powder snow, and into it, beside a zombie
    snow = ((4, 0, 6), (11, 1, 10), "powder_snow")
    for kind in ("frostbite", "zombie"):
        for name, start, up, to in (("goes through", (1, 0, 8), 0.0, (14, 0, 8)), ("falls into", (7, 0, 8), 6.0, (14, 0, 8))):
            begin(snow, bot=to, hurts=False)
            eid, tag = p.summon_even(kind, *there(start, up), HURT)
            facts = {}
            for tick in range(1, 61):
                step(1)
                st = p.asked(tag) or p.asked(tag)
                facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["ground"])
            out.append((f"a {kind} {name} powder snow", facts))

    # ---- what turns in powder snow, when, and what of it is there afterwards; and a frostbite under water
    NAMED = ',CustomName:"Kay",CanBreakDoors:1b,CanPickUpLoot:1b,Health:13f'
    SWORD = ',equipment:{mainhand:{id:"minecraft:iron_sword",count:1}}'
    LEATHER = ',equipment:{legs:{id:"minecraft:leather_leggings",count:1}}'
    drift, tank = ((7, 0, 7), (9, 2, 9), "powder_snow"), (((6, 0, 6), (10, 4, 10), "glass"), ((7, 0, 7), (9, 4, 9), "water"))
    for name, kind, more, becomes, build in (
            ("a zombie in snow", "zombie", SWORD + NAMED, "kFrostbite", (drift,)), ("a young zombie in snow", "zombie", ",IsBaby:1b", "kFrostbite", (drift,)),
            ("a husk in snow", "husk", SWORD + NAMED, "kZombie", (drift,)), ("a drowned in snow", "drowned", NAMED, "kZombie", (drift,)),
            ("a zombie in leather in snow", "zombie", LEATHER, "kFrostbite", (drift,)), ("a zombie villager in snow", "zombie_villager", "", "kFrostbite", (drift,)),
            ("a frostbite in snow", "frostbite", "", "kZombie", (drift,)), ("a zombie without a mind to, in snow", "zombie", ",NoAI:1b", "kFrostbite", (drift,)),
            ("a skeleton in snow", "skeleton", "", "kStray", (drift,)), ("a skeleton in leather in snow", "skeleton", LEATHER, "kStray", (drift,)),
            ("a frostbite under water", "frostbite", BALL + NAMED, "kZombie", tank)):
        begin(*build)
        wet = build is tank
        eid, tag = p.summon_even(kind, *there((8, 0, 8)), STILL + (",InWaterTime:595" if wet else ",FreezingTime:135") + more)
        known, events = len(a.added), len(a.level_events)
        flag = mc.SKELETON_DATA["kStrayConversion"] if kind == "skeleton" else DROWNS if wet else FREEZES
        keys = ("FreezingTime", "FrostbiteConversionTime", "InWaterTime", "DrownedConversionTime", "StrayConversionTime")
        facts = {"shakes after": wait(lambda: shown(eid, flag, False), 12), "its times": {key: p.of_tag(tag, key) for key in keys}}
        if facts["shakes after"]:
            facts["turns after"] = wait(lambda: bool(p.new_of(becomes, known)), 310)
            facts["heard"] = [event for event, _, _ in a.level_events[events:]]
            for made in p.new_of(becomes, known)[:1]:
                step(2)
                facts["young"] = shown(made, BABY, False)
                facts["wears"] = sorted((slot, stack[0], stack[1]) for slot, stack in a.worn.get(made, {}).items() if stack)
                facts["its goals"] = goals(made)
                facts["its tag"] = {key: p.of_tag(tag, key) for key in keys + ("CustomName", "CanBreakDoors", "CanPickUpLoot", "Health", "IsBaby", "PersistenceRequired")}
        out.append((name, facts))

    # ---- how hard what is thrown hits, by how fast it is
    for ball, kind, speeds in (("ice_ball", "cow", (0.3, 0.8, 1.5, 1.6, 2.4, 4.0, 7.7)), ("snowball", "cow", (1.5,)), ("snowball", "blaze", (1.5,)), ("ice_ball", "blaze", (1.5,))):
        for speed in speeds:
            begin()
            eid, tag = p.summon_even(kind, *there((8, 0, 8)), ',NoAI:1b,Health:60f,attributes:[{id:"minecraft:max_health",base:60d}]')
            del a.heard[:]
            x, y, z = there((7, 0, 8), 0.7)
            lock.console(f'summon minecraft:{ball} {x!r} {y!r} {z!r} {{Tags:["mp"],NoGravity:1b,Motion:[{speed}d,0d,0d]}}')
            lock.sync()
            step(8)
            out.append((f"{ball} at {speed} on a {kind}", {"leaves": p.of_tag(tag, "Health"), "goes": p.of_tag(tag, "Motion"),
                                                          "heard": [(source, volume, 0.33 <= pitch <= 0.5) for sound, source, _, volume, pitch in a.heard
                                                                    if sound == mc.SOUND["kEntityIceBallBreak"]]}))
    begin()
    p.away()
    lock.console("difficulty peaceful")
    return {"frostbite": out}
