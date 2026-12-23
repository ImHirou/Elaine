# SPDX-License-Identifier: GPL-3.0-or-later
"""The witch, the ravager and the pillager by themselves: `compare.py mob_probe -k witch`, `-k ravager`, `-k pillager`.

What is drawn is not compared: in which tick she drinks, whether a shield stuns, how long a pillager waits, which way a throw is off. What is: what a witch drinks
first where one thing alone is wanted, how long that takes her and what she has of it; what she throws at whom from how far; what a
ravager's blow takes and how it stands then, what a stun and a roar are tick by tick and whom it hurts and throws, what it breaks
where it goes, who takes it its way, and that it jumps at a wall; how long a pillager loads, what it takes up, what it carries."""
import struct

import mcproto as mc

PARTS = {"witch", "ravager", "pillager"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
DRINKS = mc._constants("entities.hpp", "witch")["kUsingItem"]
LOADS = mc._constants("entities.hpp", "pillager")["kIsChargingCrossbow"]
GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
POTION = 'components."minecraft:potion_contents".potion'
SPEED = 'attributes[{id:"minecraft:movement_speed"}].base'
MAINHAND = 0


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % ints
    rows: dict[str, list] = {"witch": [], "ravager": [], "pillager": []}
    asked = p.only & PARTS or PARTS        # (what -k names of these; nothing that it names: all of them)

    def begin(mode: str = "creative", bx: int = 3) -> None:
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console("difficulty normal")
        lock.console("gamerule minecraft:mob_griefing true")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        px, py, pz = w((bx, 0, 8))
        lock.console(f"tp {p.name_b} {px + 0.5!r} {py} {pz + 0.5!r}")
        if mode == "survival":      # (whole and fed again)
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
            lock.console(f"effect give {p.name_b} minecraft:saturation 1 20 true")
        b.give(36, None)
        b.select(0)
        lock.sync()
        step(22)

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

    def summon(kind: str, dx: float, more: str = "", dz: float = 0.0) -> tuple:
        """One that stands so far from the middle of the plot (block 8 of 16)."""
        x, y, z = w((8, 0, 8))
        return p.summon_even(kind, x + 0.5 + dx, float(y), z + 0.5 + dz, more)

    def goals(eid: int) -> list:
        return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

    def made(kind: str, keys: tuple) -> dict:
        """One of a command without a tag."""
        begin()
        x, y, z = w((8, 0, 8))
        known = len(a.added)
        lock.console(f"summon minecraft:{kind} {x + 0.5!r} {y} {z + 0.5!r}")
        lock.sync()
        step(4)
        (eid,) = p.new_of("k" + kind.capitalize(), known)
        one = f"@e[type={kind},limit=1,sort=nearest,x={x},y={y},z={z},distance=..20]"
        return {"tag": {key: p.query(one, key) for key in keys}, "goals": goals(eid), "holds": sorted(a.worn.get(eid, {}))}

    KEYS = ("CanJoinRaid", "PatrolLeader", "Patrolling", "Wave", "CanPickUpLoot", "Health", SPEED)
    if "witch" in asked:
        out = rows["witch"]
        out.append(("a witch is made", made("witch", KEYS)))

        # ---- what she drinks, of one that wants one thing alone
        for name, more, mode, dx, build in (
                ("under water", ",Invulnerable:1b", "creative", 0, True), ("on fire", ",Invulnerable:1b,Fire:600s", "creative", 0, False),
                ("hurt", ",Health:10f", "creative", 0, False), ("after B, thirteen blocks off", STILL + HURT, "survival", 7, False),
                ("on fire and proof against it", ',Invulnerable:1b,Fire:600s,active_effects:[{id:"minecraft:fire_resistance",duration:-1}]',
                 "creative", 0, False)):
            begin(mode, 2)
            if build:
                lock.console(f"fill {at((7, 0, 7))} {at((9, 3, 9))} minecraft:glass")
                lock.console(f"fill {at((8, 0, 8))} {at((8, 2, 8))} minecraft:water")
            eid, tag = summon("witch", dx, more)
            facts: dict = {"drinks": wait(lambda: a.data.get(eid, {}).get(DRINKS), 55 if "proof" in name else 400) is not None}
            if facts["drinks"]:
                facts["what"] = p.of_tag(tag, "equipment.mainhand." + POTION)
                facts["for"] = wait(lambda: not a.data[eid][DRINKS], 60)
                facts["holds then"] = p.of_tag(tag, "equipment.mainhand")
                facts["health"] = [p.of_tag(tag, "Health")]
                facts["has"] = [p.of_tag(tag, f"active_effects[0].{key}") for key in ("id", "amplifier", "duration")]
                step(1)
                facts["health"].append(p.of_tag(tag, "Health"))
                facts["has a tick later"] = [p.of_tag(tag, f"active_effects[0].{key}") for key in ("id", "amplifier", "duration")]
            out.append((f"a witch {name}", facts))

        # ---- what she throws at B, by how far off and how well B is. (Weakness is drawn: at who has it already, or not.)
        for off, harm, effect in ((9, 0, None), (9, 0, "slowness"), (9, 13, "slowness"), (7, 0, None), (7, 12, None), (7, 13, None), (7, 0, "poison"),
                                  (2.5, 13, "weakness")):
            begin("survival", 2)
            if harm:
                lock.console(f"damage {p.name_b} {harm}")
            if effect:
                lock.console(f"effect give {p.name_b} minecraft:{effect} 600")
            lock.sync()
            known = len(a.added)
            eid, tag = summon("witch", off - 6, STILL + HURT)
            ticks = wait(lambda: p.new_of("kSplashPotion", known), 90)
            out.append((f"a witch {off} from B, who has {20 - harm} points and {effect or 'nothing'}",
                        {"throws in tick": ticks, "what": p.query("@e[type=splash_potion,limit=1]", "Item." + POTION)}))

        # ---- what magic takes of her: three twentieths of what it takes of others
        for kind in ("magic", "indirect_magic", "generic"):
            begin()
            eid, tag = summon("witch", 0, STILL)
            lock.console(f"damage @e[tag={tag},limit=1] 10 minecraft:{kind}")
            lock.sync()
            out.append((f"a witch takes ten of {kind}", {"left": p.of_tag(tag, "Health")}))

    if "ravager" in asked:
        out = rows["ravager"]
        TIMES = ("AttackTick", "StunTick", "RoarTick", SPEED)
        out.append(("a ravager is made", made("ravager", KEYS + TIMES)))

        # ---- its blow
        begin("survival", 5)
        eid, tag = summon("ravager", 1.5, HURT)
        had = b.health
        del a.events[:]
        hit = wait(lambda: b.health < had, 80) is not None
        facts = {"hits": hit, "takes": had - b.health, "is said": [event for who, event in a.events if who == eid]}
        facts["then"] = [[p.of_tag(tag, key) for key in TIMES]]
        for _ in range(12):
            step(1)
            facts["then"].append([p.of_tag(tag, key) for key in TIMES])
        out.append(("a ravager hits B", facts))

        # ---- a stun that ends, the breath it takes, the roar: who is about it, and what they have of it
        for griefs in ("true", "false"):
            begin()
            lock.console(f"gamerule minecraft:mob_griefing {griefs}")
            hardy = ',Health:40f,OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:40d}]'
            them = {name: summon(kind, dx, hardy + more, dz)[1] for name, kind, dx, dz, more in (
                ("a cow three off", "cow", 3, 0, ""), ("a cow five off", "cow", -5, 0, ""), ("a cow six off", "cow", -6, 1, ""),
                ("a vindicator", "vindicator", 0, 3, ""), ("a ravager", "ravager", 0, -3.5, ",AttackTick:200"),
                ("an armor stand", "armor_stand", 3, 3, ""))}
            step(3)
            eid, tag = summon("ravager", 0, ",StunTick:3")
            del a.events[:]
            facts = {"ticks": []}
            for tick in range(1, 26):
                step(1)
                facts["ticks"].append([p.of_tag(tag, key) for key in TIMES[:3]] + [event for who, event in a.events if who == eid])
                del a.events[:]
                if tick == 13:      # (StunTick 0 in the third, RoarTick 20 then and 10 ten ticks after)
                    facts["at the roar"] = {name: (p.of_tag(its, "Health"), (p.asked(its) or {}).get("vel")) for name, its in them.items()}
            facts["behind it"] = {name: (p.of_tag(its, "Health"), (p.asked(its) or {}).get("pos")) for name, its in them.items()}
            out.append((f"a ravager roars, mob_griefing {griefs}", facts))

        # ---- what it breaks: leaves in its way - and what it does at a wall it cannot -, crops where it is
        def blocks(lo: tuple, hi: tuple) -> list:
            a.absorb()
            return [(x, y, z) for x in range(lo[0], hi[0] + 1) for y in range(lo[1], hi[1] + 1) for z in range(lo[2], hi[2] + 1)
                    if a.block(*w((x, y, z))) == 0]

        for what, griefs in (("oak_leaves[persistent=true]", "true"), ("oak_leaves[persistent=true]", "false")):
            begin("survival", 2)
            lock.console(f"gamerule minecraft:mob_griefing {griefs}")
            lock.console(f"fill {at((7, 0, 0))} {at((7, 3, 15))} minecraft:{what}")
            eid, tag = summon("ravager", 3, HURT)
            tick = wait(lambda: blocks((7, 0, 0), (7, 3, 15)), 80)
            state = p.asked(tag)
            out.append((f"a ravager and a wall of {what}, mob_griefing {griefs}",
                        {"in tick": tick, "gone": blocks((7, 0, 0), (7, 3, 15)), "it is at": state and state["pos"]}))
        for kind, griefs in (("ravager", "true"), ("ravager", "false"), ("cow", "true")):
            begin()
            lock.console(f"gamerule minecraft:mob_griefing {griefs}")
            lock.console(f"fill {at((5, -1, 5))} {at((11, -1, 11))} minecraft:farmland[moisture=7]")
            lock.console(f"fill {at((5, 0, 5))} {at((11, 0, 11))} minecraft:wheat[age=7]")
            known = len(a.added)
            summon(kind, 0, STILL)
            step(2)
            out.append((f"a {kind} in the wheat, mob_griefing {griefs}",
                        {"gone": blocks((5, 0, 5), (11, 0, 11)), "wheat": p.items_of(known).count("wheat") > 0}))
        # (It is at the wall in its second tick, the first in which it stands on something: it jumps, if it may break what is there.)
        for griefs in ("true", "false"):
            begin()
            lock.console(f"gamerule minecraft:mob_griefing {griefs}")
            lock.console(f"fill {at((5, 0, 4))} {at((5, 3, 12))} minecraft:stone")
            eid, tag = summon("ravager", 0, ",Motion:[-1.2d,0.0d,0.0d]")
            way = []
            for _ in range(8):
                step(1)
                state = p.asked(tag)
                way.append(state and (state["pos"][:2], state["vel"][1]))
            out.append((f"a ravager thrown at a wall, mob_griefing {griefs}", {"goes": way}))

        # ---- who rides it, and whether it goes for B
        for rider in ("vindicator", "pillager", "witch", "zombie", "villager"):
            begin("survival", 2)
            eid, tag = summon("ravager", 4, HURT + f',Passengers:[{{id:"minecraft:{rider}",NoAI:1b,Tags:["mp"]}}]')
            step(14)
            out.append((f"a ravager with a {rider} on it", {"goes for B": "MeleeAttackGoal" in p.running(eid)}))

    if "pillager" in asked:
        out = rows["pillager"]
        facts = made("pillager", ("CanJoinRaid", "Patrolling", "Wave", "CanPickUpLoot", "Health", "Inventory", SPEED))
        facts["holds"] = MAINHAND in facts["holds"]         # (...and one that leads has a banner on its head)
        out.append(("a pillager is made", facts))

        # ---- it loads, waits - twenty ticks and up to nineteen more -, shoots, and loads again
        CROSSBOW = ',equipment:{mainhand:{id:"minecraft:crossbow"}}'
        for off in (5, 7, 12):
            begin("survival", 2)
            eid, tag = summon("pillager", off - 6, HURT + CROSSBOW + (STILL if off < 8 else ""))
            known = len(a.added)
            facts = {"loads": wait(lambda: a.data.get(eid, {}).get(LOADS), 100) is not None}
            facts["for"] = wait(lambda: not a.data[eid].get(LOADS), 60)
            facts["it is loaded"] = p.of_tag(tag, 'equipment.mainhand.components."minecraft:charged_projectiles"')
            waited = wait(lambda: p.new_of("kArrow", known), 60)
            facts["shoots in good time"] = waited is not None and 20 <= waited <= 41
            facts["its arrow"] = [p.query("@e[type=arrow,limit=1]", key) for key in ("pickup", "ShotFromCrossbow", "damage", "weapon.id")]
            facts["loads again"] = wait(lambda: a.data[eid].get(LOADS), 60) is not None
            out.append((f"a pillager {off} from B", facts))

        # ---- what it carries, and what it takes up
        begin()
        stacks = ",".join('{id:"minecraft:%s",count:%d}' % s for s in (("arrow", 40), ("arrow", 40), ("stone", 99), ("dirt", 1), ("sand", 1), ("clay", 1)))
        eid, tag = summon("pillager", 0, STILL + f",CanPickUpLoot:0b,Inventory:[{stacks}]")
        out.append(("a pillager with six stacks in its tag", {key: p.of_tag(tag, key) for key in ("Inventory", "CanPickUpLoot")}))
        for held in ("", CROSSBOW):
            facts = {}
            for item in ("diamond_sword", "crossbow", "iron_helmet", "blue_banner"):
                begin()
                eid, tag = summon("pillager", 0, STILL + held)
                x, y, z = w((8, 0, 8))
                lock.console(f'summon minecraft:item {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","lies"],Item:{{id:"minecraft:{item}"}}}}')
                lock.sync()
                step(6)
                facts[item] = (p.of_tag(tag, "equipment"), p.of_tag("lies", "Item.id"))
            out.append((f"what a pillager with {'a crossbow' if held else 'nothing'} in its hand takes up", facts))

    begin()
    p.away()
    lock.console("time set 1000")
    lock.console("difficulty peaceful")
    lock.sync()
    return {part: found for part, found in rows.items() if found}
