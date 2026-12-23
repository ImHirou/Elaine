# SPDX-License-Identifier: GPL-3.0-or-later
"""The panda (src/server/mobs/mob_panda.cpp): its genes as a tag has them and what they do to one that an egg makes, what a hand gives it,
what it takes up and sits down with, that it is bred only by bamboo, how often it bites, and what a storm does to a worried one."""
import struct

import mcproto as mc

PARTS = {"panda"}

STILL = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
PANDA = mc._constants("entities.hpp", "panda")
GENES = ("normal", "lazy", "worried", "playful", "brown", "weak", "aggressive")
SITS = 8


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out = []
    x, y, z = w((8, 0, 8))
    names = {mc.SOUND[name]: name for name in ("kEntityPandaCantBreed", "kEntityPandaBite")}
    HURT = ",last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))

    def of_tag(tag: str, path: str) -> str | None:
        """What an operator is told of a key that is always there: if there is no answer yet - on a machine with much to do one comes behind
        the sync, and would be taken for the next key's -, it is let come, and the question asked again."""
        for _ in range(4):
            if (told := p.of_tag(tag, path)) is not None:
                return told
            lock.sync()
            a.absorb()
        return None

    def step(ticks: int = 1) -> None:
        lock.run(ticks)
        a.absorb()
        b.absorb()

    def begin(stands: tuple | None = None, mode: str = "creative") -> None:
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console("difficulty normal")
        lock.console(f"gamemode {mode} {p.name_b}")
        bx, by, bz = w(stands) if stands else (p.park[0] - 0.5, p.park[1], p.park[2] - 0.5)
        lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        b.give(36, None)
        b.select(0)
        lock.sync()
        step(3)
        del a.sounds[:], a.takes[:]

    def panda(gene: str = "normal", more: str = "", dz: float = 0.0, hidden: str | None = None) -> tuple:
        return p.summon_even("panda", x + 0.5, float(y), z + 0.5 + dz, f',MainGene:"{gene}",HiddenGene:"{hidden or gene}"' + more)

    def data(eid: int, what: str) -> int:
        return a.data.get(eid, {}).get(PANDA[what], 0)

    def paws(eid: int):
        return (a.worn.get(eid) or {}).get(0)

    def heard() -> list:
        got = [names[s] for s in a.sounds if s in names]
        del a.sounds[:]
        return got

    # ---- a tag
    begin()
    for main, hidden in [(gene, GENES[i - 1]) for i, gene in enumerate(GENES)] + [("loud", "minecraft:weak"), ("LAZY", "weak")]:
        eid, tag = panda(main, ",NoAI:1b", hidden=hidden)
        step()
        out.append((f"a tag: {main}, {hidden}", {"genes": (data(eid, "kMainGene"), data(eid, "kHiddenGene")),
                                                 **{key: of_tag(tag, key) for key in ("MainGene", "HiddenGene", "CanPickUpLoot", "Health")}}))
        p.away()

    # ---- bamboo in a hand: in love, then it sits down with it; its counter, tick by tick
    begin((5, 0, 8))
    eid, tag = panda(more=STILL)
    step(3)
    for name, item in (("wheat", "kWheat"), ("bamboo", "kBamboo"), ("bamboo again", "kBamboo"), ("and again", "kBamboo")):
        p.use_on(eid, item)
        a.absorb()
        out.append((f"a hand: {name}", {"in love": of_tag(tag, "InLove"), "flags": data(eid, "kIdFlags"), "eats": data(eid, "kEatCounter"), "holds": paws(eid)}))
    counts = []
    for _ in range(80):
        step()
        counts.append((data(eid, "kEatCounter"), data(eid, "kIdFlags")))
    out.append(("it eats for eighty ticks", {"counter and flags": counts}))
    young, young_tag = panda(more=STILL + ",Age:-24000", dz=3.0)
    p.use_on(young, "kBamboo")
    a.absorb()
    out.append(("a hand: bamboo for a young one", {"age": of_tag(young_tag, "Age"), "forced": of_tag(young_tag, "ForcedAge"), "holds": paws(young)}))

    # ---- what it takes up
    for name, held, item, count, more in (("bamboo", None, "bamboo", 5, ",CanPickUpLoot:1b"), ("cake", None, "cake", 1, ",CanPickUpLoot:1b"),
                                          ("wheat", None, "wheat", 1, ",CanPickUpLoot:1b"), ("cake, with bamboo", "bamboo", "cake", 1, ",CanPickUpLoot:1b"),
                                          ("one that picks up nothing", None, "bamboo", 1, "")):
        begin()
        had = f',equipment:{{mainhand:{{id:"minecraft:{held}"}}}}' if held else ""
        eid, tag = panda(more=STILL + had + more)
        step(3)
        known = len(a.added)
        del a.takes[:]
        lock.console(f'summon minecraft:item {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],Item:{{id:"minecraft:{item}",count:{count}}}}}')
        lock.sync()
        step(1)
        first = {"holds": paws(eid), "took": [n for _, who, n in a.takes if who == eid], "lies there": p.items_of(known)}
        step(4)
        out.append((f"takes up: {name}", {**first, "sits": bool(data(eid, "kIdFlags") & SITS)}))

    # ---- two in love, with no bamboo about and with some
    for name, bamboo in (("no bamboo", None), ("bamboo", (12, 0, 8)), ("bamboo eight blocks off", (16, 0, 8)), ("bamboo two up", (12, 2, 8))):
        begin((5, 0, 8))
        if bamboo:
            if bamboo[1]:
                lock.console(f"setblock {at((bamboo[0], bamboo[1] - 1, bamboo[2]))} minecraft:dirt")
            lock.console(f"setblock {at(bamboo)} minecraft:bamboo")
        pair = [panda("brown", STILL, dz) for dz in (-1.0, 1.0)]
        step(3)
        known = len(a.added)
        del a.sounds[:]
        for eid, _ in pair:
            p.use_on(eid, "kBamboo")
        counts, cubs = [], []
        for _ in range(130):
            step()
            counts.append(max(data(eid, "kUnhappyCounter") for eid, _ in pair))
            cubs = p.new_of("kPanda", known)
            if cubs:
                break
        out.append((f"bred: {name}", {"young": len(cubs), "unhappy at the most": max(counts) >= 31, "says so": len(heard()) > 0}))

    # ---- whoever hurt it
    for gene in ("normal", "aggressive", "weak"):
        begin((7, 0, 8), "survival")
        lock.console(f"effect give {p.name_b} minecraft:resistance 1000 3 true")
        lock.sync()
        eid, tag = panda(gene, STILL + HURT)
        step(70)
        out.append((f"hurt: {gene}", {"bites more than once": heard().count("kEntityPandaBite") > 1}))
        lock.console(f"effect clear {p.name_b}")

    # ---- a storm
    begin()
    pair = [panda(gene, STILL, dz) for gene, dz in (("worried", -2.0), ("normal", 2.0))]
    lock.console("weather thunder 1000000")
    lock.sync()
    step(130)
    out.append(("a storm", {"sit": [bool(data(eid, "kIdFlags") & SITS) for eid, _ in pair]}))
    lock.console("weather clear 1000000")
    lock.sync()
    step(130)
    out.append(("the storm is over", {"sit": [bool(data(eid, "kIdFlags") & SITS) for eid, _ in pair]}))
    begin()
    return {"panda": out}
