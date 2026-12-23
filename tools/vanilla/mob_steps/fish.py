# SPDX-License-Identifier: GPL-3.0-or-later
"""The fish: how one flops on land, when a pufferfish blows itself up and for whom, whom it stings, how five of a kind come to
be a school (src/server/mobs/mob_fish.cpp)."""
import mcproto as mc

PARTS = {"fish"}

# Whom a pufferfish may be scared by: some of #not_scary_for_pufferfish and some that are not in it.
BESIDE = ("cod", "salmon", "tropical_fish", "turtle", "guardian", "squid", "dolphin", "tadpole", "nautilus", "sulfur_cube", "axolotl", "drowned", "pig",
          "bat", "armor_stand", "item_frame")


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    x, y, z = w((6, 0, 8))

    def begin() -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console("time set 18000")      # (by day a zombie burns, NoAI or not)
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()
        a.absorb()

    def numbers(tag: str, key: str) -> list:
        return [float(v.strip().rstrip("d")) for v in p.of_tag(tag, key).strip("[]").split(",")]

    # ---- on land: how high it is, tick by tick (which way it goes is drawn), its air, and that it dies of it
    for mob in ("cod", "salmon", "tropical_fish", "pufferfish"):
        for more in ("", ",NoAI:1b"):
            begin()
            _, tag = p.summon_even(mob, x + 0.5, float(y), z + 0.5, more)
            heard, rows = len(a.sounds), []
            for _ in range(24):
                lock.run(1)
                rows.append([numbers(tag, "Pos")[1] - y, numbers(tag, "Motion")[1], p.of_tag(tag, "OnGround"), p.of_tag(tag, "Air")])
            a.absorb()
            flop = {"cod": "kEntityCodFlop", "salmon": "kEntitySalmonFlop", "tropical_fish": "kEntityTropicalFishFlop",
                    "pufferfish": "kEntityPufferFishFlop"}[mob]
            facts = {"height, speed up, on the ground, air": rows, "flops": a.sounds[heard:].count(mc.SOUND[flop])}
            lock.run(290)
            facts["health after 314 ticks"] = p.of_tag(tag, "Health")
            lock.run(10)
            facts["...324"] = p.of_tag(tag, "Health")
            lock.run(40)
            facts["...364"] = p.of_tag(tag, "Health")
            out.append((f"a {mob} on land{more}", facts))

    # ---- who scares a pufferfish: in a cell of water with somebody beside it, in how many ticks it is how large
    def in_a_cell(more: str = "") -> tuple:
        begin()
        lock.console(f"fill {at((5, 0, 7))} {at((7, 1, 9))} minecraft:glass")
        lock.console(f"setblock {at((6, 0, 8))} minecraft:water")
        return p.summon_even("pufferfish", x + 0.5, y + 0.1, z + 0.5, more)

    def beside(mob: str, more: str = ",NoAI:1b") -> None:
        lock.console(f'summon minecraft:{mob} {x - 0.95!r} {y} {z + 0.5!r} {{Tags:["mp","beside"],PersistenceRequired:1b{more}}}')
        lock.sync()

    def states(tag: str, ticks: int) -> list:
        found, had = [], p.of_tag(tag, "PuffState")
        for tick in range(1, ticks + 1):
            lock.run(1)
            now = p.of_tag(tag, "PuffState")
            if now != had:
                found.append([tick, now])
                had = now
        return found

    for mob in BESIDE:
        _, tag = in_a_cell()
        beside(mob, ",NoAI:1b" if mob != "item_frame" else ",Facing:1b,Fixed:1b")
        out.append((f"a pufferfish and a {mob}", {"is blown up": states(tag, 6)}))
    for name, more in (("invisible", ",NoAI:1b,active_effects:[{id:\"minecraft:invisibility\",duration:200}]"), ("invulnerable", ",NoAI:1b,Invulnerable:1b")):
        _, tag = in_a_cell()
        beside("pig", more)
        out.append((f"a pufferfish and a pig that is {name}", {"is blown up": states(tag, 6)}))
    _, tag = in_a_cell()
    beside("pig")
    heard = len(a.sounds)
    facts = {"while it is there": states(tag, 60)}
    lock.console("tp @e[tag=beside] %d -300 %d" % (p.ox, p.oz))
    lock.sync()
    facts["once it is not"] = states(tag, 115)
    a.absorb()
    names = ("kEntityPufferFishBlowUp", "kEntityPufferFishBlowOut")
    facts["heard"] = [name for sound in a.sounds[heard:] for name in names if sound == mc.SOUND[name]]
    out.append(("a pufferfish and a pig that comes and goes", facts))
    for state in (-3, 1, 2, 7):
        _, tag = in_a_cell(f",PuffState:{state}")
        out.append((f"a pufferfish that is made as large as {state}", {"at once": p.of_tag(tag, "PuffState"), "then": states(tag, 170)}))

    # ---- whom it stings: who is a tenth of a block from it, for a tick
    for state in (0, 1, 2):
        for mob in ("pig", "zombie", "cod", "spider", "armor_stand"):
            begin()
            stung = f"stung_{mob}_{state}"      # (one each: who stood here before is out of the world, and dies there as this is asked)
            lock.console(f'summon minecraft:{mob} {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","{stung}"],NoAI:1b,PersistenceRequired:1b}}')
            half = {"pig": 0.45, "zombie": 0.3, "cod": 0.25, "spider": 0.7, "armor_stand": 0.25}[mob] + {0: 0.175, 1: 0.245, 2: 0.35}[state]
            lock.console(f'summon minecraft:pufferfish {x + 0.6 + half!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b,PuffState:{state}}}')
            lock.sync()
            a.absorb()
            heard = len(a.sounds)
            lock.run(1)
            a.absorb()
            facts = {"health": p.of_tag(stung, "Health"), "effect": p.of_tag(stung, "active_effects[0].id"),
                     "for": p.of_tag(stung, "active_effects[0].duration"), "stings": a.sounds[heard:].count(mc.SOUND["kEntityPufferFishSting"])}
            lock.run(14)
            facts["fourteen ticks on"] = p.of_tag(stung, "Health")
            out.append((f"a {mob} by a pufferfish of size {state}", facts))

    # ---- five cods in a tank: nobody follows for two hundred ticks, and then all but one do
    begin()
    lock.console(f"fill {at((1, 0, 3))} {at((10, 3, 12))} minecraft:glass")
    lock.console(f"fill {at((2, 0, 4))} {at((9, 2, 11))} minecraft:water")
    school = []
    for cx, cz in ((3, 5), (7, 5), (5, 7), (3, 9), (7, 9)):
        px, py, pz = w((cx, 1, cz))
        school.append(p.summon_even("cod", px + 0.5, float(py), pz + 0.5)[0])

    def follow() -> int:
        a.absorb()
        return sum("FollowFlockLeaderGoal" in p.running(eid) for eid in school)

    lock.run(190)
    facts = {"follow after 190 ticks": follow()}
    lock.run(50)
    facts["...240"] = follow()
    out.append(("five cods in a tank", facts))
    p.away()
    return {"fish": out}
