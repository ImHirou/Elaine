# SPDX-License-Identifier: GPL-3.0-or-later
"""The phantom: how large a tag makes it and what goes by that, its anchor, that it swoops at a player and bites, that a cat's hiss
sends it away, that the sun burns it (src/server/mobs/mob_phantom.cpp). Where it flies is drawn: of that only whether it stays within
what the draws allow."""
import math

import mcproto as mc

PARTS = {"phantom"}

SWOOP, BITE = mc.SOUND["kEntityPhantomSwoop"], 1039        # LevelEvent.SOUND_PHANTOM_BITE
HISSES = ("kEntityCatHiss", "kEntityCatRoyalHiss", "kEntityBabyCatHiss")


def record(p) -> dict:
    lock, a, b, w = p.lock, p.a, p.b, p.w
    out: list = []
    x, y, z = w((8, 0, 8))

    def begin(hour: str = "midnight") -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console(f"time set {hour}")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.console(f"effect clear {p.name_b}")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 5")
        lock.sync()
        a.absorb()
        b.absorb()

    # ---- its size: what the tag says of it, and what follows
    for said in (None, "0", "3", "64", "65", "-5", "3.9d", '"3"'):
        begin()
        _, tag = p.summon_even("phantom", x + 0.5, y + 6.0, z + 0.5, ",NoAI:1b" + (f",size:{said}" if said else ""))
        out.append((f"a phantom of size {said}", {
            "size": p.of_tag(tag, "size"), "anchor": p.of_tag(tag, "anchor_pos") is not None, "health": p.of_tag(tag, "Health"),
            "hits by": p.of_tag(tag, 'attributes[{id:"minecraft:attack_damage"}].base')}))
    for name, said in (("a place", "[I;3,70,-5]"), ("a list", "[3,70,-5]"), ("two numbers", "[I;3,70]")):
        begin()
        _, tag = p.summon_even("phantom", x + 0.5, y + 6.0, z + 0.5, f",NoAI:1b,anchor_pos:{said}")
        out.append((f"a phantom whose anchor is {name}", {"anchor": p.of_tag(tag, "anchor_pos")}))

    # ---- one that does not think keeps nine tenths of its velocity
    begin()
    _, tag = p.summon_even("phantom", x + 0.5, y + 6.0, z + 0.5, ",NoAI:1b,Motion:[0.2d,0.1d,0.0d]")
    lock.run(3)
    out.append(("a phantom with no AI that was moving", {"where": p.asked(tag)}))

    # ---- nobody to go after: it circles over the place its tag names. (One that is made of a tag without it has the block it is in
    # for that, and one in ten of those comes down to the ground. Of fifteen hundred that were worked out from the jar's expressions,
    # with this one, none came under four blocks and a half, or was over twenty-two off.)
    begin()
    eid, tag = p.summon_even("phantom", x + 0.5, y + 8.0, z + 0.5, f",anchor_pos:[I;{x},{y + 13},{z}]")
    heard, runs, near = len(a.sounds), set(), True
    for _ in range(60):
        lock.run(5)
        a.absorb()
        runs.update(p.running(eid))
        at = p.asked(tag)
        near = near and at is not None and math.hypot(at["pos"][0] - x, at["pos"][2] - z) < 32 and at["pos"][1] > y + 3
    out.append(("a phantom with nobody to go after", {"runs": sorted(runs), "stays about": near, "swoops": SWOOP in a.sounds[heard:]}))

    # ---- somebody to go after: B, in survival, in the middle of the plot - and with a cat over it
    for cat in (None, "classic", "royal", "royal, a kitten"):
        begin()
        b.health = None
        lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r}")
        lock.console(f"gamemode survival {p.name_b}")
        if cat:
            kind, young = cat.split(",")[0], ",Age:-20000" if "kitten" in cat else ""
            lock.console(f'summon minecraft:cat {x + 2.5!r} {y + 14} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b,'
                         f'sound_variant:"minecraft:{kind}"{young}}}')
        lock.sync()
        a.absorb()
        heard, events, runs = len(a.sounds), len(a.level_events), set()
        eid, _ = p.summon_even("phantom", x + 0.5, y + 10.0, z + 0.5)
        # (With a cat: its first swoop, which ends in a hiss. It is after B again a little later, from wherever the draws have it by
        # then: a swoop that begins over sixteen blocks from the cat looks for one again a second later, and may have bitten.)
        hissed = {mc.SOUND[name] for name in HISSES}
        for _ in range(110 if cat else 400):
            lock.run(1)
            a.absorb()
            b.absorb()
            runs.update(p.running(eid))
            if any(v[0] == BITE for v in a.level_events[events:]) or hissed & set(a.sounds[heard:]):
                break
        b.absorb()
        sounds = a.sounds[heard:]
        out.append((f"a phantom and a player, {cat or 'no'} cat", {
            "runs": sorted(runs), "swoops": SWOOP in sounds, "hisses": [name for name in HISSES if mc.SOUND[name] in sounds],
            "bites": any(v[0] == BITE for v in a.level_events[events:]), "health": b.health if not cat else None}))

    # ---- the sun
    for hour in ("midnight", "noon"):
        begin(hour)
        _, tag = p.summon_even("phantom", x + 0.5, y + 8.0, z + 0.5)
        lock.run(300)
        fire = p.of_tag(tag, "Fire")
        out.append((f"a phantom at {hour}", {"burns or has": fire is None or int(fire.rstrip("s")) > 0}))
    begin()
    lock.console(f"gamemode creative {p.name_b}")
    return {"phantom": out}
