# SPDX-License-Identifier: GPL-3.0-or-later
"""What the mobs that were there first had left open (src/server/mobs/mob_animals.cpp, mob_blaze.cpp): the flowers of a brown mooshroom
and the stew they make, a blaze whose charge burns in powder snow and in a cauldron, a frost that a fire ends."""
import struct

import mcproto as mc

PARTS = {"stew", "charge"}

STILL = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
FLOWERS = ("Allium", "AzureBluet", "BlueOrchid", "ClosedEyeblossom", "Cornflower", "Dandelion", "GoldenDandelion", "LilyOfTheValley", "OpenEyeblossom",
           "OrangeTulip", "OxeyeDaisy", "PinkTulip", "Poppy", "RedTulip", "Torchflower", "WhiteTulip", "WitherRose")
NONE = ("Sunflower", "RoseBush", "CactusFlower", "SporeBlossom", "RedMushroom", "Stick")


def record(p) -> dict:
    parts = {"stew": stew, "charge": charge}
    return {name: part(p) for name, part in parts.items() if not p.only or name in p.only}


def stew(p) -> list:
    lock, a, b, of_tag = p.lock, p.a, p.b, p.of_tag
    x, y, z = p.w((6, 0, 8))
    sounds = {mc.SOUND[k]: k for k in ("kEntityMooshroomEat", "kEntityMooshroomMilk", "kEntityMooshroomSuspiciousMilk")}
    stews = {mc.ITEM[k]: k for k in ("kMushroomStew", "kSuspiciousStew")}
    shown = {mc.PARTICLE[k]: k for k in ("kEffect", "kSmoke")}
    out = []

    def on(eid: int, tag: str, item: str) -> dict:
        """One of the item in the hand, on the mob: what is seen and heard, what it was fed, what B - who is creative - is given."""
        del a.sounds[:], a.particles[:]
        b.slots.clear()
        p.use_on(eid, item)
        a.absorb()
        return {"seen": [shown[q] for q in a.particles if q in shown], "heard": [sounds[s] for s in a.sounds if s in sounds],
                "fed": of_tag(tag, "stew_effects"), "given": sorted(stews[held[0]] for held in b.slots.values() if held and held[0] in stews)}

    p.away()
    p.clear_plot()
    bx, by, bz = p.w((4, 0, 8))
    lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
    lock.sync()
    for flower in FLOWERS + NONE:
        eid, tag = p.summon_even("mooshroom", x + 0.5, float(y), z + 0.5, STILL + ',Type:"brown"')
        out.append((f"a brown mooshroom and a {flower}", {f"{i}: {item}": on(eid, tag, item) for i, item in
                                                         enumerate((f"k{flower}", f"k{flower}", "kBowl", "kBowl"))}))
        p.away()
    for name, more in (("a red one", ',Type:"red"'), ("a young one", ',Type:"brown",Age:-24000'),
                       ("one that was fed two things", ',Type:"brown",stew_effects:[{id:"blindness"},{id:"wither",duration:140}]'),
                       ("one that was fed nothing", ',Type:"brown",stew_effects:[]'),
                       ("one that was fed what is no effect", ',Type:"brown",stew_effects:[{id:"nope"}]'),
                       ("one that was fed that and another", ',Type:"brown",stew_effects:[{id:"nope"},{id:"wither"}]'),
                       ("one that was fed what is no list", ',Type:"brown",stew_effects:"wither"')):
        eid, tag = p.summon_even("mooshroom", x + 0.5, float(y), z + 0.5, STILL + more)
        out.append((name, {"made": of_tag(tag, "stew_effects"), **{f"{i}: {item}": on(eid, tag, item) for i, item in enumerate(("kAllium", "kBowl"))}}))
        p.away()
    p.clear_plot()
    return out


def charge(p) -> list:
    lock, a = p.lock, p.a
    x, y, z = p.w((9, 0, 8))
    him = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    hunts = f",last_hurt_by_mob:{him},ticks_since_last_hurt_by_mob:1"
    hiss = mc.SOUND["kEntityGenericExtinguishFire"]
    out = []

    def states(ticks: int) -> list:
        """The state of the block, tick by tick."""
        seen = []
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            seen.append(a.block(x, y, z))
        return seen

    lock.console("difficulty normal")
    lock.console("time set 18000")
    for rule in ("true", "false"):
        lock.console(f"gamerule mob_griefing {rule}")
        for block, up in (("powder_snow", 0.0), ("water_cauldron[level=3]", 0.25), ("powder_snow_cauldron[level=3]", 0.25)):
            for name, more in (("after somebody", hunts), ("after nobody", "")):
                p.away()
                p.clear_plot()
                lock.console(f"gamemode {'survival' if more else 'creative'} {p.name_b}")     # (nobody is after who is creative)
                lock.console(f"setblock {x} {y} {z} minecraft:{block}")
                lock.sync()
                p.summon_even("blaze", x + 0.5, y + up, z + 0.5, STILL + more)
                out.append((f"a blaze {name} in {block}, mob_griefing {rule}", {"tick by tick": states(4)}))
    lock.console("gamerule mob_griefing true")
    p.away()
    p.clear_plot()
    lock.console(f"gamemode survival {p.name_b}")
    lock.console(f"fill {x} {y} {z} {x} {y + 1} {z} minecraft:powder_snow")
    lock.sync()
    p.summon_even("blaze", x + 0.5, float(y), z + 0.5, STILL + hunts)
    rows = []
    for _ in range(3):
        lock.run(1)
        a.absorb()
        rows.append([a.block(x, y, z), a.block(x, y + 1, z)])
    out.append(("a blaze after somebody in snow two deep", {"tick by tick": rows}))
    lock.console(f"gamemode creative {p.name_b}")
    for frost in (0, 40):
        p.away()
        p.clear_plot()
        lock.console(f"setblock {x} {y - 1} {z} minecraft:netherrack")
        lock.console(f"setblock {x} {y} {z} minecraft:fire")
        lock.sync()
        del a.sounds[:]
        _, tag = p.summon_even("pig", x + 0.5, float(y), z + 0.5, STILL + f",TicksFrozen:{frost}")
        lock.run(3)
        a.absorb()
        out.append((f"a pig with a frost of {frost} in a fire", {"hisses": a.sounds.count(hiss), "frost": p.of_tag(tag, "TicksFrozen")}))
    p.away()
    p.clear_plot()
    lock.console("difficulty peaceful")
    return out
