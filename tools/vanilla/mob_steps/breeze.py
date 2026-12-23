# SPDX-License-Identifier: GPL-3.0-or-later
"""A breeze, step by step (docs/conventions/mob-brains.md): its jump and its shot tick by tick from the one it breathes in, what
keeps it from jumping, whom it is after, how it falls and what it turns back.

Its sensor's first turn is drawn, and so is whether it strolls before that - it glides then, and has a shot to make when that is
over -: what is told by the tick is told from the tick it breathes in or takes aim, never from where it was summoned. Where it may
jump to is a memory a tag gives it (breeze_jump_target); one that follows for twelve blocks has one angle for it that is slow
enough, whatever order its five are drawn in (tests/unit/mobs/breeze_test.cpp)."""
import re

import mcproto as mc

PARTS = {"breeze"}
BRAINS, BREEZES, CHARGE = mc.DEBUG_SUBSCRIPTION["kBrains"], mc.DEBUG_SUBSCRIPTION["kBreezes"], mc.ENTITY_TYPE["kBreezeWindCharge"]
# One that goes nowhere by itself, and that no burst of wind throws: where its own burst, and so how far that would, is drawn.
STANDS = 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:explosion_knockback_resistance",base:1d}]'
SHORT = STANDS[:-1] + ',{id:"minecraft:follow_range",base:12d}]'
POSES = {value: name[1:] for name, value in mc.POSE.items()}
HEARD = {value: name[len("kEntityBreeze"):] for name, value in mc.SOUND.items() if name.startswith("kEntityBreeze")}


def holds(**memories) -> str:
    """The tag of a Brain with these memories, for good."""
    return "Brain:{memories:{%s}}" % ",".join(f'"minecraft:{key}":{{value:{value}}}' for key, value in memories.items())


