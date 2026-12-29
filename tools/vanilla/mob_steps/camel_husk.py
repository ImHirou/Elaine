# SPDX-License-Identifier: GPL-3.0-or-later
"""A camel husk (src/server/mobs/mob_camel_husk.cpp, mob_camel.cpp): what its Brain is told to hold and what its tag keeps, what it is
tempted by and the way it comes, what its food and its egg do, how it swims, and the husk that steers it. (Its body - its fall, its
pose, a push -: mob_probe.py's part `camel`; its dash and its saddle: mount_probe.py.)"""
import re
import struct

import mcproto as mc

PARTS = {"camel_husk"}

BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
FROM, TO = (2, 0, 8), (11, 0, 8)
SOUNDS = {mc.SOUND[name]: name for name in ("kEntityCamelHuskEat", "kEntityCamelHuskStand", "kEntityCamelHuskSit")}


def record(p) -> dict:
    lock, a, b, w, at, asked, of_tag = p.lock, p.a, p.b, p.w, p.at, p.asked, p.of_tag
    HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % struct.unpack(
        ">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    out = []
    origin = w((0, 0, 0))
    x, y, z = w(FROM)

    def begin(stands: tuple = (0, 0, 0), mode: str = "creative") -> None:
        """A plot of stone with nothing on it (on grass one grazes, now and then), by night, and B on it."""
        p.away()
        p.clear_plot()
        lock.console(f"fill {at((-1, -1, -1))} {at((14, -1, 14))} minecraft:stone")
        lock.console("time set 18000")
        lock.console("difficulty normal")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
        bx, by, bz = w(stands)
        lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        b.give(36, None)
        b.select(0)
        lock.sync()
        lock.run(24)
        a.absorb()
        b.absorb()
        del a.sounds[:], a.events[:]

    def camel(more: str, kind: str = "camel_husk", dz: float = 0.0) -> tuple:
        """One that stands, and has for longer than getting up takes."""
        return p.summon_even(kind, x + 0.5, float(y), z + 0.5 + dz, f",OnGround:1b,LastPoseTick:{p.game_time() - 60}L" + more)

    def dump(eid: int) -> dict:
        return a.values.get((eid, BRAINS)) or {}

    def runs(eid: int, behavior: str) -> bool:
        return any(behavior in line for line in dump(eid).get("behaviors", []))

    def until(what, ticks: int) -> int | None:
        for tick in range(1, ticks + 1):
            lock.run(1)
            a.absorb()
            b.absorb()
            if what():
                return tick
        return None

    def heard() -> list:
        got = sorted(SOUNDS[sound] for sound in a.sounds if sound in SOUNDS)
        del a.sounds[:]
        return got

    # ---- with nobody about
    begin()
    eid, tag = camel(STILL)
    lock.run(2)
    a.absorb()
    told = dump(eid)
    out.append(("one with nobody about", {
        "activities": told.get("activities"), "health": (told.get("health"), told.get("max_health")),
        "remembers": [line.partition(": ")[0] for line in told.get("memories", [])],
        "keeps": {key: of_tag(tag, key) for key in ("Tame", "Bred", "Temper", "EatingHaystack", "InLove", "Age", "PersistenceRequired")},
        # (How long until it looks about again is drawn: RandomLookAround, 150 to 250 ticks - of which two have passed at the most.)
        "keeps of its Brain": re.sub(r"value: (\d+)", lambda m: "value: as drawn" if 148 <= int(m.group(1)) <= 250 else m.group(0),
                                     of_tag(tag, "Brain") or "nothing")}))

    # ---- what tempts it, and the way it comes
    for kind, item in (("camel_husk", "kCactus"), ("camel_husk", "kRabbitFoot"), ("camel", "kRabbitFoot")):
        begin(TO)
        eid, tag = camel("", kind)
        b.give(36, item)
        lock.sync()
        out.append((f"a {kind} and {item}", {"follows": until(lambda: runs(eid, "FollowTemptation"), 40) is not None}))
    begin(TO)
    b.give(36, "kRabbitFoot")
    lock.sync()
    eid, tag = camel("")
    until(lambda: runs(eid, "FollowTemptation"), 40)
    # (How far it has come by then hangs on when its sensor had its turn, which is drawn; how fast it goes does not.)
    was, fastest = asked(tag)["pos"], 0.0
    for _ in range(30):
        lock.run(1)
        now = asked(tag)["pos"]
        fastest, was = max(fastest, ((now[0] - was[0]) ** 2 + (now[2] - was[2]) ** 2) ** 0.5), now
    out.append(("the pace it follows at", {"a tick at the most": round(fastest, 2)}))

    # ---- its food, its egg
    for name, more in (("whole", ""), ("hurt", ",Health:20f"), ("in love", ",InLove:600"), ("hurt and in love", ",Health:20f,InLove:600")):
        begin(mode="creative")
        eid, tag = camel(STILL + more)
        p.use_on(eid, "kRabbitFoot")
        out.append((f"its food: {name}", {"health": of_tag(tag, "Health"), "InLove": of_tag(tag, "InLove"), "heard": heard(),
                                          "hearts": (eid, 18) in a.events, "is kept": of_tag(tag, "PersistenceRequired")}))
        lock.console(f"ride {p.name_b} dismount")
        lock.sync()
    begin()
    known = len(a.added)
    pair = [camel(STILL + ",InLove:600", dz=dz) for dz in (0.0, 2.0)]
    love = until(lambda: any(runs(eid, "AnimalMakeLove") for eid, _ in pair), 150)
    out.append(("two that are said to be in love", {"make love": love, "how many": len(p.new_of("kCamelHusk", known)), "camels": len(p.new_of("kCamel", known))}))
    begin()
    eid, tag = camel(STILL)
    known = len(a.added)        # (not of those summon_even has thrown out of the world for their number)
    p.use_on(eid, "kCamelHuskSpawnEgg")
    out.append(("its own egg on it", {"how many more": len(p.new_of("kCamelHusk", known)), "is sat on": any(on == eid and who for on, who in a.sat)}))
    lock.console(f"ride {p.name_b} dismount")
    lock.sync()

    # ---- in water
    begin()
    lock.console(f"fill {at((2, -3, 4))} {at((12, -1, 12))} minecraft:water")
    lock.sync()
    eid, tag = p.summon_even("camel_husk", *(v + 0.5 for v in w((7, -3, 8))), f",LastPoseTick:{p.game_time() - 60}L")
    up = until(lambda: asked(tag)["pos"][1] > origin[1] - 1.3, 160)
    out.append(("one at the bottom of three blocks of water", {"comes up": up is not None, "swims": runs(eid, "Swim")}))

    # ---- a husk on it
    PAIR = (f',Passengers:[{{id:"minecraft:husk",Tags:["mp","rides"],equipment:{{mainhand:{{id:"minecraft:iron_spear"}}}}{HURT}}},'
            '{id:"minecraft:parched",Tags:["mp","rides"],NoAI:1b,Passengers:[]}]')
    # (Three ids a try, which is odd as it has to be: summon_even counts who comes with one by that word, and would add a fourth.)
    begin((14, 0, 8), "survival")
    eid, tag = p.summon_even("camel_husk", x + 0.5, float(y), z + 0.5, f",OnGround:1b,LastPoseTick:{p.game_time() - 60}L" + PAIR)
    had, went, fastest = b.health, [asked(tag)["pos"]], 0.0
    hit = None
    for tick in range(1, 201):
        lock.run(1)
        b.absorb()
        went.append(asked(tag)["pos"])
        fastest = max(fastest, ((went[-1][0] - went[-2][0]) ** 2 + (went[-1][2] - went[-2][2]) ** 2) ** 0.5)
        if b.health < had:
            hit = tick
            break
    out.append(("a husk with a spear on it", {"hits": hit is not None, "by more than a husk on foot": hit is not None and had - b.health > 3.0,
                                              "a tick at the most": round(fastest, 2)}))
    lock.console(f"gamemode creative {p.name_b}")
    # (In the middle of the stone again, here and below: on grass it may graze, and neither thinks nor panics for fifty ticks.)
    middle = f"tp @e[tag={tag},limit=1] {at((7, 0, 7))}"
    lock.console(middle)
    lock.run(25)
    lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {p.name_b}")
    lock.sync()
    facts = {"panics with them on it": until(lambda: runs(eid, "CamelPanic"), 45)}
    lock.console("kill @e[tag=rides]")
    lock.run(45)
    lock.console(middle)
    lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {p.name_b}")
    lock.sync()
    facts["panics without"] = until(lambda: runs(eid, "CamelPanic"), 30) is not None
    out.append(("a blow at one that a husk steers", facts))
    p.away()
    p.clear_plot()
    lock.console("difficulty peaceful")
    return {"camel_husk": out}
