# SPDX-License-Identifier: GPL-3.0-or-later
"""The wolf (src/server/mobs/mob_wolf.cpp) and what is tame (tame.cpp, goals_tame.cpp): how one is tamed, what a hand does to one, what
its armor takes for it, whom it hunts and whom it fights for, how it comes to its owner, what that one reads of its death."""
import struct

import mcproto as mc

PARTS = {"wolf", "tame"}

STILL = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:40d}]'
WILD = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
# Whom a wild one is after, whom one that is somebody's - and some that neither is.
PREY = ("sheep", "rabbit", "fox", "turtle", "skeleton", "stray", "bogged", "wither_skeleton", "cow", "chicken", "pig", "cat", "llama")
# Who may stand by its owner's side of a fight: whom that one hits, it goes for or not (wantsToAttack).
STRUCK = ("cow", "creeper", "ghast", "horse", "donkey", "camel", "llama", "cat", "wolf", "armor_stand", "zombie")


def record(p) -> dict:
    lock, a, b, w, at, of_tag = p.lock, p.a, p.b, p.w, p.at, p.of_tag
    x, y, z = w((6, 0, 8))
    ID = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    HIS = f",Owner:{ID}{STILL},Health:40f"
    events = {mc.SOUND[name]: name for name in ("kItemWolfArmorDamage", "kItemWolfArmorCrack", "kItemWolfArmorRepair", "kItemArmorEquipWolf",
                                                "kEntityWolfShake", "kItemNautilusSaddleEquip")}
    first, second = [], []      # of the two parts

    def begin(stands: tuple = (4, 0, 8)) -> None:
        """The plot, empty, of stone, by night; B on it, a survivor with nothing in the hand."""
        p.away()
        p.clear_plot()
        lock.console(f"fill {at((-1, -1, -1))} {at((14, -1, 14))} minecraft:stone")
        lock.console("time set 18000")
        lock.console("difficulty normal")
        bx, by, bz = w(stands)
        lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        b.give(36, None)
        b.select(0)
        lock.sync()
        lock.run(2)
        a.absorb()
        b.absorb()
        del a.sounds[:], a.events[:]

    def wolf(more: str, dx: float = 0.0, dz: float = 0.0) -> tuple:
        return p.summon_even("wolf", x + 0.5 + dx, float(y), z + 0.5 + dz, more)

    def heard() -> list:
        got = [events[sound] for sound in a.sounds if sound in events]
        del a.sounds[:]
        return got

    def state(tag: str) -> dict:
        return {key: of_tag(tag, key) for key in ("Sitting", "Health", "CollarColor", "InLove", "equipment.body")}

    # ---------------------------------------------------------------- a wolf
    # ---- bones, until it is his: every one of them hearts or smoke
    begin()
    eid, tag = wolf(WILD)
    facts = {"wild": {**state(tag), "Owner": of_tag(tag, "Owner")}}
    seen = set()
    for _ in range(60):
        p.use_on(eid, "kBone")
        seen |= {event for who, event in a.events if who == eid}
        if 7 in seen:
            break
        del a.events[:]
    facts.update({"answers are of": sorted(seen | {6}), "his": {**state(tag), "is his": of_tag(tag, "Owner") is not None}})
    first.append(("a wild wolf and bones", facts))
    begin()
    eid, tag = wolf(WILD + ",anger_end_time:100000000L,angry_at:[I;9,9,9,9]")
    del a.events[:]
    for _ in range(12):
        p.use_on(eid, "kBone")
    first.append(("an angry wolf and bones", {"events": [event for who, event in a.events if who == eid], "owner": of_tag(tag, "Owner")}))

    # ---- his hand on it, thing by thing: what it is then
    for name, more, items in (("a whole one", "", ("kBeef", None, None, "kStick", "kBone", "kBlueDye", "kBlueDye", "kRedDye")),
                              ("one that is hurt", ",Health:9f", ("kBeef", "kRabbitStew", "kPufferfish", "kRottenFlesh", "kBeef")),
                              ("a pup", ",Age:-24000", ("kWolfArmor", None, "kBlueDye", "kBeef")),
                              ("one in its armor", "", ("kWolfArmor", "kWolfArmor", "kArmadilloScute", None, "kArmadilloScute", "kShears", "kShears")),
                              ("one in worn armor that sits", ',Sitting:1b,equipment:{body:{id:"minecraft:wolf_armor",count:1,components:{"minecraft:damage":19}}}',
                               ("kArmadilloScute", "kArmadilloScute", "kArmadilloScute", "kArmadilloScute")),
                              ("one in an armor that nothing mends",
                               ',Sitting:1b,equipment:{body:{id:"minecraft:wolf_armor",count:1,components:{"minecraft:damage":19,"!minecraft:repairable":{}}}}',
                               ("kArmadilloScute",))):
        for whose in ("his", "nobody's he knows"):
            begin()
            eid, tag = wolf((HIS if whose == "his" else HIS.replace(ID, "[I;9,9,9,9]")).replace(",Health:40f", "" if "Health" in more else ",Health:40f") + more)
            lock.run(1)
            del a.sounds[:], a.events[:]
            rows = []
            for item in items:
                known = len(a.added)
                p.use_on(eid, item)
                rows.append([str(item), state(tag), heard(), [event for who, event in a.events if who == eid], p.items_of(known)])
                del a.events[:]
            first.append((f"{name}, {whose}", {f"{i}: {row[0]}": row[1:] for i, row in enumerate(rows)}))

    # ---- what its armor takes for it
    for kind, points in (("generic", 1), ("generic", 3.5), ("generic", 10), ("generic", 60), ("generic", 100), ("magic", 4), ("thorns", 4), ("in_fire", 6),
                         ("fall", 6), ("fell_out_of_world", 4), ("mob_attack", 6), ("player_attack", 7)):
        for worn in (0, 19, 43, 63):
            if worn and points not in (1, 10):
                continue
            begin()
            armor = f',equipment:{{body:{{id:"minecraft:wolf_armor",count:1,components:{{"minecraft:damage":{worn}}}}}}}'
            eid, tag = wolf(HIS + ",Sitting:1b" + armor)
            lock.run(1)
            del a.sounds[:], a.events[:]
            by = f" by {p.name_b}" if kind == "player_attack" else ""
            lock.console(f"damage @e[tag={tag},limit=1] {points} minecraft:{kind}{by}")
            lock.sync()
            a.absorb()
            first.append((f"{points} of {kind} on an armor worn by {worn}", {**state(tag), "heard": heard(), "events": [e for who, e in a.events if who == eid]}))

    # ---- whom it hunts, of its own
    for who in PREY:
        for name, more in (("wild", WILD), ("his", HIS)):
            begin((0, 0, 0))
            eid, tag = wolf(more)
            lock.console(f'summon minecraft:{who} {x + 5.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b,Silent:1b,Strength:5}}')
            lock.sync()
            ran = set()
            for _ in range(60):     # (a look in five every other tick, then twenty ticks: one in 70 000 takes longer)
                lock.run(2)
                a.absorb()
                ran |= {goal for goal in p.running(eid) if goal in ("MeleeAttackGoal", "WolfAvoidEntityGoal")}
                if ran:
                    break
            first.append((f"a {who} five blocks from one that is {name}", {"it": sorted(ran)}))

    # ---- wet, and dry
    begin()
    eid, tag = wolf(",NoAI:1b,OnGround:1b")
    lock.console(f"setblock {at((6, 0, 8))} minecraft:water")
    lock.run(2)
    lock.console(f"setblock {at((6, 0, 8))} minecraft:air")
    lock.sync()
    a.absorb()
    rows = []
    for tick in range(1, 60):
        del a.sounds[:], a.events[:]
        lock.run(1)
        a.absorb()
        said, sounds = [event for who, event in a.events if who == eid], heard()
        if said or sounds:
            rows.append([tick, said, sounds])
        if tick == 50:
            lock.console(f"setblock {at((6, 0, 8))} minecraft:water")
    first.append(("one that was in water", {"tick, events, sounds": rows}))

    # ---------------------------------------------------------------- what is tame
    # ---- how it comes to him
    for name, off, more, build in (("11.9 blocks off", 11.9, "", ""), ("12 blocks off", 12.0, "", ""), ("14 blocks off, that sits", 14.0, ",Sitting:1b", ""),
                                   ("14 blocks off, over leaves", 14.0, "", "oak_leaves[persistent=true]"), ("14 blocks off, over glass", 14.0, "", "glass")):
        begin((0, 0, 8))
        lock.console(f"fill {at((-4, -1, 4))} {at((4, -1, 12))} minecraft:{build or 'stone'}")
        bx, by, bz = w((0, 0, 8))
        _, tag = p.summon_even("wolf", bx + 0.5 + off, float(by), bz + 0.5, HIS + more)
        lock.run(60)
        pos = [float(v.strip().rstrip("d")) for v in of_tag(tag, "Pos").strip("[]").split(",")]
        near = max(abs(pos[0] - bx - 0.5), abs(pos[2] - bz - 0.5))
        second.append((f"one {name}", {"is beside him": 2.0 <= near < 4.0, "is where it was": abs(pos[0] - bx - 0.5 - off) < 0.01}))

    # ---- for whom it fights: he is hit by one, and he hits one
    for who in STRUCK:
        for name, more in (("wild", ""), ("tame", ",Tame:1b,Owner:[I;9,9,9,9]"), ("his own", f",Tame:1b,Owner:{ID}")):
            begin()
            eid, tag = wolf(HIS)
            lock.console(f"gamemode survival {p.name_b}")
            lock.console(f'summon minecraft:{who} {x + 5.5!r} {y} {z + 3.5!r} {{Tags:["mp","struck"],NoAI:1b,PersistenceRequired:1b,Silent:1b{more}}}')
            lock.sync()
            lock.run(2)
            lock.console(f"damage {p.name_b} 1 minecraft:mob_attack by @e[tag=struck,limit=1]")
            ran = False
            for _ in range(20):
                lock.run(2)
                a.absorb()
                ran = ran or "MeleeAttackGoal" in p.running(eid)
            second.append((f"a {who} that is {name} hits him", {"it goes for that": ran}))
            lock.console(f"gamemode creative {p.name_b}")

    # ---- what he reads of its death
    for name, more, line in (("it is killed", "", "kill @e[tag={}]"), ("it is hit", "", "damage @e[tag={},limit=1] 100 minecraft:generic"),
                             ("it burns", "", "damage @e[tag={},limit=1] 100 minecraft:lava"),
                             ("a pig did it", "", "damage @e[tag={},limit=1] 100 minecraft:mob_attack by @e[tag=pig,limit=1]"),
                             ("he did it", "", f"damage @e[tag={{}},limit=1] 100 minecraft:player_attack by {p.name_b}"),
                             ("it has a name", ',CustomName:"Rex"', "damage @e[tag={},limit=1] 100 minecraft:fall")):
        begin()
        lock.console(f'summon minecraft:pig {x + 4.5!r} {y} {z + 0.5!r} {{Tags:["mp","pig"],NoAI:1b}}')
        _, tag = wolf(HIS + more)
        lock.run(2)
        b.absorb()
        mark = len(b.log)
        lock.console(line.format(tag))
        lock.sync()
        said = [mc.Reader(bytes.fromhex(data)).nbt() for kind, data in b.log[mark:] if kind == "system_chat"]
        second.append((f"{name}", {"he reads": [[m["translate"], [part.get("translate", part.get("text")) if isinstance(part, dict) else part
                                                                 for part in m.get("with", [])]] for m in said
                                                if isinstance(m, dict) and m.get("translate", "").startswith("death.")]}))
    begin()
    p.away()
    return {"wolf": first, "tame": second}
