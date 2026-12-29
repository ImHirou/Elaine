# SPDX-License-Identifier: GPL-3.0-or-later
"""The dolphin: how it dries, what it is fed, what it takes into its mouth and throws out, what a dispenser gives it, whom it swims with
and whom it goes for (src/server/mobs/mob_dolphin.cpp)."""
import mcproto as mc

PARTS = {"dolphin"}
SLOW = ',attributes:[{id:"minecraft:movement_speed",base:0.0d}]'


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out: list = []
    x, y, z = w((6, 0, 8))

    def begin(wet: bool) -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        if wet:
            lock.console(f"fill {at((1, 0, 3))} {at((11, 4, 13))} minecraft:glass")
            lock.console(f"fill {at((2, 0, 4))} {at((10, 4, 12))} minecraft:water")
        lock.sync()
        a.absorb()

    def hole(long: int = 3) -> None:
        """Water three wide and two deep in stone, up to x 13 of the plot: a stroll, which goes before a fight and before what one plays
        with, finds hardly a place there (WaterBoundPathNavigation.isStableDestination) - and what is behind it is not left to draws."""
        begin(False)
        lock.console(f"fill {at((1, 0, -3))} {at((24, 9, 19))} minecraft:stone")
        lock.console(f"fill {at((14 - long, 0, 7))} {at((13, 1, 9))} minecraft:water")
        lock.sync()

    def filled() -> None:
        """What of the stone lies outside the plot, too."""
        p.away()
        lock.console(f"fill {at((1, 0, -3))} {at((24, 9, 19))} minecraft:air")

    def told(tag: str, *paths: str) -> list:
        return [p.of_tag(tag, path) for path in paths]

    # ---- on land: how moist it is, its health, its air, tick by tick, and that it does not lie still
    for name, more in (("that dries", ",Moistness:3"), ("that is dry", ",Moistness:-1"), ("that is as dry as can be", ",Moistness:-2147483648"),
                       ("that does not think", ",Moistness:3,Air:5s,NoAI:1b"), ("that is young", ",Moistness:3,Age:-24000")):
        begin(False)
        _, tag = p.summon_even("dolphin", x + 0.5, float(y), z + 0.5, SLOW + more)
        rows, turns, highest = [], set(), 0.0
        for _ in range(26):
            lock.run(1)
            rows.append(told(tag, "Moistness", "Health", "Air"))
            turns.add(p.of_tag(tag, "Rotation[0]"))
            highest = max(highest, float(p.of_tag(tag, "Pos[1]").rstrip("d")) - y)
        out.append((f"a dolphin {name}", {"Moistness, Health, Air": rows, "turned": len(turns) > 1, "up": round(highest, 2) > 0.4}))
    begin(True)
    _, tag = p.summon_even("dolphin", x + 0.5, y + 1.0, z + 0.5, SLOW + ",Moistness:3")
    lock.run(1)
    out.append(("a dolphin in water", dict(zip(("Moistness", "Air"), told(tag, "Moistness", "Air")))))

    # ---- a hand: what it takes, and what it is then
    for name, more in (("grown", ""), ("young", ",Age:-24000"), ("young for good", ",Age:-24000,AgeLocked:1b"), ("all but grown", ",Age:-100")):
        begin(True)
        eid, tag = p.summon_even("dolphin", x + 0.5, y + 1.0, z + 0.5, SLOW + ",NoAI:1b" + more)
        lock.console("tp %s %r %d %r" % (p.name_b, x + 0.5, y + 1, z - 1.5))
        lock.sync()
        facts = {}
        for item in ("kApple", "kCod", "kCookedSalmon", "kPufferfish"):
            a.absorb()
            sounds = len(a.sounds)
            p.use_on(eid, item)
            facts[item] = [mc.SOUND["kEntityDolphinEat"] in a.sounds[sounds:], *told(tag, "GotFish", "Age", "ForcedAge")]
        out.append((f"a dolphin that is {name} and a hand", {"eats, GotFish, Age, ForcedAge": facts}))
    # ...and one that thinks: it looks for treasure, of which this world has none
    begin(True)
    _, tag = p.summon_even("dolphin", x + 0.5, y + 1.0, z + 0.5, SLOW + ",GotFish:1b")
    lock.run(6)
    out.append(("a dolphin that was given a fish", {"GotFish": p.of_tag(tag, "GotFish")}))

    # ---- what floats by: of one that may pick it up, one that may not, and one that has something
    stick = '{Tags:["mp","stick"],Item:{id:"minecraft:stick",count:3},PickupDelay:0s}'
    for name, more in (("says nothing", ""), ("may", ",CanPickUpLoot:1b"), ("has something", ',CanPickUpLoot:1b,NoAI:1b,equipment:{mainhand:{id:"minecraft:bone"}}'),
                       ("does not think", ",CanPickUpLoot:1b,NoAI:1b")):
        begin(True)
        eid, tag = p.summon_even("dolphin", x + 0.5, y + 1.0, z + 0.5, SLOW + more)
        lock.console(f"summon minecraft:item {x + 0.5!r} {y + 1.0!r} {z + 0.5!r} {stick}")
        lock.sync()
        a.absorb()
        takes = len(a.takes)
        lock.run(5)
        a.absorb()
        out.append((f"a dolphin whose tag {name}, and a stick", {
            "takes": [(what, who == eid, count) for what, who, count in a.takes[takes:]], "holds": told(tag, "equipment", "drop_chances"),
            "stays for it": p.of_tag(tag, "PersistenceRequired"), "it lies there": p.query("@e[type=item,limit=1]", "Item")}))

    # ---- a dispenser with a helmet before it
    begin(False)
    eid, tag = p.summon_even("dolphin", x + 0.5, float(y), z + 0.5, ",CanPickUpLoot:1b,NoAI:1b")
    lock.console(f'setblock {x - 1} {y} {z} minecraft:dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:iron_helmet",count:1}}]}}')
    lock.console(f"setblock {x - 1} {y} {z + 1} minecraft:redstone_block")
    lock.run(8)
    out.append(("a dolphin before a dispenser", {"wears": p.of_tag(tag, "equipment")}))

    # ---- B swims beside it, and stops
    begin(True)
    eid, tag = p.summon_even("dolphin", x + 3.5, y + 1.0, z + 3.5)
    lock.console("tp %s %r %d %r" % (p.name_b, x + 0.5, y + 1, z + 0.5))
    lock.run(4)
    a.absorb()
    facts = {"while B stands": "DolphinSwimWithPlayerGoal" in p.running(eid)}
    b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(1) + mc.varint(0))
    lock.sync()
    lock.run(4)
    a.absorb(), b.absorb()
    facts["while B swims"] = "DolphinSwimWithPlayerGoal" in p.running(eid)
    facts["B's effects"] = sorted({(effect, amplifier) for _, effect, amplifier, _ in b.effects if effect == mc.EFFECT["kDolphinsGrace"]})
    b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(2) + mc.varint(0))
    lock.sync()
    lock.run(4)
    a.absorb()
    facts["once B does not"] = "DolphinSwimWithPlayerGoal" in p.running(eid)
    out.append(("a dolphin and a swimmer", facts))

    # ---- it goes to what floats six blocks off, and is heard to
    # (A stands sixteen blocks and a little from the end of the hole, and a sound goes sixteen: from there it was heard or not by where it had
    # drifted before it thought of playing.)
    hole(9)
    hx, hy, hz = w((13, 0, 8))
    _, tag = p.summon_even("dolphin", hx - 1.0, hy + 0.5, hz + 0.5)
    lock.console(f"summon minecraft:item {hx - 6.5!r} {hy + 0.5!r} {hz + 0.5!r} {stick}")
    lock.sync()
    a.absorb()
    sounds, nearest = len(a.sounds), 6.0
    for _ in range(60):
        lock.run(5)
        nearest = min(nearest, abs(float(p.of_tag(tag, "Pos[0]").rstrip("d")) - float(p.of_tag("stick", "Pos[0]").rstrip("d"))))
        if nearest < 1.5:
            break
    a.absorb()
    out.append(("a dolphin and a stick six blocks off", {"plays": mc.SOUND["kEntityDolphinPlay"] in a.sounds[sounds:], "gets there": nearest < 1.5,
                                                          "holds": p.of_tag(tag, "equipment")}))
    filled()

    # ---- whom it goes for: what is hurt within three hundred ticks
    for by, more in (("cow", ""), ("cow", ",Age:-24000"), ("guardian", ""), ("elder_guardian", "")):
        hole()
        lock.console(f'summon minecraft:{by} {hx - 0.5!r} {float(hy)!r} {hz + 0.5!r} {{Tags:["mp","by"],NoAI:1b,PersistenceRequired:1b,'
                     'active_effects:[{id:"minecraft:water_breathing",duration:-1}]}')
        _, tag = p.summon_even("dolphin", hx - 0.5, float(hy), hz + 0.5, more)
        lock.run(24)
        whole = p.of_tag("by", "Health")
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:mob_attack by @e[tag=by,limit=1]")
        for _ in range(60):
            lock.run(5)
            now = p.of_tag("by", "Health")
            if now != whole:
                break
        out.append((f"a dolphin{more} that a {by} hurt", {"Health of who did": [whole, now]}))
        filled()
    p.away()
    return {"dolphin": out}