def record(p) -> dict:
    lock, a, b = p.lock, p.a, p.b
    out: list = []
    made_so_far = [0]

    def begin(at: tuple | None = (2, 0, 8), mode: str = "survival", difficulty: str = "easy") -> None:
        """A plot with nothing on it, by night, and B in the middle of a cell of it (None: B is not there)."""
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console(f"difficulty {difficulty}")
        lock.console(f"gamemode creative {p.name_b}")
        if at is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = p.w(at)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r} -90 0")
        lock.sync()
        b.give(36, None)
        if mode == "survival":
            lock.console(f"gamemode survival {p.name_b}")
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
        lock.run(2)
        absorb()
        forget()

    def absorb() -> None:
        a.absorb()
        b.absorb()

    def forget() -> None:
        for told_of in (a.sounds, a.voices, a.events, a.thrown):
            del told_of[:]

    def step() -> None:
        lock.run(1)
        absorb()

    def made(kind: str, place: tuple, more: str) -> tuple:
        """One in the middle of a cell: its id, and a tag of its own."""
        made_so_far[0] += 1
        tag = f"br{made_so_far[0]}"
        x, y, z = p.w(place)
        known = len(a.added)
        lock.console(f'summon minecraft:{kind} {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b,{more}}}')
        lock.sync()
        absorb()
        eid = p.new_of("k" + "".join(part.capitalize() for part in kind.split("_")), known)[0]
        return eid, tag

    def pose(eid: int) -> str:
        return POSES[a.data.get(eid, {}).get(mc.DATA["kPose"], mc.POSE["kStanding"])]

    def memory(eid: int, key: str) -> str | None:
        for line in (a.values.get((eid, BRAINS)) or {}).get("memories", []):
            if line.startswith(key + ": "):
                return re.sub(r" \(ttl: \d+\)", " (ttl)", line[len(key) + 2:])
        return None

    def heard() -> list:
        """What was heard of a breeze since the last time this was asked, in order. (What it says of itself is no server's.)"""
        got = [HEARD[sound] for sound in a.sounds if sound in HEARD]
        forget()
        return got

    def moved(tag: str) -> tuple | None:
        st = p.asked(tag)
        return st and (tuple(round(v, 9) for v in st["pos"]), tuple(round(v, 9) for v in st["vel"]), st["ground"])

    def until(what, ticks: int) -> bool:
        for _ in range(ticks):
            step()
            if what():
                return True
        return False

    def value(eid: int):
        """DebugBreezeInfo, with B as B and a place as one of the plot."""
        told = a.values.get((eid, BREEZES))
        if not told:
            return told
        corner = p.w((0, 0, 0))
        return {"target": "B" if told["target"] == b.entity_id else told["target"],
                "jump": told["jump"] and tuple(v - o for v, o in zip(told["jump"], corner))}

    def place(cell: tuple) -> str:
        return "[I;%d,%d,%d]" % p.w(cell)

    def poses(eid: int, ticks: int) -> list:
        """The poses it was in, one after another."""
        was = [pose(eid)]
        for _ in range(ticks):
            step()
            if pose(eid) != was[-1]:
                was.append(pose(eid))
        return was

    def ticks_of(eid: int, tag: str, ticks: int, *keys: str) -> dict:
        """Tick by tick, this one the first: how it stands, where it is and how fast, what was heard, what it holds of those."""
        facts = {}
        for tick in range(ticks):
            if tick:
                step()
            facts[f"tick {tick}"] = (pose(eid), moved(tag), heard(), value(eid), *(memory(eid, key) for key in keys))
        return facts

    a.c.send("debug_subscription_request", mc.debug_subscription_request("kEntityPaths", "kGoalSelectors", "kBrains", "kBreezes"))
    lock.sync()
    lock.console("gamerule minecraft:natural_health_regeneration false")
    # ---- a jump, from the tick it breathes in to where it has shot and rests: four cells back and five aside, which only forty degrees
    # are slow enough for - or, a block up and out of water, five and two: fifty-five
    # - and one that is hurt as it breathes in, with a jump boost: higher, and sooner ready for the next.
    for name, floor, start, back, aside in (("on the ground", None, (9, 0, 5), 4, 5), ("out of shallow water", "minecraft:water", (9, -1, 5), 5, 2),
                                            ("hurt, and with a jump boost", None, (9, 0, 5), 4, 5)):
        begin()
        if floor:
            lock.console(f"fill {p.at((8, -1, 4))} {p.at((10, -1, 6))} {floor}")
            lock.run(2)
        to = (start[0] - back, 0, start[2] + aside)
        eid, tag = made("breeze", start, f"OnGround:1b,{SHORT},{holds(breeze_jump_target=place(to))}")
        if "boost" in name:
            lock.console(f"effect give @e[tag={tag},limit=1] minecraft:jump_boost 1000 1")
        if not until(lambda: pose(eid) == "Inhaling", 110):
            raise AssertionError(f"a breeze {name} never breathes in: {a.values.get((eid, BRAINS))}")
        if "hurt" in name:
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:generic")
            lock.sync()
            absorb()
        known = len(a.added)
        # (What it glided before that was heard too.)
        del a.sounds[:]
        # (To where the shot is over, in the 46th: what it is at next - where it glides to, and whether that is the block beside it, which
        # it lets be - is drawn.)
        facts = ticks_of(eid, tag, 47, "breeze_jump_inhaling", "breeze_jump_cooldown", "breeze_leaving_water", "breeze_shoot",
                         "breeze_shoot_charging", "breeze_shoot_recovering", "breeze_shoot_cooldown")
        facts["charges"] = a.kinds[known:].count(CHARGE)
        out.append((f"a breeze jumps {name}", facts))
    # ---- a shot by itself: from where it stands, by how hard the game is - which way is drawn about the way to B
    for difficulty, spread in (("easy", 1), ("normal", 3), ("hard", 7)):
        begin(difficulty=difficulty)
        eid, tag = made("breeze", (9, 0, 8), f"OnGround:1b,{STANDS},{holds(breeze_shoot='{}', breeze_jump_cooldown='{}')}")
        if not until(lambda: pose(eid) == "Shooting", 110):
            raise AssertionError("a breeze that is to shoot never does")
        del a.sounds[:]
        known = len(a.added)
        facts, shot = {}, None
        for tick in range(1, 26):
            step()
            # (That it is to shoot has sixty ticks to go, and not for good as its tag has it, if it strolled before it knew of B.)
            facts[f"tick {tick}"] = (pose(eid), heard(), [(memory(eid, "breeze_" + key) or "").removesuffix(" (ttl)")
                                                          for key in ("shoot", "shoot_charging", "shoot_cooldown")])
            fresh = [i for i in range(known, len(a.added)) if a.kinds[i] == CHARGE]
            if fresh and shot is None:
                shot = tick
                _, pos = a.mobs.get(a.added[fresh[0]]) or (0, (0.0, 0.0, 0.0))
                corner, way = p.w((0, 0, 0)), a.motion[a.added[fresh[0]]]
                facts["it is made at"] = tuple(round(v - o, 5) for v, o in zip(pos, corner))
                want = (2.5 - 9.5, 0.3 * 1.7999999523162842 - (0.8849999904632568 + 0.30000001192092896), 0.0)
                length = sum(v * v for v in want) ** 0.5
                facts["it flies at B"] = all(abs(got - 0.7 * v / length) < 0.7 * spread * 0.0172275 + 2e-3 for got, v in zip(way, want))
        facts["shot in tick"] = shot
        out.append((f"a breeze shoots, {difficulty}", facts))
    # ---- what keeps it from a jump, and what it does instead
    for name, build in (("a roof four over it", f"fill {p.at((8, 4, 7))} {p.at((10, 4, 9))} minecraft:stone"),
                        ("a roof five over it", f"fill {p.at((8, 5, 7))} {p.at((10, 5, 9))} minecraft:stone"),
                        ("honey under it", f"setblock {p.at((9, 0, 8))} minecraft:honey_block"),
                        ("B three cells off", None), ("nothing", None)):
        begin((2, 0, 8) if name != "B three cells off" else (6, 0, 8))
        if build:
            lock.console(build)
        eid, tag = made("breeze", (9, 1 if "honey" in name else 0, 8), f"OnGround:1b,{STANDS}")
        # (The first that it does when it knows of B: a jump, or a glide - or the glide of a stroll, and then the shot. So: does it
        # ever breathe in, before what it shoots has thrown it?)
        first = []
        for _ in range(100):
            step()
            if pose(eid) in ("Inhaling", "Shooting"):
                first.append(pose(eid))
                if first[-1] == "Inhaling" or name == "B three cells off":
                    break
        out.append((f"a breeze with {name}", {"breathes in": "Inhaling" in first, "is after B": memory(eid, "attack_target") not in (None, "-")}))
    # ---- whom it does not see: it is after them for so many ticks more
    begin()
    eid, tag = made("breeze", (9, 0, 8), f"OnGround:1b,{STANDS},{holds(breeze_jump_cooldown='{}', breeze_shoot_cooldown='{}')}")
    fights = lambda: memory(eid, "attack_target") not in (None, "-") and "fight" in a.values[(eid, BRAINS)]["activities"]   # noqa: E731
    facts = {"is after B": until(fights, 70)}
    lock.console(f"fill {p.at((6, 0, -1))} {p.at((6, 6, 16))} minecraft:stone")
    lock.sync()
    facts["for so many ticks more"] = next((tick for tick in range(1, 130) if (step(), memory(eid, "attack_target"))[1] == "-"), None)
    out.append(("a wall before a breeze", facts))
    # ---- B further off than it follows, and further than it shoots
    begin((1, 0, 8))
    lock.console(f"fill {p.at((5, 4, 7))} {p.at((7, 4, 9))} minecraft:stone")
    eid, tag = made("breeze", (6, 0, 8), f"OnGround:1b,{SHORT}")
    facts = {"is after B": until(fights, 70)}
    x, y, z = p.w((15, 0, 8))
    lock.console(f"tp @e[tag={tag},limit=1] {x + 0.5!r} {y} {z + 0.5!r}")
    lock.sync()
    facts["lets B be before it would forget"] = until(lambda: memory(eid, "attack_target") == "-", 70)
    out.append(("B fourteen cells from a breeze that follows for twelve", facts))
    # ---- somebody it sits on, nothing under it, and water it swims in: it is stuck, and shoots
    for name in ("on a pig", "that levitates"):
        begin()
        known = len(a.added)
        x, y, z = p.w((9, 0, 8))
        if name == "on a pig":
            lock.console(f'summon minecraft:pig {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,Passengers:[{{id:"minecraft:breeze",Tags:["mp","rider"],{STANDS}}}]}}')
        else:
            lock.console(f'summon minecraft:breeze {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","rises"],PersistenceRequired:1b,{STANDS}}}')
            lock.console("effect give @e[tag=rises,limit=1] minecraft:levitation 1000 0")
        lock.sync()
        absorb()
        (eid,) = p.new_of("kBreeze", known)
        shots, seen = [], set()
        for tick in range(130):
            before = len(a.added)
            step()
            seen.add(pose(eid))
            if CHARGE in a.kinds[before:]:
                shots.append(tick)
        out.append((f"a breeze {name}", {"jumps": bool(seen & {"Inhaling", "LongJumping"}),
                                         "ticks from shot to shot": sorted({n - m for m, n in zip(shots, shots[1:])})}))
    # (Three deep, and a block over the middle that keeps it under: at the top it is in no more than its eyes are high now and then,
    # and jumps from there.)
    begin()
    lock.console(f"fill {p.at((7, -3, 6))} {p.at((11, -1, 10))} minecraft:water")
    lock.console(f"setblock {p.at((9, 0, 8))} minecraft:stone")
    lock.run(2)
    eid, tag = made("breeze", (9, -2, 8), STANDS)
    was = poses(eid, 90)
    out.append(("a breeze in deep water", {"jumps": bool(set(was) & {"Inhaling", "LongJumping"}), "shoots": "Shooting" in was}))
    # ---- whom it is after
    for name, whom in (("B, who has everything", None), ("a cow", "cow"), ("a villager", "villager"), ("a snow golem", "snow_golem"),
                       ("a zombie", "zombie"), ("an iron golem", "iron_golem")):
        begin((2, 0, 8) if whom is None else None, mode="creative")
        if whom:
            made(whom, (4, 0, 8), "NoAI:1b")
        eid, tag = made("breeze", (9, 0, 8), f"OnGround:1b,{STANDS}")
        lock.run(40)
        absorb()
        facts = {"is after them": memory(eid, "attack_target") not in (None, "-"), "activities": sorted((a.values.get((eid, BRAINS)) or {}).get("activities", []))
                 if whom != "iron_golem" else "as it is at it", "says": value(eid) is not None}
        if whom == "zombie":
            lock.console(f"damage @e[tag={tag},limit=1] 2 minecraft:mob_attack by @e[type=zombie,limit=1]")
            lock.run(22)
            absorb()
            facts.update({"it is hurt by it": memory(eid, "hurt_by") not in (None, "-"), "and after it": memory(eid, "attack_target"), "has": p.of_tag(tag, "Health")})
        out.append((f"a breeze beside {name}", facts))
    begin(None)
    _, one = made("breeze", (9, 0, 8), "NoAI:1b")
    _, other = made("breeze", (12, 0, 8), "NoAI:1b")
    lock.console(f"damage @e[tag={one},limit=1] 5 minecraft:mob_attack by @e[tag={other},limit=1]")
    lock.run(1)
    out.append(("a breeze hits a breeze", {"it has": p.of_tag(one, "Health")}))
    # ---- it comes down
    for name, up, floor in (("five blocks", 5, None), ("two blocks", 2, None), ("five blocks, on slime", 5, "slime_block"), ("five blocks, on hay", 5, "hay_block")):
        begin(None)
        if floor:
            lock.console(f"fill {p.at((8, -1, 7))} {p.at((10, -1, 9))} minecraft:{floor}")
        eid, tag = made("breeze", (9, up, 8), STANDS)
        states = []
        for _ in range(16):
            step()
            states.append(moved(tag))
        # (A stroll it chose is heard too: Slide. And no jump of its own: B is not there.)
        out.append((f"a breeze falls {name}", {"its way": states, "it is heard to land": heard().count("Land"), "it has": p.of_tag(tag, "Health")}))
    begin(None)
    lock.console(f"fill {p.at((8, -1, 7))} {p.at((10, -1, 9))} minecraft:slime_block")
    x, y, z = p.w((9, 5, 8))
    lock.console(f'summon minecraft:pig {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],{STANDS},Passengers:[{{id:"minecraft:breeze",Tags:["mp","rider"],{STANDS}}}]}}')
    lock.run(16)
    absorb()
    out.append(("a breeze on a pig that falls five blocks, on slime", {"it is heard to land": heard().count("Land"), "it has": p.of_tag("rider", "Health")}))
    # ---- what flies at it
    for name, kind, more in (("an arrow", "arrow", "Motion:[1.0d,0.0d,0.0d],NoGravity:1b"), ("a snowball", "snowball", "Motion:[1.0d,0.0d,0.0d],NoGravity:1b"),
                             ("a wind charge", "wind_charge", "Motion:[0.5d,0.0d,0.0d],acceleration_power:0.0d")):
        begin(None)
        eid, tag = made("breeze", (9, 0, 8), "NoAI:1b")
        x, y, z = p.w((8, 1, 8))
        lock.console(f'summon minecraft:{kind} {x!r} {y} {z + 0.5!r} {{Tags:["mp","flies"],{more}}}')
        lock.sync()
        absorb()
        forget()
        ways = []
        for _ in range(4):
            step()
            flies = p.asked("flies")
            ways.append(flies and tuple(round(v, 9) for v in flies["vel"]))
        out.append((f"{name} flies at a breeze", {"how fast it goes": ways, "with the breeze is heard": [(HEARD.get(sound), who == eid, volume, pitch)
                                                                                                         for sound, who, volume, pitch in a.voices],
                                                  "it has": p.of_tag(tag, "Health")}))
    lock.console("gamerule minecraft:natural_health_regeneration true")
    a.c.send("debug_subscription_request", mc.debug_subscription_request("kEntityPaths", "kGoalSelectors", "kBrains"))
    p.away()
    lock.console("difficulty easy")
    lock.sync()
    return {"breeze": out}
